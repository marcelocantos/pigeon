// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build csdke2e

package csdke2e

import (
	"testing"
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
