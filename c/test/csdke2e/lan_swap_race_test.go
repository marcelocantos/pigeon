// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build csdke2e && pigeon_tamper

package csdke2e

// 🎯T97.18: a session survives a LAN upgrade over a slow LAN path.
//
// Until 2026-12-11 the backend swapped onto the LAN connection when the
// client's challenge verified and closed its relay carrier 50 ms later,
// whatever the client had done; the client swaps when "ok" reaches it over
// the LAN path. With any one-way delay over 50 ms the relay ended the
// client's relay connection first, the client read the end of its primary
// stream before it had swapped and reported the session lost, and the
// backend was lost with it. TestTamperLANDatagrams/extreme met that about
// one run in ten on a busy machine. This test's first form pinned the
// defect (commit e60fb9f): with a 100 ms path the session was lost every
// time.
//
// Now the backend is on the LAN connection before "ok" is written, and
// keeps its relay carrier until the client has left the relay (or
// lanUpgradeTimeout). The client leaves the relay 50 ms after its own
// swap, which the backend, already swapped, must not read as loss.

import (
	"context"
	"fmt"
	"testing"
	"time"

	"github.com/marcelocantos/pigeon"
	"github.com/marcelocantos/pigeon/crypto"
	"github.com/marcelocantos/pigeon/faultproxy"
)

func TestTamperSlowLANPathKeepsTheSession(t *testing.T) {
	relay := startTamperRelay(t)
	bond := mintInteropBond(t, t.TempDir(), relay.url, "lanslow")

	lan, err := pigeon.NewLANServer("127.0.0.1:0", nil)
	if err != nil {
		t.Fatal(err)
	}
	defer lan.Close()
	// 100 ms each way and no loss: "ok" reaches the client 100 ms after
	// the backend wrote it, twice the old grace.
	proxy, err := faultproxy.New(lan.Addr(), &faultproxy.Profile{Latency: 100 * time.Millisecond})
	if err != nil {
		t.Fatal(err)
	}
	defer proxy.Close()
	lan.SetAdvertisedAddr(proxy.Addr())

	ctx, cancel := context.WithTimeout(context.Background(), 90*time.Second)
	defer cancel()
	l, _, err := pigeon.Register(ctx, &pigeon.RegisterArgs{
		Identity: bond.backendID,
		Pairing: func(peer string) (*crypto.PairingRecord, error) {
			if peer == bond.clientID.InstanceID() {
				return bond.backendGo, nil
			}
			return nil, fmt.Errorf("unknown client %s", peer)
		},
		Relay: relay.url, TLS: clientTLS(t), Datagrams: wlDgIDs, Streams: wlAllStreams, LAN: lan,
	})
	if err != nil {
		t.Fatal(err)
	}
	defer l.Close()
	for i := 0; i < 200 && l.ParkedListenCount() == 0; i++ {
		time.Sleep(10 * time.Millisecond)
	}
	accepted := make(chan *pigeon.Session, 1)
	go func() {
		if s, err := l.Accept(ctx); err == nil {
			accepted <- s
		}
	}()

	sess, err := pigeon.Connect(ctx, &pigeon.ConnectArgs{Record: bond.clientGo, Identity: bond.clientID, TLS: clientTLS(t), Datagrams: wlDgIDs, PreferLAN: true})
	if err != nil {
		t.Fatal(err)
	}
	defer sess.Close()
	var back *pigeon.Session
	select {
	case back = <-accepted:
	case <-ctx.Done():
		t.Fatal("the backend never accepted the session")
	}
	defer back.Close()

	select {
	case <-sess.LANReady():
	case <-sess.Done():
		t.Fatalf("the client's session ended before it moved to the LAN path: %v", sess.Err())
	case <-time.After(15 * time.Second):
		t.Fatal("the client neither moved to the LAN path nor ended")
	}
	// Past both sides' grace, the client's close of its relay carrier and
	// the relay's teardown of the backend's.
	select {
	case <-sess.Done():
		t.Fatalf("the client's session ended after the move (UsingLAN=%v): %v", sess.UsingLAN(), sess.Err())
	case <-back.Done():
		t.Fatalf("the backend's session ended after the move (UsingLAN=%v): %v", back.UsingLAN(), back.Err())
	case <-time.After(3 * time.Second):
	}
	if !sess.UsingLAN() || !back.UsingLAN() {
		t.Fatalf("not both on the LAN path: client %v, backend %v", sess.UsingLAN(), back.UsingLAN())
	}

	// The session works on the LAN path, and ends cleanly on it.
	cli, resp := &wlog{side: "client"}, &wlog{side: "responder"}
	respDone := make(chan struct{})
	go func() {
		defer close(respDone)
		runWorkload(false, &goPeer{back}, resp, defaultBudget)
	}()
	runWorkload(true, &goPeer{sess}, cli, defaultBudget)
	select {
	case <-respDone:
	case <-ctx.Done():
		t.Fatal("the backend's workload never finished")
	}
	for _, d := range []struct {
		name     string
		from, to *wlog
	}{{"client to backend", cli, resp}, {"backend to client", resp, cli}} {
		if g, s := deliveredStreams(d.from, d.to); g != s || s == 0 {
			t.Errorf("%s: delivered %d of %d stream messages on the LAN path", d.name, g, s)
		}
	}
	for _, who := range []*wlog{cli, resp} {
		if k := who.first("SESSION", ""); !cleanSession(k) {
			t.Errorf("%s session ended %q, want a clean close", who.side, k)
		}
	}
	if t.Failed() {
		t.Logf("logs:\n%s%s", cli.dump(), resp.dump())
	}
}
