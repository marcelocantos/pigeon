// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"context"
	"errors"
	"io"
	"runtime"
	"sync"
	"testing"
	"time"

	"go.uber.org/goleak"
)

var (
	_ streamCtl = (*quicStreamWrapper)(nil)
	_ streamCtl = (*wtStreamWrapper)(nil)
	_ streamCtl = (*prefixedStream)(nil)
)

// startedPair is testSessionPair with both receive loops running and a
// short rendezvous window on the backend.
func startedPair(t *testing.T, a *testPairArgs) (client, backend *Session) {
	t.Helper()
	client, backend, _, _ = testSessionPair(t, a)
	backend.rendezvousWindow = 40 * time.Millisecond
	client.start()
	backend.start()
	return client, backend
}

// waitFor polls cond until it holds or the deadline passes.
func waitFor(t *testing.T, what string, cond func() bool) {
	t.Helper()
	deadline := time.Now().Add(2 * time.Second)
	for time.Now().Before(deadline) {
		if cond() {
			return
		}
		time.Sleep(2 * time.Millisecond)
	}
	t.Fatalf("timed out waiting for %s", what)
}

// expectReset waits for the peer to reset st.
func expectReset(t *testing.T, st *Stream) {
	t.Helper()
	ctx, cancel := context.WithTimeout(context.Background(), 2*time.Second)
	defer cancel()
	if _, err := st.Recv(ctx); !errors.Is(err, ErrStreamReset) {
		t.Fatalf("Recv: got %v, want ErrStreamReset", err)
	}
}

func TestDeliverIncomingStreamExpiresUnmatched(t *testing.T) {
	client, backend := startedPair(t, nil)
	st, err := client.OpenStream(context.Background(), "unexpected")
	if err != nil {
		t.Fatal(err)
	}
	waitFor(t, "the stream to park", func() bool { return backend.bufferedStreamCount() == 1 })
	// After the rendezvous window the backend resets it.
	expectReset(t, st)
	waitFor(t, "the park to empty", func() bool { return backend.bufferedStreamCount() == 0 })
}

func TestDeliverIncomingStreamCapsPerName(t *testing.T) {
	client, backend := startedPair(t, nil)
	backend.rendezvousWindow = time.Minute
	if _, err := client.OpenStream(context.Background(), "chat"); err != nil {
		t.Fatal(err)
	}
	waitFor(t, "the first stream to park", func() bool { return backend.bufferedStreamCount() == 1 })
	second, err := client.OpenStream(context.Background(), "chat")
	if err != nil {
		t.Fatal(err)
	}
	expectReset(t, second) // over the per-name cap: reset at once
	if n := backend.bufferedStreamCount(); n != 1 {
		t.Fatalf("buffered = %d, want 1", n)
	}
}

func TestDeliverIncomingStreamRespectsAllowlist(t *testing.T) {
	client, backend := startedPair(t, &testPairArgs{streams: []string{"chat"}})
	backend.rendezvousWindow = time.Minute
	nope, err := client.OpenStream(context.Background(), "nope")
	if err != nil {
		t.Fatal(err)
	}
	expectReset(t, nope)
	if backend.bufferedStreamCount() != 0 {
		t.Fatal("undeclared name was parked")
	}
	if _, err := client.OpenStream(context.Background(), "chat"); err != nil {
		t.Fatal(err)
	}
	waitFor(t, "the declared name to park", func() bool { return backend.bufferedStreamCount() == 1 })
}

// A library stream the receiver has no handler for is reset, never
// handed to the application (docs/protocol-v2.md section 11.5).
func TestLibraryStreamWithoutHandlerIsReset(t *testing.T) {
	client, backend := startedPair(t, &testPairArgs{streams: []string{"chat"}})
	for _, name := range []string{discoveryStreamName, lanControlStreamName} {
		st, err := client.openLibraryStream(name)
		if err != nil {
			t.Fatal(err)
		}
		expectReset(t, st)
	}
	if backend.bufferedStreamCount() != 0 {
		t.Fatal("a library stream was parked as an application stream")
	}
}

// Applications cannot open (or accept) a reserved library name: the
// name check refuses it before anything is sent.
func TestOpenStreamRefusesInvalidNames(t *testing.T) {
	client, _ := startedPair(t, nil)
	for _, name := range []string{"", discoveryStreamName, goAwayStreamName, "a\x00b", "\xff", string(make([]byte, 65))} {
		if _, err := client.OpenStream(context.Background(), name); !errors.Is(err, ErrStreamName) {
			t.Fatalf("OpenStream(%q): got %v, want ErrStreamName", name, err)
		}
		if _, err := client.AcceptStream(context.Background(), name); !errors.Is(err, ErrStreamName) {
			t.Fatalf("AcceptStream(%q): got %v, want ErrStreamName", name, err)
		}
	}
}

