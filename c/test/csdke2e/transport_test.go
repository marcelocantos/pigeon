// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build csdke2e

package csdke2e

import (
	"bytes"
	"fmt"
	"testing"
	"time"
)

// 🎯T73.12: the ngtcp2 transport under load, live through the
// in-process relay — flow control with 1 MiB frames and a backlog, more
// streams over one connection than it has slots, and the handshake
// deadline against a client that goes silent after message 1.

// largeMessage is message i of the bulk test: maxRecordPlaintext bytes
// (a full 1 MiB frame once sealed) in a pattern unique to i, so a lost,
// duplicated or reordered byte shows.
func largeMessage(i int) []byte {
	b := make([]byte, maxRecordPlaintext)
	for k := range b {
		b[k] = byte(k*31 + i*7 + k>>11)
	}
	return b
}

// backendOutcome names what the backend goroutine reported, if it has,
// so that a failure the client sees carries the backend's cause.
func backendOutcome(backendDone <-chan error) string {
	select {
	case err := <-backendDone:
		return fmt.Sprintf(" (backend: %v)", err)
	case <-time.After(time.Second):
		return " (backend still running)"
	}
}

// The client sends several full-size frames before the backend reads
// any: far more than the 256 KiB stream window, so the sender must wait
// for credit that the backend returns only as it reads. Every byte must
// arrive in order; the reply crosses the other way the same.
func TestCSDKLargeFramesBacklog(t *testing.T) {
	const messages = 4
	relay := startRelay(t)
	defer relay.stop()
	p := mintBond(t, t.TempDir(), relay.url, "bulk")

	backendDone := make(chan error, 1)
	backendReady := make(chan struct{}, 1)
	shutdown := make(chan struct{})
	go func() {
		resolver := func(id string) (*PairingRecord, bool) {
			return p.backendView, id == p.clientID.InstanceID()
		}
		l, err := registerBackend(relay.host, relay.port, p.backendID.InstanceID(), nil, resolver)
		backendReady <- struct{}{}
		if err != nil {
			backendDone <- err
			return
		}
		defer func() { <-shutdown; l.Close() }()
		sess, err := l.Accept()
		if err != nil {
			backendDone <- err
			return
		}
		st, err := sess.acceptStream("bulk")
		if err != nil {
			sess.Close()
			backendDone <- err
			return
		}
		// Keep the session (and its connection) up until the client has
		// read the reply: closing it would tear the bridge down. Drive it
		// meanwhile: Send returns once the reply is handed to QUIC, and a
		// packet of it lost on the way is resent only while some call is
		// inside the connection.
		defer func() { sess.driveUntil(shutdown); st.Free(); sess.Close() }()
		// Let the backlog build up against the window before reading.
		time.Sleep(500 * time.Millisecond)
		for i := 0; i < messages; i++ {
			got, rc := st.RecvRC()
			if rc < 0 {
				backendDone <- fmt.Errorf("backend recv %d: rc %d", i, rc)
				return
			}
			if !bytes.Equal(got, largeMessage(i)) {
				backendDone <- fmt.Errorf("backend message %d differs (%d bytes)", i, len(got))
				return
			}
		}
		if err := st.Send(largeMessage(messages)); err != nil {
			backendDone <- fmt.Errorf("backend reply: %w", err)
			return
		}
		backendDone <- nil
	}()
	<-backendReady

	conn, err := connectClient(relay.host, relay.port, p.backendID.InstanceID(),
		p.clientID.InstanceID(), p.clientView, nil)
	if err != nil {
		t.Fatalf("connectClient: %v", err)
	}
	defer conn.Close()
	st, err := conn.Session().openStream("bulk")
	if err != nil {
		t.Fatalf("openStream: %v", err)
	}
	defer st.Free()
	start := time.Now()
	for i := 0; i < messages; i++ {
		if err := st.Send(largeMessage(i)); err != nil {
			t.Fatalf("send %d: %v%s", i, err, backendOutcome(backendDone))
		}
	}
	got, rc := st.RecvRC()
	if rc < 0 || !bytes.Equal(got, largeMessage(messages)) {
		t.Fatalf("client reply: rc %d, %d bytes%s", rc, len(got), backendOutcome(backendDone))
	}
	t.Logf("%d x %d bytes and a reply in %v", messages, maxRecordPlaintext, time.Since(start))
	close(shutdown)
	select {
	case err := <-backendDone:
		if err != nil {
			t.Fatalf("backend: %v", err)
		}
	case <-time.After(60 * time.Second):
		t.Fatal("backend did not finish")
	}
}

