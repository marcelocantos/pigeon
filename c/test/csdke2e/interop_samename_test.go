// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build csdke2e

package csdke2e

import (
	"context"
	"crypto/tls"
	"fmt"
	"testing"
	"time"

	"github.com/marcelocantos/pigeon"
	"github.com/marcelocantos/pigeon/crypto"
)

// TestInteropSameNameStreams: a C client opens two streams with one name
// in one session and a Go backend accepts both; each carries its own
// traffic both ways (🎯T72.3, audit H3: v1 keyed a stream by its name
// alone, so two same-named streams shared a key and counter). Each stream
// has its own key (docs/protocol-v2.md section 11), which C's unit test
// test_same_name_unrelated_keystreams checks on the wire; this test
// checks the two implementations agree on it across the relay.
func TestInteropSameNameStreams(t *testing.T) {
	relay := startRelay(t)
	defer relay.stop()

	bond := mintInteropBond(t, t.TempDir(), relay.url, "same-name")
	ctx, cancel := context.WithTimeout(context.Background(), 20*time.Second)
	defer cancel()

	listener, _, err := pigeon.Register(ctx, &pigeon.RegisterArgs{
		Identity: bond.backendID,
		Pairing: func(id string) (*crypto.PairingRecord, error) {
			if id != bond.clientID.InstanceID() {
				return nil, fmt.Errorf("unknown client %q", id)
			}
			return bond.backendGo, nil
		},
		Relay: relay.url,
		TLS:   &tls.Config{InsecureSkipVerify: true},
	})
	if err != nil {
		t.Fatalf("pigeon.Register: %v", err)
	}
	defer listener.Close()

	// The backend echoes each of the two "chat" streams with its own
	// tag, in the order it accepts them.
	backendDone := make(chan error, 1)
	go func() {
		bsess, err := listener.Accept(ctx)
		if err != nil {
			backendDone <- fmt.Errorf("Accept: %w", err)
			return
		}
		defer bsess.Close()
		for i := 1; i <= 2; i++ {
			st, err := bsess.AcceptStream(ctx, "chat")
			if err != nil {
				backendDone <- fmt.Errorf("AcceptStream #%d: %w", i, err)
				return
			}
			msg, err := st.Recv(ctx)
			if err != nil {
				backendDone <- fmt.Errorf("Recv #%d: %w", i, err)
				return
			}
			if err := st.Send([]byte(fmt.Sprintf("backend stream %d got %s", i, msg))); err != nil {
				backendDone <- fmt.Errorf("Send #%d: %w", i, err)
				return
			}
		}
		backendDone <- nil
		<-ctx.Done()
	}()

	conn, err := connectClient(relay.host, relay.port,
		bond.backendID.InstanceID(), bond.clientID.InstanceID(),
		bond.clientCView, nil)
	if err != nil {
		t.Fatalf("connectClient: %v", err)
	}
	defer conn.Close()
	csess := conn.Session()

	first, err := csess.openStream("chat")
	if err != nil {
		t.Fatalf("openStream(chat) #1: %v", err)
	}
	if err := first.Send([]byte("one")); err != nil {
		t.Fatalf("Send #1: %v", err)
	}
	got, err := first.Recv()
	if err != nil {
		t.Fatalf("Recv #1: %v", err)
	}
	if want := "backend stream 1 got one"; string(got) != want {
		t.Fatalf("stream #1: got %q want %q", got, want)
	}

	second, err := csess.openStream("chat")
	if err != nil {
		t.Fatalf("openStream(chat) #2: %v", err)
	}
	if err := second.Send([]byte("two")); err != nil {
		t.Fatalf("Send #2: %v", err)
	}
	got, err = second.Recv()
	if err != nil {
		t.Fatalf("Recv #2: %v", err)
	}
	if want := "backend stream 2 got two"; string(got) != want {
		t.Fatalf("stream #2: got %q want %q", got, want)
	}

	select {
	case err := <-backendDone:
		if err != nil {
			t.Fatalf("backend: %v", err)
		}
	case <-time.After(10 * time.Second):
		t.Fatal("backend did not finish within 10s")
	}
}
