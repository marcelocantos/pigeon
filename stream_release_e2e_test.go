// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon_test

import (
	"context"
	"errors"
	"fmt"
	"io"
	"runtime"
	"testing"
	"time"

	"github.com/marcelocantos/pigeon"
	"github.com/marcelocantos/pigeon/cwire"
)

var releaseCarriers = []struct {
	name         string
	webTransport bool
}{{"quic", false}, {"webtransport", true}}

// settledGoroutines is the process's goroutine count once it has stopped
// changing (the relay, both sessions and the test share a process).
func settledGoroutines() int {
	last, steady := -1, 0
	for deadline := time.Now().Add(10 * time.Second); time.Now().Before(deadline); {
		n := runtime.NumGoroutine()
		if n == last {
			if steady++; steady >= 6 {
				return n
			}
		} else {
			last, steady = n, 0
		}
		time.Sleep(50 * time.Millisecond)
	}
	return runtime.NumGoroutine()
}

// stableGoroutines waits for the process's goroutine count to settle at or
// below limit.
func stableGoroutines(limit int) int {
	deadline := time.Now().Add(10 * time.Second)
	for {
		n := runtime.NumGoroutine()
		if n <= limit || time.Now().After(deadline) {
			return n
		}
		time.Sleep(50 * time.Millisecond)
	}
}

// TestE2EFinishedStreamsHoldNothing (🎯T97.12): a session runs far more
// request/response streams than a QUIC peer may have open at once, where
// the responder replies, closes and never reads the requester's end. Every
// stream succeeds, and after thousands of streams each side holds as many
// stream objects, transport handles and goroutines as after the first ten.
func TestE2EFinishedStreamsHoldNothing(t *testing.T) {
	rounds := 10000
	if testing.Short() {
		rounds = 250
	}
	for _, carrier := range releaseCarriers {
		t.Run(carrier.name, func(t *testing.T) {
			t.Parallel()
			backend, client, _, _ := pairedSessionCarrier(t, nil, carrier.webTransport)
			// The session helper's context is for a short test; this one runs
			// thousands of streams.
			ctx, cancel := context.WithTimeout(context.Background(), 5*time.Minute)
			t.Cleanup(cancel)

			type held struct{ streams, handles int }
			holds := func(s *pigeon.Session) held {
				return held{s.LiveStreams(), s.TransportHandles()}
			}
			var after10 struct {
				backend, client held
				goroutines      int
			}

			errCh := make(chan error, 1)
			go func() {
				for i := 0; i < rounds; i++ {
					st, err := backend.AcceptStream(ctx, "rpc")
					if err != nil {
						errCh <- fmt.Errorf("backend accept %d: %w", i, err)
						return
					}
					req, err := st.Recv(ctx)
					if err != nil {
						errCh <- fmt.Errorf("backend recv %d: %w", i, err)
						return
					}
					if err := st.Send(req); err != nil {
						errCh <- fmt.Errorf("backend send %d: %w", i, err)
						return
					}
					// Done with the stream: the requester's close record
					// and FIN are never read.
					if err := st.Close(); err != nil {
						errCh <- fmt.Errorf("backend close %d: %w", i, err)
						return
					}
				}
				errCh <- nil
			}()

			for i := 0; i < rounds; i++ {
				st, err := client.OpenStream(ctx, "rpc")
				if err != nil {
					t.Fatalf("open stream %d: %v", i, err)
				}
				want := fmt.Sprintf("ping %d", i)
				if err := st.Send([]byte(want)); err != nil {
					t.Fatalf("send %d: %v", i, err)
				}
				if err := st.CloseWrite(); err != nil {
					t.Fatalf("close write %d: %v", i, err)
				}
				got, err := st.Recv(ctx)
				if err != nil {
					t.Fatalf("stream %d: recv: %v", i, err)
				}
				if string(got) != want {
					t.Fatalf("stream %d: got %q, want %q", i, got, want)
				}
				if _, err := st.Recv(ctx); !errors.Is(err, io.EOF) {
					t.Fatalf("stream %d ended with %v, want EOF", i, err)
				}
				if err := st.Close(); err != nil {
					t.Fatalf("close %d: %v", i, err)
				}
				if i == 9 {
					after10.backend, after10.client = holds(backend), holds(client)
					after10.goroutines = settledGoroutines()
				}
			}
			if err := <-errCh; err != nil {
				t.Fatal(err)
			}

			if got := holds(client); got != after10.client {
				t.Errorf("client holds %+v after %d streams, %+v after ten", got, rounds, after10.client)
			}
			if got := holds(backend); got != after10.backend {
				t.Errorf("backend holds %+v after %d streams, %+v after ten", got, rounds, after10.backend)
			}
			const goroutineSlack = 12 // timers and in-flight bridges of the last streams
			if n := stableGoroutines(after10.goroutines + goroutineSlack); n > after10.goroutines+goroutineSlack {
				t.Errorf("%d goroutines after %d streams, %d after ten", n, rounds, after10.goroutines)
			}
		})
	}
}

