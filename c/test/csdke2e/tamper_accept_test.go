// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build csdke2e && pigeon_tamper

package csdke2e

// 🎯T99: a responder that waits for a stream that never comes still takes
// the ones that do. A reset that overtakes a stream's first frame discards
// the stream (it is never delivered), and a responder that waited the whole
// budget for it before it asked for the next let those expire at the
// rendezvous window (2 s) and be reset: the run then hung (a Swift client
// with no receive deadline waited for datagrams until it was killed).

import (
	"context"
	"fmt"
	"testing"
	"time"

	"github.com/marcelocantos/pigeon"
	"github.com/marcelocantos/pigeon/crypto"
)

func TestResponderAcceptsTheStreamsThatComeWhileOneNeverDoes(t *testing.T) {
	for _, rsdk := range []string{sdkGo, sdkC} {
		t.Run(rsdk, func(t *testing.T) {
			relay := startTamperRelay(t)
			bond := mintInteropBond(t, t.TempDir(), relay.url, "accepteach")
			ctx, cancel := context.WithTimeout(context.Background(), 90*time.Second)
			defer cancel()

			type result struct {
				got  []string
				ends map[string]string
				took time.Duration
			}
			done := make(chan result, 1)
			switch rsdk {
			case sdkGo:
				l, _, err := pigeon.Register(ctx, &pigeon.RegisterArgs{
					Identity: bond.backendID,
					Pairing: func(peer string) (*crypto.PairingRecord, error) {
						if peer == bond.clientID.InstanceID() {
							return bond.backendGo, nil
						}
						return nil, fmt.Errorf("unknown client %s", peer)
					},
					Relay: relay.url, TLS: clientTLS(t), Streams: wlAllStreams,
				})
				if err != nil {
					t.Fatal(err)
				}
				defer l.Close()
				for i := 0; i < 200 && l.ParkedListenCount() == 0; i++ {
					time.Sleep(10 * time.Millisecond)
				}
				go func() {
					sess, err := l.Accept(ctx)
					if err != nil {
						done <- result{ends: map[string]string{"connect": err.Error()}}
						return
					}
					start := time.Now()
					got, ends := acceptEach(&goPeer{sess}, []string{"s1", "s2", wlBarrier}, 5*time.Second)
					r := result{ends: ends, took: time.Since(start)}
					for name := range got {
						r.got = append(r.got, name)
					}
					done <- r
				}()
			case sdkC:
				resolver := func(id string) (*PairingRecord, bool) {
					if id != bond.clientID.InstanceID() {
						return nil, false
					}
					return bond.backendCView, true
				}
				l, err := registerBackend(relay.host, relay.port, bond.backendID.InstanceID(), wlDgIDs, resolver)
				if err != nil {
					t.Fatal(err)
				}
				go func() {
					sess, rc := l.AcceptRC()
					if rc != 0 {
						done <- result{ends: map[string]string{"connect": rcConnectKind(rc)}}
						return
					}
					p, err := newCPeer(sess, nil, l)
					if err != nil {
						done <- result{ends: map[string]string{"connect": err.Error()}}
						return
					}
					start := time.Now()
					got, ends := acceptEach(p, []string{"s1", "s2", wlBarrier}, 5*time.Second)
					r := result{ends: ends, took: time.Since(start)}
					for name := range got {
						r.got = append(r.got, name)
					}
					done <- r
					p.free()
				}()
			}

			// The client opens s2 and the barrier, and never s1; it keeps the
			// session open for longer than the rendezvous window.
			sess, err := pigeon.Connect(ctx, &pigeon.ConnectArgs{Record: bond.clientGo, Identity: bond.clientID, TLS: clientTLS(t), Datagrams: wlDgIDs})
			if err != nil {
				t.Fatal(err)
			}
			defer sess.Close()
			for _, name := range []string{"s2", wlBarrier} {
				octx, ocancel := context.WithTimeout(ctx, 5*time.Second)
				_, err := sess.OpenStream(octx, name)
				ocancel()
				if err != nil {
					t.Fatalf("open %s: %v", name, err)
				}
			}
			// An accept of s1 first and s2 after it would take the whole
			// budget for s1 and find s2 reset at the 2 s rendezvous window.
			select {
			case r := <-done:
				if len(r.got) != 2 || r.ends["s1"] != kTimeout || len(r.ends) != 1 {
					t.Errorf("accepted %v, ended %v after %v: want s2 and the barrier accepted and s1 timed out", r.got, r.ends, r.took)
				}
			case <-time.After(30 * time.Second):
				t.Fatal("the responder never finished its accepts")
			}
		})
	}
}
