// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package cwire_test

import (
	"errors"
	"io"
	"sync"
	"testing"
	"time"
	"unsafe"

	"github.com/marcelocantos/pigeon/cwire"
)

// chanStream is one direction's inbox of one stream: frames the peer
// sent, an end of stream, and what the reader did to it.
type chanStream struct {
	frames  [][]byte
	fin     bool
	holdFIN bool // a FIN waits for releaseFIN
	pending bool // a FIN was requested while held
	reset   bool
	stopped bool // the reader stopped reading (STOP_SENDING)
}

// chanTransport is one endpoint of a blocking in-memory transport with
// the surface of a QUIC carrier: per-stream FIN, reset, stop-reading, and
// a count of the handles the session released. Both endpoints share a
// stream's handle value.
type chanTransport struct {
	mu   *sync.Mutex
	cond *sync.Cond

	in      map[unsafe.Pointer]*chanStream // what this endpoint reads
	peer    *chanTransport
	accept  []unsafe.Pointer
	holdFIN bool

	lastOpened unsafe.Pointer
	aborted    []uint64
	released   map[unsafe.Pointer]int
	stops      map[unsafe.Pointer]int
}

func newChanTransports() (a, b *chanTransport) {
	mu := &sync.Mutex{}
	mk := func() *chanTransport {
		return &chanTransport{
			mu: mu, cond: sync.NewCond(mu),
			in:       map[unsafe.Pointer]*chanStream{},
			released: map[unsafe.Pointer]int{},
			stops:    map[unsafe.Pointer]int{},
		}
	}
	a, b = mk(), mk()
	a.peer, b.peer = b, a
	return a, b
}

func (t *chanTransport) OpenStream() (unsafe.Pointer, error) {
	h := mintPipeHandle()
	t.mu.Lock()
	defer t.mu.Unlock()
	t.in[h] = &chanStream{holdFIN: t.holdFIN}
	t.peer.in[h] = &chanStream{holdFIN: t.peer.holdFIN}
	t.peer.accept = append(t.peer.accept, h)
	t.lastOpened = h
	t.cond.Broadcast()
	return h, nil
}

func (t *chanTransport) AcceptStream() (unsafe.Pointer, error) {
	t.mu.Lock()
	defer t.mu.Unlock()
	for len(t.accept) == 0 {
		t.cond.Wait()
	}
	h := t.accept[0]
	t.accept = t.accept[1:]
	return h, nil
}

func (t *chanTransport) SendOnStream(h unsafe.Pointer, msg []byte) error {
	t.mu.Lock()
	defer t.mu.Unlock()
	q := t.peer.in[h]
	if q == nil || q.stopped || q.reset {
		return errors.New("chan: the peer stopped reading")
	}
	q.frames = append(q.frames, append([]byte(nil), msg...))
	t.cond.Broadcast()
	return nil
}

func (t *chanTransport) RecvOnStream(h unsafe.Pointer) ([]byte, error) {
	t.mu.Lock()
	defer t.mu.Unlock()
	for {
		q := t.in[h]
		if q == nil {
			return nil, errors.New("chan: no such stream")
		}
		switch {
		case q.stopped:
			return nil, errors.New("chan: read stopped")
		case q.reset:
			return nil, errors.New("chan: reset")
		case len(q.frames) > 0:
			m := q.frames[0]
			q.frames = q.frames[1:]
			return m, nil
		case q.fin:
			return nil, io.EOF
		}
		t.cond.Wait()
	}
}

func (t *chanTransport) CloseStream(h unsafe.Pointer) error {
	t.mu.Lock()
	defer t.mu.Unlock()
	if q := t.peer.in[h]; q != nil {
		if q.holdFIN {
			q.pending = true
		} else {
			q.fin = true
		}
	}
	t.cond.Broadcast()
	return nil
}

func (t *chanTransport) ResetStream(h unsafe.Pointer) error {
	t.mu.Lock()
	defer t.mu.Unlock()
	if q := t.peer.in[h]; q != nil {
		q.reset = true
	}
	if q := t.in[h]; q != nil {
		q.reset = true
	}
	t.cond.Broadcast()
	return nil
}

func (t *chanTransport) SendDatagram([]byte) error { return nil }

func (t *chanTransport) RecvDatagram() ([]byte, error) {
	t.mu.Lock()
	defer t.mu.Unlock()
	for {
		t.cond.Wait()
	}
}

func (t *chanTransport) Abort(code uint64) {
	t.mu.Lock()
	t.aborted = append(t.aborted, code)
	t.mu.Unlock()
}

func (t *chanTransport) StopReading(h unsafe.Pointer) {
	t.mu.Lock()
	defer t.mu.Unlock()
	if q := t.in[h]; q != nil {
		q.stopped = true
		t.stops[h]++
	}
	t.cond.Broadcast()
}

func (t *chanTransport) ReleaseStream(h unsafe.Pointer) {
	t.mu.Lock()
	defer t.mu.Unlock()
	t.released[h]++
	if q := t.in[h]; q != nil {
		q.stopped = true // as the QUIC transport's release does
	}
	t.cond.Broadcast()
}