// One connection carries many more streams over its life than the
// transport has slots (16 for the peer, 16 local) or than it ever
// advertised before (64): slots are released as streams finish and the
// peer's stream credit is topped up.
func TestCSDKManyStreamsOneConnection(t *testing.T) {
	const streams = 100
	relay := startRelay(t)
	defer relay.stop()
	p := mintBond(t, t.TempDir(), relay.url, "many")

	backendDone := make(chan error, 1)
	backendReady := make(chan struct{}, 1)
	shutdown := make(chan struct{})
	go func() {
		resolver := func(id string) (*PairingRecord, bool) {
			return p.backendView, id == p.clientID.InstanceID()
		}
		l, err := registerBackend(relay.host, relay.port, p.backendID.InstanceID(), nil, resolver)
		backendReady <- struct{}{}
		if err != nil {
			backendDone <- err
			return
		}
		defer func() { <-shutdown; l.Close() }()
		sess, err := l.Accept()
		if err != nil {
			backendDone <- err
			return
		}
		// Keep the session up, and driven, until the client has read the
		// last close record: closing it tears the bridge down, and a lost
		// packet of that record is resent only while some call is inside
		// the connection. (Deferred after the listener's close, so it runs
		// first.)
		defer func() { sess.driveUntil(shutdown); sess.Close() }()
		for i := 0; i < streams; i++ {
			st, err := sess.acceptStream("s")
			if err != nil {
				backendDone <- fmt.Errorf("accept %d: %w", i, err)
				return
			}
			got, rc := st.RecvRC()
			want := fmt.Sprintf("stream %d", i)
			if rc < 0 || string(got) != want {
				backendDone <- fmt.Errorf("stream %d: rc %d, %q", i, rc, got)
				return
			}
			if err := st.Send([]byte("ack " + want)); err != nil {
				backendDone <- fmt.Errorf("reply %d: %w", i, err)
				return
			}
			if _, rc := st.RecvRC(); rc != errEOF {
				backendDone <- fmt.Errorf("stream %d: want a verified close, rc %d", i, rc)
				return
			}
			if err := st.CloseWrite(); err != nil {
				backendDone <- fmt.Errorf("close %d: %w", i, err)
				return
			}
			st.Free()
		}
		backendDone <- nil
	}()
	<-backendReady

	conn, err := connectClient(relay.host, relay.port, p.backendID.InstanceID(),
		p.clientID.InstanceID(), p.clientView, nil)
	if err != nil {
		t.Fatalf("connectClient: %v", err)
	}
	defer conn.Close()
	for i := 0; i < streams; i++ {
		st, err := conn.Session().openStream("s")
		if err != nil {
			t.Fatalf("open %d: %v", i, err)
		}
		msg := fmt.Sprintf("stream %d", i)
		if err := st.Send([]byte(msg)); err != nil {
			t.Fatalf("send %d: %v", i, err)
		}
		got, rc := st.RecvRC()
		if rc < 0 || string(got) != "ack "+msg {
			t.Fatalf("stream %d reply: rc %d, %q", i, rc, got)
		}
		if err := st.CloseWrite(); err != nil {
			t.Fatalf("close %d: %v", i, err)
		}
		if _, rc := st.RecvRC(); rc != errEOF {
			t.Fatalf("stream %d: want the backend's close, rc %d", i, rc)
		}
		st.Free()
	}
	select {
	case err := <-backendDone:
		if err != nil {
			t.Fatalf("backend: %v", err)
		}
	case <-time.After(60 * time.Second):
		t.Fatal("backend did not finish")
	}
	close(shutdown)
}

