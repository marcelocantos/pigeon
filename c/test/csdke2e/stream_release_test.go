// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build csdke2e

package csdke2e

import (
	"context"
	"fmt"
	"testing"
	"time"

	"github.com/marcelocantos/pigeon"
	"github.com/marcelocantos/pigeon/crypto"
)

// openWhenCredit opens a stream, servicing the connection and trying again
// for a few seconds when the transport has no slot for it yet. The C SDK has
// no I/O thread: a stream just freed gives its slot back only when the
// transport reads the peer's acknowledgement, inside a later call, so a loop
// that opens streams back to back finds the table full now and then (an
// application's event loop drives the connection between them). A stream
// whose release is broken never gives its slot back, and this fails after
// the wait.
func openWhenCredit(s *sessionHandle, name string) (*streamHandle, error) {
	deadline := time.Now().Add(5 * time.Second)
	for {
		s.drive(2)
		st, err := s.openStream(name)
		if err == nil || time.Now().After(deadline) {
			return st, err
		}
		s.drive(20)
	}
}

// 🎯T97.12: a stream the C SDK has finished with holds nothing. The C
// client finishes a stream with pigeon_stream_close_write and
// pigeon_stream_free: the free stops reading (STOP_SENDING for a read half
// that is not at its end), wipes the keys and returns the stream's slot, so
// a session's life is not limited to 100 streams. A Go backend (Stream.Close,
// the same finish) answers.
//
// Three shapes, each well past one hop's allowance of 100 streams (250):
//   - the C client reads the reply and the end, then frees;
//   - the C client frees right after the reply, never reading the end;
//   - the Go backend opens streams toward the C client and leaves each open
//     until the client's next request; the C client reads one message and
//     frees it, which stops the read and resets the write side.
//
// The backend closes each reply stream the moment it has replied, never
// reading the client's end: the relay passes that stop on to the client's
// stream, which is what returns the client's slot at the relay.
func TestCSDKStreamsFinishedByFreeReturnTheirSlots(t *testing.T) {
	relay := startRelay(t)
	defer relay.stop()
	bond := mintInteropBond(t, t.TempDir(), relay.url, "release")

	const rounds = 250
	ctx, cancel := context.WithTimeout(context.Background(), 4*time.Minute)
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
		TLS:   clientTLS(t),
	})
	if err != nil {
		t.Fatalf("pigeon.Register: %v", err)
	}
	defer listener.Close()

	backendDone := make(chan error, 1)
	go func() {
		bsess, err := listener.Accept(ctx)
		if err != nil {
			backendDone <- fmt.Errorf("Accept: %w", err)
			return
		}
		defer bsess.Close()
		var prevTick *pigeon.Stream // the last "tick" stream, still open
		// One reply per "rpc" stream, then Close without reading the client's
		// end; a request "tick" also opens a "tick" stream toward the client.
		for i := 0; i < 3*rounds; i++ {
			st, err := bsess.AcceptStream(ctx, "rpc")
			if err != nil {
				backendDone <- fmt.Errorf("backend accept %d: %w", i, err)
				return
			}
			req, err := st.Recv(ctx)
			if err != nil {
				backendDone <- fmt.Errorf("backend recv %d: %w", i, err)
				return
			}
			if string(req) == "tick" {
				if prevTick != nil {
					_ = prevTick.Close() // the client freed it long ago
				}
				tick, err := bsess.OpenStream(ctx, "tick")
				if err != nil {
					backendDone <- fmt.Errorf("backend open tick %d: %w", i, err)
					return
				}
				if err := tick.Send([]byte("tick")); err != nil {
					backendDone <- fmt.Errorf("backend send tick %d: %w", i, err)
					return
				}
				// Left open for now: the client's free stops the read and resets the
				// write side, without waiting for this side to finish.
				prevTick = tick
			}
			if err := st.Send(append([]byte("rpc: "), req...)); err != nil {
				backendDone <- fmt.Errorf("backend send %d: %w", i, err)
				return
			}
			_ = st.Close()
		}
		backendDone <- nil
	}()

	conn, err := connectClient(relay.host, relay.port,
		bond.backendID.InstanceID(), bond.clientID.InstanceID(), bond.clientCView, nil)
	if err != nil {
		t.Fatalf("connectClient: %v", err)
	}
	defer conn.Close()
	csess := conn.Session()

	// 1. Read the reply and the end, then free.
	for i := 0; i < rounds; i++ {
		st, err := openWhenCredit(csess, "rpc")
		if err != nil {
			t.Fatalf("round %d: open: %v", i, err)
		}
		if err := st.Send([]byte(fmt.Sprintf("req %d", i))); err != nil {
			t.Fatalf("round %d: send: %v", i, err)
		}
		if err := st.CloseWrite(); err != nil {
			t.Fatalf("round %d: close write: %v", i, err)
		}
		got, rc := st.RecvRC()
		if rc < 0 || string(got) != fmt.Sprintf("rpc: req %d", i) {
			t.Fatalf("round %d: reply %q rc %d", i, got, rc)
		}
		if _, rc := st.RecvRC(); rc != errEOF {
			t.Fatalf("round %d: end rc %d, want EOF %d", i, rc, errEOF)
		}
		st.Free()
	}

	// 2. Free right after the reply: the end is never read.
	for i := 0; i < rounds; i++ {
		st, err := openWhenCredit(csess, "rpc")
		if err != nil {
			t.Fatalf("abandon %d: open: %v", i, err)
		}
		if err := st.Send([]byte(fmt.Sprintf("abandon %d", i))); err != nil {
			t.Fatalf("abandon %d: send: %v", i, err)
		}
		got, rc := st.RecvRC()
		if rc < 0 || string(got) != fmt.Sprintf("rpc: abandon %d", i) {
			t.Fatalf("abandon %d: reply %q rc %d", i, got, rc)
		}
		_ = st.CloseWrite()
		st.Free()
	}

	// 3. Streams the backend opens: read one message and free.
	for i := 0; i < rounds; i++ {
		rpc, err := openWhenCredit(csess, "rpc")
		if err != nil {
			t.Fatalf("tick %d: open: %v", i, err)
		}
		if err := rpc.Send([]byte("tick")); err != nil {
			t.Fatalf("tick %d: send: %v", i, err)
		}
		tick, err := csess.acceptStream("tick")
		if err != nil {
			select {
			case berr := <-backendDone:
				t.Fatalf("tick %d: accept: %v (backend: %v)", i, err, berr)
			default:
			}
			t.Fatalf("tick %d: accept: %v", i, err)
		}
		if got, rc := tick.RecvRC(); rc < 0 || string(got) != "tick" {
			t.Fatalf("tick %d: message %q rc %d", i, got, rc)
		}
		_ = tick.CloseWrite()
		tick.Free()
		if got, rc := rpc.RecvRC(); rc < 0 || string(got) != "rpc: tick" {
			t.Fatalf("tick %d: reply %q rc %d", i, got, rc)
		}
		_ = rpc.CloseWrite()
		rpc.Free()
	}

	select {
	case err := <-backendDone:
		if err != nil {
			t.Fatal(err)
		}
	case <-time.After(30 * time.Second):
		t.Fatal("the backend did not finish its streams")
	}
}