// inject puts a raw frame in the receiver's inbox of stream h, as a
// relay appending bytes would.
func (t *chanTransport) inject(h unsafe.Pointer, frame []byte) {
	t.mu.Lock()
	defer t.mu.Unlock()
	q := t.in[h]
	q.frames = append(q.frames, frame)
	t.cond.Broadcast()
}

// releaseFINs delivers every held FIN.
func (t *chanTransport) releaseFINs() {
	t.mu.Lock()
	defer t.mu.Unlock()
	for _, q := range t.in {
		q.holdFIN = false
		if q.pending {
			q.fin = true
		}
	}
	t.cond.Broadcast()
}

func (t *chanTransport) releasedCount() int {
	t.mu.Lock()
	defer t.mu.Unlock()
	return len(t.released)
}

func (t *chanTransport) stopCount(h unsafe.Pointer) int {
	t.mu.Lock()
	defer t.mu.Unlock()
	return t.stops[h]
}

func chanSessions(t *testing.T) (sa, sb *cwire.Session, ta, tb *chanTransport) {
	t.Helper()
	ta, tb = newChanTransports()
	refA := cwire.NewGoTransportRef(ta)
	t.Cleanup(refA.Close)
	refB := cwire.NewGoTransportRef(tb)
	t.Cleanup(refB.Close)
	var err error
	sa, sb, err = cwire.NewGoSessionPair(refA, refB, nil)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(sa.Close)
	t.Cleanup(sb.Close)
	return sa, sb, ta, tb
}

// TestStreamCloseReleasesBothDirections: Close finishes a stream the
// peer's direction of which was never read: the peer sees the close
// record, the stream stops being read (so a QUIC slot would return),
// the stream's handle is released and the session no longer holds it.
func TestStreamCloseReleasesBothDirections(t *testing.T) {
	sa, sb, _, tb := chanSessions(t)

	a, err := sa.OpenStream("rpc")
	if err != nil {
		t.Fatal(err)
	}
	b, err := sb.AcceptIncomingStream("rpc")
	if err != nil {
		t.Fatal(err)
	}
	if err := a.Send([]byte("req")); err != nil {
		t.Fatal(err)
	}
	if got, err := b.Recv(); err != nil || string(got) != "req" {
		t.Fatalf("recv: %q, %v", got, err)
	}
	if err := b.Send([]byte("resp")); err != nil {
		t.Fatal(err)
	}
	// The responder is done with the stream and never reads a's end.
	if err := b.Close(); err != nil {
		t.Fatal(err)
	}
	if n := sb.StreamCount(); n != 0 {
		t.Fatalf("responder holds %d streams after Close", n)
	}
	// The accepted stream's handle only: the primary stream is released
	// when the session closes.
	if n := tb.releasedCount(); n != 1 {
		t.Fatalf("responder released %d handles, want 1", n)
	}
	// The requester reads the reply, then the responder's close record.
	if got, err := a.Recv(); err != nil || string(got) != "resp" {
		t.Fatalf("recv reply: %q, %v", got, err)
	}
	if _, err := a.Recv(); !errors.Is(err, io.EOF) {
		t.Fatalf("recv after the peer's Close: %v, want io.EOF", err)
	}
	// The peer stopped reading: a send now fails instead of hanging.
	if err := a.Send([]byte("late")); err == nil {
		t.Fatal("send to a closed stream succeeded")
	}
	// Closing is idempotent, and a closed stream answers ErrClosed.
	if err := b.Close(); err != nil {
		t.Fatal(err)
	}
	if _, err := b.Recv(); !errors.Is(err, cwire.ErrClosed) {
		t.Fatalf("recv on a closed stream: %v, want ErrClosed", err)
	}
	if err := a.Close(); err != nil {
		t.Fatal(err)
	}
	if n := sa.StreamCount(); n != 0 {
		t.Fatalf("requester holds %d streams", n)
	}
}

// TestStreamCloseEndsBlockedRecv: Close does not wait for a receive in
// progress: it stops the read, the receive returns ErrClosed, and the
// stream is freed.
func TestStreamCloseEndsBlockedRecv(t *testing.T) {
	sa, sb, ta, tb := chanSessions(t)
	a, err := sa.OpenStream("idle")
	if err != nil {
		t.Fatal(err)
	}
	defer a.Close()
	b, err := sb.AcceptIncomingStream("idle")
	if err != nil {
		t.Fatal(err)
	}
	got := make(chan error, 1)
	go func() {
		_, err := b.Recv()
		got <- err
	}()
	time.Sleep(50 * time.Millisecond) // let the receive block
	closed := make(chan error, 1)
	go func() { closed <- b.Close() }()
	select {
	case err := <-closed:
		if err != nil {
			t.Fatal(err)
		}
	case <-time.After(5 * time.Second):
		t.Fatal("Close waited for the blocked receive")
	}
	select {
	case err := <-got:
		if !errors.Is(err, cwire.ErrClosed) {
			t.Fatalf("blocked recv: %v, want ErrClosed", err)
		}
	case <-time.After(5 * time.Second):
		t.Fatal("the blocked receive never returned")
	}
	if tb.stopCount(ta.lastOpened) != 1 {
		t.Fatalf("the read of the closed stream was stopped %d times, want 1", tb.stopCount(ta.lastOpened))
	}
	if n := sb.StreamCount(); n != 0 {
		t.Fatalf("responder holds %d streams", n)
	}
}