// A client that sends message 1 and then nothing cannot stall the C
// listener: the 10 s handshake deadline (docs/protocol-v2.md section 14),
// armed from the first byte, ends the accept with PIGEON_ERR_TIMEOUT.
func TestCSDKListenerHandshakeDeadline(t *testing.T) {
	relay := startRelay(t)
	defer relay.stop()
	p := mintBond(t, t.TempDir(), relay.url, "silent")
	resolver := func(id string) (*PairingRecord, bool) {
		return p.backendView, id == p.clientID.InstanceID()
	}
	l, err := registerBackend(relay.host, relay.port, p.backendID.InstanceID(), nil, resolver)
	if err != nil {
		t.Fatalf("registerBackend: %v", err)
	}
	defer l.Close()

	type result struct {
		rc   int
		took time.Duration
	}
	accepted := make(chan result, 1)
	go func() {
		start := time.Now()
		s, rc := l.AcceptRC()
		if s != nil {
			s.Close()
		}
		accepted <- result{rc, time.Since(start)}
	}()
	// Let the listen park before the client dials.
	time.Sleep(300 * time.Millisecond)
	c, err := connectSilent(relay.host, relay.port, p.clientID.InstanceID(), p.clientView)
	if err != nil {
		t.Fatalf("connectSilent: %v", err)
	}
	defer c.Close()

	select {
	case r := <-accepted:
		if r.rc != errTimeout {
			t.Fatalf("accept: rc %d, want PIGEON_ERR_TIMEOUT (%d)", r.rc, errTimeout)
		}
		if r.took < 9*time.Second {
			t.Fatalf("accept gave up after %v, before the 10 s deadline", r.took)
		}
		t.Logf("silent client: accept timed out after %v", r.took)
	case <-time.After(30 * time.Second):
		t.Fatal("the listener is still stalled after 30 s")
	}
}

// A sender blocked on flow-control credit (the backend never reads) is
// interrupted by a reset of its stream from another goroutine: the reset
// does not wait for the send, and the send fails promptly.
func TestCSDKResetInterruptsBlockedSend(t *testing.T) {
	relay := startRelay(t)
	defer relay.stop()
	p := mintBond(t, t.TempDir(), relay.url, "stuck")

	backendReady := make(chan struct{}, 1)
	accepted := make(chan struct{}, 1)
	shutdown := make(chan struct{})
	backendDone := make(chan error, 1)
	go func() {
		resolver := func(id string) (*PairingRecord, bool) {
			return p.backendView, id == p.clientID.InstanceID()
		}
		l, err := registerBackend(relay.host, relay.port, p.backendID.InstanceID(), nil, resolver)
		backendReady <- struct{}{}
		if err != nil {
			backendDone <- err
			return
		}
		defer l.Close()
		sess, err := l.Accept()
		if err != nil {
			backendDone <- err
			return
		}
		defer sess.Close()
		st, err := sess.acceptStream("stuck")
		if err != nil {
			backendDone <- err
			return
		}
		accepted <- struct{}{}
		<-shutdown // never reads: the client's sends run out of credit
		st.Free()
		backendDone <- nil
	}()
	<-backendReady

	conn, err := connectClient(relay.host, relay.port, p.backendID.InstanceID(),
		p.clientID.InstanceID(), p.clientView, nil)
	if err != nil {
		t.Fatalf("connectClient: %v", err)
	}
	defer conn.Close()
	st, err := conn.Session().openStream("stuck")
	if err != nil {
		t.Fatalf("openStream: %v", err)
	}
	if err := st.Send([]byte("hello")); err != nil {
		t.Fatalf("first send: %v", err)
	}
	<-accepted

	sendErr := make(chan error, 1)
	go func() {
		// Far more than every window on the path: this blocks.
		for i := 0; i < 64; i++ {
			if err := st.Send(largeMessage(i)); err != nil {
				sendErr <- err
				return
			}
		}
		sendErr <- nil
	}()
	select {
	case err := <-sendErr:
		t.Fatalf("sends finished without the backend reading (err %v): nothing blocked", err)
	case <-time.After(1 * time.Second):
	}

	resetDone := make(chan error, 1)
	start := time.Now()
	go func() { resetDone <- st.Reset() }()
	select {
	case err := <-resetDone:
		if err != nil {
			t.Fatalf("reset: %v", err)
		}
	case <-time.After(3 * time.Second):
		t.Fatal("reset waited for the blocked sender")
	}
	select {
	case err := <-sendErr:
		if err == nil {
			t.Fatal("the blocked send succeeded after the reset")
		}
	case <-time.After(3 * time.Second):
		t.Fatal("the blocked send did not return after the reset")
	}
	t.Logf("reset and the interrupted send returned in %v", time.Since(start))
	st.Free()
	close(shutdown)
	if err := <-backendDone; err != nil {
		t.Fatalf("backend: %v", err)
	}
}