// TestE2EAbandonedStreamsReturnTheirSlot (🎯T97.12): a responder that
// closes each stream the moment it arrives, never reading it, does not
// exhaust its peer's allowance of streams: the requester, still sending,
// is stopped, sees the responder's close record and carries on to the next
// stream, past the QUIC allowance.
func TestE2EAbandonedStreamsReturnTheirSlot(t *testing.T) {
	const rounds = 250
	for _, carrier := range releaseCarriers {
		t.Run(carrier.name, func(t *testing.T) {
			t.Parallel()
			backend, client, ctx, _ := pairedSessionCarrier(t, nil, carrier.webTransport)

			errCh := make(chan error, 1)
			go func() {
				for i := 0; i < rounds; i++ {
					st, err := backend.AcceptStream(ctx, "rpc")
					if err != nil {
						errCh <- fmt.Errorf("backend accept %d: %w", i, err)
						return
					}
					if err := st.Close(); err != nil {
						errCh <- fmt.Errorf("backend close %d: %w", i, err)
						return
					}
				}
				errCh <- nil
			}()

			for i := 0; i < rounds; i++ {
				rctx, cancel := context.WithTimeout(ctx, 20*time.Second)
				st, err := client.OpenStream(rctx, "rpc")
				if err != nil {
					cancel()
					t.Fatalf("open stream %d: %v", i, err)
				}
				// The responder may already have stopped reading; that is
				// not an error of the requester's.
				_ = st.Send([]byte("never read"))
				// The responder's close record ends its direction.
				if _, err := st.Recv(rctx); !errors.Is(err, io.EOF) && !pigeon.IsStreamReset(err) {
					cancel()
					t.Fatalf("stream %d: recv: %v, want the end the responder's Close made", i, err)
				}
				_ = st.Close()
				cancel()
			}
			if err := <-errCh; err != nil {
				t.Fatal(err)
			}
			if n := backend.LiveStreams(); n != 0 {
				t.Errorf("backend holds %d streams", n)
			}
			if n := client.LiveStreams(); n != 0 {
				t.Errorf("client holds %d streams", n)
			}
		})
	}
}

// TestE2ECloseEndsBlockedRecv (🎯T97.12): Close does not wait for a Recv
// in progress on the stream: it stops the read (the QUIC stream's
// CancelRead), the Recv returns an error naming the close, and the peer,
// still sending, is told to stop.
func TestE2ECloseEndsBlockedRecv(t *testing.T) {
	for _, carrier := range releaseCarriers {
		t.Run(carrier.name, func(t *testing.T) {
			t.Parallel()
			backend, client, ctx, _ := pairedSessionCarrier(t, nil, carrier.webTransport)

			up, err := client.OpenStream(ctx, "idle")
			if err != nil {
				t.Fatal(err)
			}
			if err := up.Send([]byte("hello")); err != nil {
				t.Fatal(err)
			}
			down, err := backend.AcceptStream(ctx, "idle")
			if err != nil {
				t.Fatal(err)
			}
			if _, err := down.Recv(ctx); err != nil {
				t.Fatal(err)
			}

			recvErr := make(chan error, 1)
			go func() {
				_, err := down.Recv(context.Background()) // parks: the peer says nothing more
				recvErr <- err
			}()
			time.Sleep(200 * time.Millisecond)

			closed := make(chan error, 1)
			go func() { closed <- down.Close() }()
			select {
			case err := <-closed:
				if err != nil {
					t.Fatalf("Close: %v", err)
				}
			case <-time.After(10 * time.Second):
				t.Fatal("Close waited for the Recv in progress")
			}
			select {
			case err := <-recvErr:
				if !errors.Is(err, cwire.ErrClosed) {
					t.Fatalf("Recv in progress at Close: %v, want ErrClosed", err)
				}
			case <-time.After(10 * time.Second):
				t.Fatal("the Recv in progress never returned")
			}
			// The peer sees the responder's close record and then a stop.
			rctx, cancel := context.WithTimeout(ctx, 10*time.Second)
			defer cancel()
			if _, err := up.Recv(rctx); !errors.Is(err, io.EOF) {
				t.Fatalf("the peer's Recv after the Close: %v, want io.EOF", err)
			}
			_ = up.Close()
		})
	}
}