// TestStreamsFinishedWithCloseAreAllReleased runs far more streams than a
// QUIC peer allows at once (100) with a responder that replies, closes and
// never reads the requester's end, and checks that nothing accumulates.
func TestStreamsFinishedWithCloseAreAllReleased(t *testing.T) {
	sa, sb, ta, tb := chanSessions(t)
	const rounds = 1000
	for i := 0; i < rounds; i++ {
		a, err := sa.OpenStream("rpc")
		if err != nil {
			t.Fatalf("open %d: %v", i, err)
		}
		b, err := sb.AcceptIncomingStream("rpc")
		if err != nil {
			t.Fatalf("accept %d: %v", i, err)
		}
		if err := a.Send([]byte("req")); err != nil {
			t.Fatal(err)
		}
		if err := a.CloseWrite(); err != nil {
			t.Fatal(err)
		}
		if _, err := b.Recv(); err != nil {
			t.Fatalf("recv %d: %v", i, err)
		}
		if err := b.Send([]byte("resp")); err != nil {
			t.Fatal(err)
		}
		if err := b.Close(); err != nil { // never reads a's close record
			t.Fatal(err)
		}
		if _, err := a.Recv(); err != nil {
			t.Fatalf("reply %d: %v", i, err)
		}
		if _, err := a.Recv(); !errors.Is(err, io.EOF) {
			t.Fatalf("end %d: %v", i, err)
		}
		if err := a.Close(); err != nil {
			t.Fatal(err)
		}
		if i == 9 {
			if sa.StreamCount() != 0 || sb.StreamCount() != 0 {
				t.Fatal("streams held after ten")
			}
		}
	}
	if sa.StreamCount() != 0 || sb.StreamCount() != 0 {
		t.Fatalf("streams held after %d rounds: %d and %d", rounds, sa.StreamCount(), sb.StreamCount())
	}
	if ta.releasedCount() != rounds || tb.releasedCount() != rounds {
		t.Fatalf("released handles: %d and %d, want %d each", ta.releasedCount(), tb.releasedCount(), rounds)
	}
}

// frameAfterClose is bytes that cannot be a record, as a relay would
// append after a close record.
var frameAfterClose = []byte("0123456789abcdef0123456789abcdef")

// TestBytesAfterCloseRecordAbortTheSession (docs/protocol-v2.md section
// 11.7, 🎯T97.14 D2): the receive that reads the close record goes on to
// the end of the stream, and bytes there abort the session instead of
// being left unread.
func TestBytesAfterCloseRecordAbortTheSession(t *testing.T) {
	for _, tc := range []struct {
		name    string
		extra   bool
		wantEOF bool
	}{{"clean end", false, true}, {"bytes after the close record", true, false}} {
		t.Run(tc.name, func(t *testing.T) {
			sa, sb, ta, tb := chanSessions(t)
			a, err := sa.OpenStream("x")
			if err != nil {
				t.Fatal(err)
			}
			b, err := sb.AcceptIncomingStream("x")
			if err != nil {
				t.Fatal(err)
			}
			// Hold a's FIN so bytes can be put between the close record and it.
			h := ta.lastOpened
			tb.mu.Lock()
			tb.in[h].holdFIN = true
			tb.mu.Unlock()
			if err := a.Send([]byte("m")); err != nil {
				t.Fatal(err)
			}
			if err := a.CloseWrite(); err != nil {
				t.Fatal(err)
			}
			if tc.extra {
				tb.inject(h, frameAfterClose)
			}
			tb.releaseFINs()
			if got, err := b.Recv(); err != nil || string(got) != "m" {
				t.Fatalf("recv: %q, %v", got, err)
			}
			_, err = b.Recv()
			if tc.wantEOF {
				if !errors.Is(err, io.EOF) || sb.Aborted() {
					t.Fatalf("clean end: %v, aborted %v", err, sb.Aborted())
				}
				return
			}
			if err == nil || errors.Is(err, io.EOF) {
				t.Fatalf("bytes after the close record: got %v, want an abort", err)
			}
			if !errors.Is(err, cwire.ErrProtocol) {
				t.Fatalf("bytes after the close record: %v, want a protocol error", err)
			}
			if !sb.Aborted() {
				t.Fatal("the session did not abort")
			}
			tb.mu.Lock()
			n := len(tb.aborted)
			tb.mu.Unlock()
			if n == 0 {
				t.Fatal("the transport was not told to abort the connection")
			}
		})
	}
}
