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