func TestAcceptStreamCancelRaceLeavesNothingParked(t *testing.T) {
	// Fable F10: a cancelled AcceptStream racing the delivery of a
	// stream must either return the stream or reset it; it is never
	// parked or dropped.
	client, backend := startedPair(t, nil)
	backend.rendezvousWindow = time.Minute
	const rounds = 50
	for i := 0; i < rounds; i++ {
		ctx, cancel := context.WithCancel(context.Background())
		got := make(chan *Stream, 1)
		go func() {
			st, _ := backend.AcceptStream(ctx, "s")
			got <- st
		}()
		opened, err := client.OpenStream(context.Background(), "s")
		if err != nil {
			t.Fatal(err)
		}
		time.Sleep(time.Duration(i%5) * 100 * time.Microsecond)
		cancel()
		if st := <-got; st != nil {
			_ = st.Reset() // Accept won: the test owns the stream
		}
		// Either way the client's stream ends in a reset. When cancel won
		// before delivery the stream parks once the accept loop reaches
		// it; drain the park until the reset arrives.
		deadline := time.Now().Add(2 * time.Second)
		for {
			backend.rejectParkedStreams()
			rctx, rcancel := context.WithTimeout(context.Background(), 20*time.Millisecond)
			_, err := opened.Recv(rctx)
			rcancel()
			if errors.Is(err, ErrStreamReset) {
				break
			}
			if !errors.Is(err, context.DeadlineExceeded) || time.Now().After(deadline) {
				t.Fatalf("round %d: Recv: %v, want ErrStreamReset", i, err)
			}
		}
	}
	if n := backend.bufferedStreamCount(); n != 0 {
		t.Fatalf("%d streams left parked", n)
	}
}

func TestAcceptStreamCancelThenDeliverResets(t *testing.T) {
	client, backend := startedPair(t, nil)
	ctx, cancel := context.WithCancel(context.Background())
	backend.deliverAfterPop = func() {
		cancel()
		time.Sleep(10 * time.Millisecond)
	}
	errc := make(chan error, 1)
	go func() {
		_, err := backend.AcceptStream(ctx, "s")
		errc <- err
	}()
	waitFor(t, "the waiter", func() bool {
		backend.streamMu.Lock()
		defer backend.streamMu.Unlock()
		return len(backend.pendingOpens["s"]) == 1
	})
	opened, err := client.OpenStream(context.Background(), "s")
	if err != nil {
		t.Fatal(err)
	}
	if err := <-errc; err == nil {
		t.Fatal("AcceptStream returned a stream after its context was cancelled")
	}
	expectReset(t, opened)
	if backend.bufferedStreamCount() != 0 {
		t.Fatal("raced stream still parked")
	}
}

// The go-away is a library stream sealed by the record layer: the peer
// drains (refuses new local opens) and the sender refuses new streams.
func TestGoAwayDrainsBothSides(t *testing.T) {
	client, backend := startedPair(t, nil)
	if err := backend.GoAway(); err != nil {
		t.Fatal(err)
	}
	if _, err := backend.OpenStream(context.Background(), "chat"); !errors.Is(err, ErrSessionDraining) {
		t.Fatalf("backend OpenStream after GoAway: %v, want ErrSessionDraining", err)
	}
	waitFor(t, "the client to drain", client.isDraining)
	if _, err := client.OpenStream(context.Background(), "chat"); !errors.Is(err, ErrSessionDraining) {
		t.Fatalf("client OpenStream after go-away: %v, want ErrSessionDraining", err)
	}
}

func TestUndeclaredStreamsDoNotGrowGoroutines(t *testing.T) {
	client, backend := startedPair(t, &testPairArgs{streams: []string{"chat"}})
	runtime.GC()
	before := runtime.NumGoroutine()
	for i := 0; i < 80; i++ {
		st, err := client.OpenStream(context.Background(), "nope")
		if err != nil {
			t.Fatal(err)
		}
		expectReset(t, st)
	}
	time.Sleep(20 * time.Millisecond)
	runtime.GC()
	if after := runtime.NumGoroutine(); after > before+8 {
		t.Fatalf("goroutines grew from %d to %d after 80 undeclared streams", before, after)
	}
	if backend.bufferedStreamCount() != 0 {
		t.Fatalf("undeclared streams parked: %d", backend.bufferedStreamCount())
	}
}

