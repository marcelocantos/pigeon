// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon_test

import (
	"context"
	"errors"
	"io"
	"testing"
	"time"

	"github.com/marcelocantos/pigeon"
)

// TestRelayPassesAReceiversStopToTheSender (🎯T97.12): a receiver that
// stops reading a stream while its sender is silent is heard by the
// sender. The relay, parked reading a sender that has nothing more to
// say, passes the STOP_SENDING on at once: the sender's stream ends (its
// receive returns the receiver's close record as io.EOF, never a
// truncation, and its next send fails), and a sender that had used its
// whole allowance of streams, none of them finished, can open again.
// Without the relay passing it on, the senders' streams stay open at the
// relay for the life of the session.
func TestRelayPassesAReceiversStopToTheSender(t *testing.T) {
	for _, carrier := range releaseCarriers {
		t.Run(carrier.name, func(t *testing.T) {
			t.Parallel()
			backend, client, _, _ := pairedSessionCarrier(t, nil, carrier.webTransport)
			ctx, cancel := context.WithTimeout(context.Background(), 2*time.Minute)
			defer cancel()

			// The receiver's application takes every stream and holds it. A
			// stream that arrives while no AcceptStream waits for its name is
			// parked (one per name) or, beyond that, reset
			// (DefaultMaxBufferedStreams), so every stream must find a waiter
			// the moment it arrives: one waiter for each stream the sender
			// can open (the test fails past 150), each used once, all
			// waiting before the first stream is opened. A pool whose waiters
			// loop back to wait again loses the streams that arrive in the
			// moments a waiter is not waiting, and a machine that is slow to
			// schedule those waiters (a loaded one) loses several: "the
			// receiver holds 99 of the 105 streams".
			const maxStreams = 150
			held := make(chan *pigeon.Stream, maxStreams)
			for w := 0; w < maxStreams; w++ {
				go func() {
					if st, err := backend.AcceptStream(ctx, "silent"); err == nil {
						held <- st
					}
				}()
			}
			waitDeadline := time.Now().Add(30 * time.Second)
			for backend.PendingAcceptCount("silent") < maxStreams {
				if time.Now().After(waitDeadline) {
					t.Fatalf("only %d of %d receiver waiters are waiting", backend.PendingAcceptCount("silent"), maxStreams)
				}
				time.Sleep(5 * time.Millisecond)
			}

			// The sender uses up its allowance: streams that say one thing and
			// then nothing, and are never finished.
			var senders []*pigeon.Stream
			for {
				octx, ocancel := context.WithTimeout(ctx, time.Second)
				st, err := client.OpenStream(octx, "silent")
				ocancel()
				if err != nil {
					if !errors.Is(err, context.DeadlineExceeded) {
						t.Fatalf("open %d: %v", len(senders), err)
					}
					break // no stream credit left: the allowance is used up
				}
				if err := st.Send([]byte("only")); err != nil {
					t.Fatalf("send %d: %v", len(senders), err)
				}
				senders = append(senders, st)
				if len(senders) > maxStreams {
					t.Fatalf("%d streams open: the allowance did not stop the sender", len(senders))
				}
			}
			if len(senders) < 90 {
				t.Fatalf("only %d streams opened before the credit ran out", len(senders))
			}

			// The receiver stops reading every one it holds.
			time.Sleep(500 * time.Millisecond)
			for i := 0; i < len(senders); i++ {
				select {
				case st := <-held:
					if err := st.Close(); err != nil {
						t.Fatalf("close %d: %v", i, err)
					}
				case <-time.After(10 * time.Second):
					t.Fatalf("the receiver holds %d of the %d streams", i, len(senders))
				}
			}

			// Every sender hears it: the receiver's close record, as a clean end.
			for i, st := range senders {
				rctx, rcancel := context.WithTimeout(ctx, 10*time.Second)
				_, err := st.Recv(rctx)
				rcancel()
				if !errors.Is(err, io.EOF) {
					t.Fatalf("sender %d: recv %v, want io.EOF (the end the receiver's Close made)", i, err)
				}
			}
			// ...and its stream is stopped: a send now fails once the stop has
			// arrived, which is soon, though the sender said nothing to learn it by.
			last := senders[len(senders)-1]
			deadline := time.Now().Add(10 * time.Second)
			for last.Send([]byte("more")) == nil {
				if time.Now().After(deadline) {
					t.Fatal("the sender's stream was never stopped")
				}
				time.Sleep(20 * time.Millisecond)
			}

			// A half-close of a stream the receiver has stopped is not an error:
			// a request sent just before the responder replied and closed.
			if err := last.CloseWrite(); err != nil {
				t.Fatalf("CloseWrite of a stopped stream: %v", err)
			}

			// The slots are back: the sender opens a second allowance's worth
			// without having finished or closed a single stream.
			for i := 0; i < len(senders); i++ {
				octx, ocancel := context.WithTimeout(ctx, 15*time.Second)
				st, err := client.OpenStream(octx, "again")
				ocancel()
				if err != nil {
					t.Fatalf("open again %d: %v", i, err)
				}
				if err := st.Close(); err != nil {
					t.Fatalf("close again %d: %v", i, err)
				}
			}
			for _, st := range senders {
				_ = st.Close()
			}
		})
	}
}
