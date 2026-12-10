// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package cwire_test

import (
	"bytes"
	"errors"
	"io"
	"testing"

	"github.com/marcelocantos/pigeon/cwire"
)

// newLoopbackPair builds two v2 sessions over the C loopback by running
// a real in-memory Noise handshake: no test supplies key material.
func newLoopbackPair(t *testing.T, dgs []cwire.DatagramChannel) (*cwire.Session, *cwire.Session) {
	t.Helper()
	sA, sB, err := cwire.NewLoopbackSessionPair(dgs)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() {
		sA.Close()
		sB.Close()
	})
	return sA, sB
}

// TestSessionStreamRoundTripViaCgo drives pigeon_session_open_stream +
// pigeon_stream_send + pigeon_stream_recv from Go via cgo. Two
// loopback endpoints route the messages in-process.
func TestSessionStreamRoundTripViaCgo(t *testing.T) {
	sA, sB := newLoopbackPair(t, nil)

	chat, err := sA.OpenStream("chat")
	if err != nil {
		t.Fatal(err)
	}
	defer chat.Free()

	st, err := sB.AcceptIncomingStream("chat")
	if err != nil {
		t.Fatal(err)
	}
	defer st.Free()
	if st.Name() != "chat" {
		t.Fatalf("name: got %q want %q", st.Name(), "chat")
	}

	if err := chat.Send([]byte("hello")); err != nil {
		t.Fatal(err)
	}
	got, err := st.Recv()
	if err != nil {
		t.Fatal(err)
	}
	if !bytes.Equal(got, []byte("hello")) {
		t.Fatalf("recv on B: got %q", got)
	}

	if err := st.Send([]byte("world")); err != nil {
		t.Fatal(err)
	}
	got, err = chat.Recv()
	if err != nil {
		t.Fatal(err)
	}
	if !bytes.Equal(got, []byte("world")) {
		t.Fatalf("recv on A: got %q", got)
	}
}

// TestStreamCloseIsEOFResetIsNot pins the Go mapping of the record
// layer's end-of-stream outcomes: only a verified close record is
// io.EOF.
func TestStreamCloseIsEOFResetIsNot(t *testing.T) {
	sA, sB := newLoopbackPair(t, nil)

	clean, err := sA.OpenStream("clean")
	if err != nil {
		t.Fatal(err)
	}
	defer clean.Free()
	cleanB, err := sB.AcceptIncomingStream("clean")
	if err != nil {
		t.Fatal(err)
	}
	defer cleanB.Free()
	if err := clean.Close(); err != nil {
		t.Fatal(err)
	}
	if _, err := cleanB.Recv(); !errors.Is(err, io.EOF) {
		t.Fatalf("close record: got %v, want io.EOF", err)
	}

	reset, err := sA.OpenStream("reset")
	if err != nil {
		t.Fatal(err)
	}
	defer reset.Free()
	resetB, err := sB.AcceptIncomingStream("reset")
	if err != nil {
		t.Fatal(err)
	}
	defer resetB.Free()
	if err := reset.Reset(); err != nil {
		t.Fatal(err)
	}
	if _, err := resetB.Recv(); err == nil || errors.Is(err, io.EOF) {
		t.Fatalf("reset: got %v, want a non-EOF error", err)
	}
	if sB.Aborted() {
		t.Fatal("a reset must not abort the session")
	}
}

// TestSessionDatagramRoundTripViaCgo drives pigeon_datagram_send /
// pigeon_datagram_recv through the cgo bridge.
func TestSessionDatagramRoundTripViaCgo(t *testing.T) {
	dgs := []cwire.DatagramChannel{
		{Name: "ping", ID: 1},
		{Name: "metric", ID: 2},
	}
	sA, sB := newLoopbackPair(t, dgs)

	pingA, err := sA.Datagram("ping")
	if err != nil {
		t.Fatal(err)
	}
	pingB, err := sB.Datagram("ping")
	if err != nil {
		t.Fatal(err)
	}
	metricB, err := sB.Datagram("metric")
	if err != nil {
		t.Fatal(err)
	}

	if err := pingA.Send([]byte("p1")); err != nil {
		t.Fatal(err)
	}
	got, err := pingB.Recv()
	if err != nil {
		t.Fatal(err)
	}
	if !bytes.Equal(got, []byte("p1")) {
		t.Fatalf("ping recv: got %q", got)
	}

	if err := pingB.Send([]byte("p2")); err != nil {
		t.Fatal(err)
	}
	got, err = pingA.Recv()
	if err != nil {
		t.Fatal(err)
	}
	if !bytes.Equal(got, []byte("p2")) {
		t.Fatalf("ping recv: got %q", got)
	}

	// The channel ID travels inside the ciphertext; the receiver sorts. A
	// receive on another channel does not consume the datagram (🎯T97.14):
	// it finds nothing of its own and leaves the ping datagram for ping.
	if err := pingA.Send([]byte("p3")); err != nil {
		t.Fatal(err)
	}
	if _, err := metricB.Recv(); err == nil || errors.Is(err, cwire.ErrWrongChannel) {
		t.Fatalf("metric recv with only a ping datagram pending: got %v, want a plain no-datagram error", err)
	}
	got, err = pingB.Recv()
	if err != nil {
		t.Fatalf("ping recv after a metric recv drew its datagram: %v", err)
	}
	if !bytes.Equal(got, []byte("p3")) {
		t.Fatalf("ping recv: got %q, want p3", got)
	}
}
