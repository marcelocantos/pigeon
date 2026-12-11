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

			// No more than after ten, not exactly as many: the snapshot after
			// the tenth stream can catch that stream's release still in
			// flight on the other side (seen: {1 2} after ten, {0 1} at the
			// end, reported as a failure by an exact comparison). A leak
			// grows with the rounds and is far above either.
			more := func(got, base held) bool { return got.streams > base.streams || got.handles > base.handles }
			if got := holds(client); more(got, after10.client) {
				t.Errorf("client holds %+v after %d streams, %+v after ten", got, rounds, after10.client)
			}
			if got := holds(backend); more(got, after10.backend) {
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
// exhaust its peer's allowance of streams. The requester sends one
// message, never ends the stream and never closes it, so what returns its
// slot is the relay telling it the responder stopped reading: the
// requester's receive ends with the responder's close record (io.EOF, not
// a truncation or a reset) and its next stream opens, past the QUIC
// allowance. A hundred and fifty streams more than the allowance would
// stall at the hundredth without that.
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

			var kept []*pigeon.Stream // never finished by the requester
			for i := 0; i < rounds; i++ {
				// OpenStream waits for the peer's stream credit.
				st, err := client.OpenStream(ctx, "rpc")
				if err != nil {
					t.Fatalf("open stream %d: %v", i, err)
				}
				kept = append(kept, st)
				// The responder may already have stopped reading; that is
				// not an error of the requester's.
				_ = st.Send([]byte("never read"))
				// The responder's close record ends its direction.
				if _, err := st.Recv(ctx); !errors.Is(err, io.EOF) {
					t.Fatalf("stream %d: recv: %v, want io.EOF (the end the responder's Close made)", i, err)
				}
			}
			if err := <-errCh; err != nil {
				t.Fatal(err)
			}
			for _, st := range kept {
				_ = st.Close()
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

// TestE2EWhatAPeerCanMakeASessionHold (🎯T97.12): a paired peer that opens
// streams and never finishes them can make the other side hold at most
// the QUIC allowance of 100 unfinished streams, plus (per name) the parked
// stream of an AcceptStream nobody has called, which is reset after
// DefaultStreamRendezvous; the session stays usable throughout, and once
// the receiver closes what it holds the sender's slots come back, though
// the sender never ended its streams.
func TestE2EWhatAPeerCanMakeASessionHold(t *testing.T) {
	const quicAllowance = 100
	for _, carrier := range releaseCarriers {
		t.Run(carrier.name, func(t *testing.T) {
			t.Parallel()
			backend, client, ctx, _ := pairedSessionCarrier(t, nil, carrier.webTransport)

			// Streams nobody accepts: one per name is parked, the rest are
			// reset at once, and the parked one is reset when the rendezvous
			// window ends. None of them accumulates, and the sender never
			// runs out of streams: OpenStream waits for each slot.
			for i := 0; i < 3*quicAllowance; i++ {
				st, err := client.OpenStream(ctx, "unaccepted")
				if err != nil {
					t.Fatalf("open unaccepted %d: %v", i, err)
				}
				// The receiver may already have refused the stream, and the relay
				// told us: a send that fails for that is not an error here.
				_ = st.Send([]byte("held"))
				// Not finished: the relay returns its slot when the receiver
				// refuses it.
				defer st.Close()
			}
			time.Sleep(500 * time.Millisecond)
			if n := backend.BufferedStreamCount(); n > pigeon.DefaultMaxBufferedStreams {
				t.Errorf("%d unaccepted streams parked, cap %d", n, pigeon.DefaultMaxBufferedStreams)
			}
			if n := backend.LiveStreams(); n > pigeon.DefaultMaxBufferedStreams {
				t.Errorf("backend holds %d streams for a peer that none of the application accepted, cap %d", n, pigeon.DefaultMaxBufferedStreams)
			}
			time.Sleep(pigeon.DefaultStreamRendezvous + time.Second)
			if n := backend.LiveStreams(); n != 0 {
				t.Errorf("backend holds %d streams after the rendezvous window", n)
			}

			// Streams the application accepts and the peer never finishes: the
			// peer's own allowance of 100 bounds what is open at once.
			accepted := make(chan *pigeon.Stream, 4*quicAllowance)
			// Accepting is a pool of waiters: a stream that arrives while none
			// waits is parked (one per name) or reset, and a reset returns its
			// sender a slot, which is not what this part measures.
			for w := 0; w < 16; w++ {
				go func() {
					for {
						st, err := backend.AcceptStream(ctx, "work")
						if err != nil {
							return
						}
						accepted <- st
					}
				}()
			}
			opened := 0
			var kept []*pigeon.Stream
			for {
				// With no credit left OpenStream waits, and the short context
				// ends the wait: this is the allowance, not an accident.
				octx, cancel := context.WithTimeout(ctx, time.Second)
				st, err := client.OpenStream(octx, "work")
				cancel()
				if err != nil {
					if !errors.Is(err, context.DeadlineExceeded) {
						t.Fatalf("open work %d: %v, want the wait to end with the context", opened, err)
					}
					break
				}
				if err := st.Send([]byte("held")); err != nil {
					t.Fatalf("send work %d: %v", opened, err)
				}
				kept = append(kept, st)
				opened++
				if opened > quicAllowance+20 {
					t.Fatalf("a peer opened %d unfinished streams: more than the QUIC allowance of %d", opened, quicAllowance)
				}
			}
			time.Sleep(500 * time.Millisecond)
			live := backend.LiveStreams()
			if opened < quicAllowance-4 || opened > quicAllowance+2 {
				t.Errorf("a peer opened %d unfinished streams, want about the QUIC allowance of %d (the stream the relay was still handing over may add one or two)", opened, quicAllowance)
			}
			if live > opened {
				t.Errorf("the backend holds %d streams for %d the peer opened", live, opened)
			}
			t.Logf("a peer opened %d unfinished streams; the backend holds %d", opened, live)

			// The receiver finishes with what it holds: the sender's slots come
			// back although the sender never ended or closed its streams.
			for len(accepted) > 0 {
				_ = (<-accepted).Close()
			}
			actx, cancel := context.WithTimeout(ctx, 15*time.Second)
			defer cancel()
			ok, err := client.OpenStream(actx, "after")
			if err != nil {
				t.Fatalf("open after: %v", err)
			}
			if err := ok.Send([]byte("hi")); err != nil {
				t.Fatalf("send after: %v", err)
			}
			if _, err := backend.AcceptStream(actx, "after"); err != nil {
				t.Fatalf("accept after: %v", err)
			}
			for _, st := range kept {
				_ = st.Close()
			}
		})
	}
}

// TestE2EAbandoningStreamsThePeerOpened (🎯T97.12): the other direction of
// the abandoned-stream case. The backend opens streams toward the client,
// sends one message on each and closes it; the client reads that message
// and closes the stream without reading it to its end. Well past the QUIC
// allowance of streams, each side's close returns its slot.
func TestE2EAbandoningStreamsThePeerOpened(t *testing.T) {
	const rounds = 250
	for _, carrier := range releaseCarriers {
		t.Run(carrier.name, func(t *testing.T) {
			t.Parallel()
			backend, client, ctx, _ := pairedSessionCarrier(t, nil, carrier.webTransport)

			errCh := make(chan error, 1)
			go func() {
				for i := 0; i < rounds; i++ {
					req, err := backend.AcceptStream(ctx, "ask")
					if err != nil {
						errCh <- fmt.Errorf("backend accept %d: %w", i, err)
						return
					}
					tick, err := backend.OpenStream(ctx, "tick")
					if err != nil {
						errCh <- fmt.Errorf("backend open %d: %w", i, err)
						return
					}
					if err := tick.Send([]byte("tick")); err != nil {
						errCh <- fmt.Errorf("backend send %d: %w", i, err)
						return
					}
					if err := tick.Close(); err != nil {
						errCh <- fmt.Errorf("backend close %d: %w", i, err)
						return
					}
					_ = req.Close()
				}
				errCh <- nil
			}()

			for i := 0; i < rounds; i++ {
				ask, err := client.OpenStream(ctx, "ask")
				if err != nil {
					t.Fatalf("open ask %d: %v", i, err)
				}
				tick, err := client.AcceptStream(ctx, "tick")
				if err != nil {
					select {
					case berr := <-errCh:
						t.Fatalf("accept tick %d: %v (backend: %v)", i, err, berr)
					default:
					}
					t.Fatalf("accept tick %d: %v (client holds %d streams, %d handles; buffered %d; backend holds %d streams, %d handles)", i, err, client.LiveStreams(), client.TransportHandles(), client.BufferedStreamCount(), backend.LiveStreams(), backend.TransportHandles())
				}
				if got, err := tick.Recv(ctx); err != nil || string(got) != "tick" {
					t.Fatalf("tick %d: %q, %v", i, got, err)
				}
				_ = tick.Close()
				_ = ask.Close()
			}
			if err := <-errCh; err != nil {
				t.Fatal(err)
			}
		})
	}
}