// openPair opens name on the client and accepts it on the backend.
func openPair(t *testing.T, client, backend *Session, name string) (*Stream, *Stream) {
	t.Helper()
	ctx, cancel := context.WithTimeout(context.Background(), 2*time.Second)
	defer cancel()
	type res struct {
		st  *Stream
		err error
	}
	accepted := make(chan res, 1)
	go func() {
		st, err := backend.AcceptStream(ctx, name)
		accepted <- res{st, err}
	}()
	c, err := client.OpenStream(ctx, name)
	if err != nil {
		t.Fatal(err)
	}
	r := <-accepted
	if r.err != nil {
		t.Fatal(r.err)
	}
	return c, r.st
}

func TestStreamCloseIsEOFAndTruncationIsDistinct(t *testing.T) {
	client, backend, cc, _ := testSessionPair(t, nil)
	client.start()
	backend.start()
	c, b := openPair(t, client, backend, "rpc")
	if err := c.Send([]byte("req")); err != nil {
		t.Fatal(err)
	}
	if err := c.CloseWrite(); err != nil {
		t.Fatal(err)
	}
	ctx := context.Background()
	if got, err := b.Recv(ctx); err != nil || string(got) != "req" {
		t.Fatalf("Recv: %q %v", got, err)
	}
	if _, err := b.Recv(ctx); !errors.Is(err, io.EOF) {
		t.Fatalf("after close record: %v, want io.EOF", err)
	}
	// The other direction still works after a half-close.
	if err := b.Send([]byte("resp")); err != nil {
		t.Fatal(err)
	}
	if got, err := c.Recv(ctx); err != nil || string(got) != "resp" {
		t.Fatalf("reply: %q %v", got, err)
	}

	// A FIN without a close record (the relay or a bug ending the QUIC
	// stream) is a truncation, never a clean end.
	_, b2 := openPair(t, client, backend, "trunc")
	// The core always sends a close record, so end the client's carrier
	// stream (the one just opened) directly.
	cc.mu.Lock()
	raw := cc.streams[len(cc.streams)-1]
	cc.mu.Unlock()
	if err := raw.CloseWrite(); err != nil {
		t.Fatal(err)
	}
	if _, err := b2.Recv(ctx); !errors.Is(err, ErrStreamTruncated) {
		t.Fatalf("FIN without close record: %v, want ErrStreamTruncated", err)
	}
}

// F11 (July audit): a cancelled Recv leaves no second reader behind. The
// read it started stays in place and the next Recv gets its result, so
// no message is lost; closing the session ends every reader goroutine.
func TestStreamRecvCancelLeaksNoReader(t *testing.T) {
	defer goleak.VerifyNone(t, goleak.IgnoreCurrent())

	client, backend, _, _ := testSessionPair(t, nil)
	client.start()
	backend.start()
	c, b := openPair(t, client, backend, "f11")

	runtime.GC()
	before := runtime.NumGoroutine()
	for i := 0; i < 50; i++ {
		ctx, cancel := context.WithTimeout(context.Background(), time.Millisecond)
		if _, err := b.Recv(ctx); !errors.Is(err, context.DeadlineExceeded) {
			t.Fatalf("cancelled Recv %d: %v", i, err)
		}
		cancel()
	}
	if after := runtime.NumGoroutine(); after > before+1 {
		t.Fatalf("cancelled Recvs left %d reader goroutines (want at most 1)", after-before)
	}

	// Concurrent Recv calls are serialised onto that one read.
	if err := c.Send([]byte("one")); err != nil {
		t.Fatal(err)
	}
	if err := c.Send([]byte("two")); err != nil {
		t.Fatal(err)
	}
	var wg sync.WaitGroup
	got := make(chan string, 2)
	for range 2 {
		wg.Add(1)
		go func() {
			defer wg.Done()
			msg, err := b.Recv(context.Background())
			if err != nil {
				t.Error(err)
				return
			}
			got <- string(msg)
		}()
	}
	wg.Wait()
	close(got)
	seen := map[string]bool{}
	for m := range got {
		seen[m] = true
	}
	if !seen["one"] || !seen["two"] {
		t.Fatalf("messages lost or duplicated: %v", seen)
	}

	// A read left pending by a cancelled Recv ends with the session.
	ctx, cancel := context.WithTimeout(context.Background(), time.Millisecond)
	_, _ = b.Recv(ctx)
	cancel()
	_ = client.Close()
	_ = backend.Close()
}
