// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"bytes"
	"context"
	"errors"
	"io"
	"testing"
	"time"

	"github.com/marcelocantos/pigeon/cwire"
)

// TestAcceptStreamReturnsWhenSessionAborts (🎯T97.14, D1): a session that
// aborts on a forged stream-open frame ends every AcceptStream that is
// waiting for a stream, with the abort as the error, and fails every later
// AcceptStream at once, however long the caller's context allows it to
// wait. Before, a waiting AcceptStream returned only when its own context
// ended or the session was closed locally.
func TestAcceptStreamReturnsWhenSessionAborts(t *testing.T) {
	client, backend, cc, _ := testSessionPair(t, nil)
	client.start()
	backend.start()

	const waiters = 3
	errs := make(chan error, waiters)
	for i := 0; i < waiters; i++ {
		go func() {
			// No deadline: only the session's end can return this.
			_, err := backend.AcceptStream(context.Background(), "never")
			errs <- err
		}()
	}
	time.Sleep(100 * time.Millisecond) // let them park

	// A relay-forged open frame: a stream number and a record whose tag
	// cannot verify.
	raw, err := cc.OpenStream()
	if err != nil {
		t.Fatal(err)
	}
	if err := writeMessage(raw, bytes.Repeat([]byte{0x42}, 40)); err != nil {
		t.Fatal(err)
	}

	for i := 0; i < waiters; i++ {
		select {
		case err := <-errs:
			if !errors.Is(err, ErrSessionAborted) {
				t.Fatalf("AcceptStream after the abort: %v, want the session's abort", err)
			}
			if !errors.Is(err, io.ErrClosedPipe) {
				t.Fatalf("AcceptStream after the abort: %v, want io.ErrClosedPipe too", err)
			}
		case <-time.After(10 * time.Second):
			t.Fatal("AcceptStream did not return after the session aborted")
		}
	}
	select {
	case <-backend.Done():
	case <-time.After(5 * time.Second):
		t.Fatal("the session never reported its end")
	}
	if err := backend.Err(); !errors.Is(err, ErrSessionAborted) {
		t.Fatalf("session end: %v, want an abort", err)
	}

	// A later accept fails at once.
	done := make(chan error, 1)
	go func() {
		_, err := backend.AcceptStream(context.Background(), "later")
		done <- err
	}()
	select {
	case err := <-done:
		if !errors.Is(err, ErrSessionAborted) {
			t.Fatalf("AcceptStream on an aborted session: %v", err)
		}
	case <-time.After(5 * time.Second):
		t.Fatal("AcceptStream on an aborted session blocked")
	}
}

// TestAcceptStreamNeverDeliversAfterTheSessionEnded (🎯T97.14): a stream
// that arrives as the session ends is not handed to AcceptStream. With the
// stream in the waiter's channel and the session's end both ready when
// AcceptStream reaches its select, it used to pick between them by chance
// and could return the stream of a session that had ended (a harness saw
// "a second stream was delivered" after an abort). The test makes both
// ready before the select runs, sixty times.
func TestAcceptStreamNeverDeliversAfterTheSessionEnded(t *testing.T) {
	for i := 0; i < 60; i++ {
		client, backend, _, _ := testSessionPair(t, nil)
		client.start()
		backend.start()

		// A real incoming stream, from a pair of loopback sessions.
		a, b, err := cwire.NewLoopbackSessionPair(nil)
		if err != nil {
			t.Fatal(err)
		}
		if _, err := a.OpenStream("x"); err != nil {
			t.Fatal(err)
		}
		core, err := b.AcceptIncomingStream("x")
		if err != nil {
			t.Fatal(err)
		}

		backend.afterWaiter = func() {
			backend.afterWaiter = nil
			backend.deliverIncomingStream("x", core) // into the waiter's channel
			backend.end(ErrSessionLost)               // and the session is over
		}
		ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
		st, err := backend.AcceptStream(ctx, "x")
		cancel()
		if err == nil {
			_ = st.Close()
			t.Fatalf("round %d: AcceptStream handed out a stream after the session ended", i)
		}
		if !errors.Is(err, ErrSessionLost) {
			t.Fatalf("round %d: AcceptStream: %v, want the session's end", i, err)
		}
		// And later calls hand out nothing either.
		if _, err := backend.AcceptStream(context.Background(), "x"); err == nil {
			t.Fatalf("round %d: a later AcceptStream returned a stream", i)
		}
		a.Close()
		b.Close()
	}
}

// TestDatagramRecvReturnsWhenSessionAborts (🎯T97.14): a datagram receive
// that is waiting returns when the session aborts, with the abort as its
// error, as AcceptStream does; before, it returned only when this side
// closed the session (or its own context ended).
func TestDatagramRecvReturnsWhenSessionAborts(t *testing.T) {
	client, backend, cc, _ := testSessionPair(t, &testPairArgs{datagrams: map[string]uint64{"dg": 1}})
	client.start()
	backend.start()

	got := make(chan error, 1)
	go func() {
		_, err := backend.Datagram("dg").Recv(context.Background()) // no deadline
		got <- err
	}()
	time.Sleep(100 * time.Millisecond)

	raw, err := cc.OpenStream()
	if err != nil {
		t.Fatal(err)
	}
	if err := writeMessage(raw, bytes.Repeat([]byte{0x42}, 40)); err != nil {
		t.Fatal(err)
	}
	select {
	case err := <-got:
		if !errors.Is(err, ErrSessionAborted) {
			t.Fatalf("Datagram.Recv after the abort: %v, want the session's abort", err)
		}
	case <-time.After(10 * time.Second):
		t.Fatal("Datagram.Recv did not return after the session aborted")
	}
	if _, err := backend.Datagram("dg").Recv(context.Background()); !errors.Is(err, ErrSessionAborted) {
		t.Fatalf("a later Datagram.Recv: %v", err)
	}
}
