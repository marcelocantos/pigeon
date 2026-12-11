// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build csdke2e && pigeon_tamper

package csdke2e

// 🎯T99: what the C peer's accept says when the connection ends while it
// waits. A C session reads its primary stream only when asked, so an accept
// that returns because the relay closed the connection (the peer had closed
// the session first, and the relay closes the other end after its drain
// window) cannot tell that clean end from a lost connection by itself. The
// peer asks, as the session's own end would, and names the end it finds.
// Before, such an accept said "lost": reset-stream/c2b for the TypeScript
// client failed on it whenever the stream never arrived and the relay closed
// the connection a moment before the accept's own deadline.

import (
	"testing"
	"time"

	"github.com/marcelocantos/pigeon"
)

func TestCPeerNamesACleanEndOfAnAccept(t *testing.T) {
	relay := startTamperRelay(t)
	bond := mintInteropBond(t, t.TempDir(), relay.url, "cend")

	resolver := func(id string) (*PairingRecord, bool) {
		if id != bond.clientID.InstanceID() {
			return nil, false
		}
		return bond.backendCView, true
	}
	l, err := registerBackend(relay.host, relay.port, bond.backendID.InstanceID(), wlDgIDs, resolver)
	if err != nil {
		t.Fatal(err)
	}
	type result struct {
		accept, session string
		took            time.Duration
	}
	done := make(chan result, 1)
	go func() {
		sess, rc := l.AcceptRC()
		if rc != 0 {
			done <- result{accept: "connect rc " + rcConnectKind(rc)}
			l.Close()
			return
		}
		p, err := newCPeer(sess, nil, l)
		if err != nil {
			done <- result{accept: "newCPeer: " + err.Error()}
			return
		}
		start := time.Now()
		// A stream that never arrives: the client opens none.
		_, kind := p.accept("s1", 20*time.Second)
		took := time.Since(start)
		done <- result{accept: kind, session: p.finish(false, 10*time.Second), took: took}
		p.free()
	}()

	// The client connects and closes the session at once, with a close record.
	sess, err := pigeon.Connect(t.Context(), &pigeon.ConnectArgs{
		Record: bond.clientGo, Identity: bond.clientID, TLS: clientTLS(t), Datagrams: wlDgIDs})
	if err != nil {
		t.Fatal(err)
	}
	_ = sess.Close()

	select {
	case r := <-done:
		if r.accept != kPeerClosed {
			t.Errorf("an accept that the connection's end interrupted said %q after %v, want %q: the peer closed the session cleanly", r.accept, r.took, kPeerClosed)
		}
		if r.session != kPeerClosed {
			t.Errorf("the session ended %q, want %q", r.session, kPeerClosed)
		}
		if r.took > 15*time.Second {
			t.Errorf("the accept ran %v: it waited out its deadline, so the connection's end was not what returned it", r.took)
		}
	case <-time.After(60 * time.Second):
		t.Fatal("the C responder never finished")
	}
}
