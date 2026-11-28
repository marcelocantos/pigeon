// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build csdke2e

package csdke2e

import (
	"fmt"
	"testing"
	"time"
)

// 🎯T73.10: the C SDK answers the relay's ownership challenge.

// TestCSDKRegisterRefusesWrongKey: pigeon_register on another backend's
// ID with the caller's own keypair is refused by the relay, and the
// owner registers afterwards.
func TestCSDKRegisterRefusesWrongKey(t *testing.T) {
	relay := startRelay(t)
	defer relay.stop()

	tmp := t.TempDir()
	victim, err := newBackendIdentity(tmp + "/victim.json")
	if err != nil {
		t.Fatalf("victim identity: %v", err)
	}
	squatter, err := newBackendIdentity(tmp + "/squatter.json")
	if err != nil {
		t.Fatalf("squatter identity: %v", err)
	}
	refuse := func(string) (*PairingRecord, bool) { return nil, false }

	if l, err := registerBackendAs(relay.host, relay.port, victim.InstanceID(), squatter.InstanceID(), nil, refuse); err == nil {
		l.Close()
		t.Fatal("relay accepted a register proven with the wrong key")
	}
	l, err := registerBackend(relay.host, relay.port, victim.InstanceID(), nil, refuse)
	if err != nil {
		t.Fatalf("owner register after squat attempt: %v", err)
	}
	if l.instanceID != victim.InstanceID() {
		t.Fatalf("assigned %q, want %q", l.instanceID, victim.InstanceID())
	}
	l.Close()
}

// TestCSDKAssignedIDListenCapability: a C backend registered with an
// empty ID gets a relay-assigned ID, and its listen dials (presenting
// the capability from the register ack) carry a client end to end.
func TestCSDKAssignedIDListenCapability(t *testing.T) {
	relay := startRelay(t)
	defer relay.stop()

	p := mintBond(t, t.TempDir(), relay.url, "assigned")
	resolver := func(deviceID string) (*PairingRecord, bool) {
		return p.backendView, deviceID == p.clientID.InstanceID()
	}
	l, err := registerBackend(relay.host, relay.port, "", nil, resolver)
	if err != nil {
		t.Fatalf("empty-ID register: %v", err)
	}
	defer l.Close()
	if l.instanceID == "" || l.instanceID == p.backendID.InstanceID() {
		t.Fatalf("relay-assigned ID = %q", l.instanceID)
	}

	done := make(chan error, 1)
	go func() {
		sess, err := l.Accept()
		if err != nil {
			done <- fmt.Errorf("Accept: %w", err)
			return
		}
		st, err := sess.acceptStream("chat")
		if err != nil {
			done <- fmt.Errorf("acceptStream: %w", err)
			return
		}
		got, err := st.Recv()
		if err != nil {
			done <- fmt.Errorf("backend Recv: %w", err)
			return
		}
		if err := st.Send(append([]byte("echo:"), got...)); err != nil {
			done <- fmt.Errorf("backend Send: %w", err)
			return
		}
		done <- nil
	}()

	conn, err := connectClient(relay.host, relay.port, l.instanceID,
		p.clientID.InstanceID(), p.clientView, nil)
	if err != nil {
		t.Fatalf("connectClient: %v", err)
	}
	defer conn.Close()
	st, err := conn.Session().openStream("chat")
	if err != nil {
		t.Fatalf("openStream: %v", err)
	}
	if err := st.Send([]byte("hi")); err != nil {
		t.Fatalf("client Send: %v", err)
	}
	got, err := st.Recv()
	if err != nil {
		t.Fatalf("client Recv: %v", err)
	}
	if string(got) != "echo:hi" {
		t.Fatalf("client got %q", got)
	}
	select {
	case err := <-done:
		if err != nil {
			t.Fatal(err)
		}
	case <-time.After(15 * time.Second):
		t.Fatal("backend did not finish")
	}
}
