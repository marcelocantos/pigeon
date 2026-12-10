//go:build ignore

// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Dead-instance replacement drops the old instance's pointer without
// dropping the listens parked on it, so those gauge slots never return.
//
// This file is package pigeon (it calls unexported hub methods) and is
// not part of the default suite. From the module root:
//
//	sed '/^\/\/go:build ignore$/d' docs/audit/regression-2026-12/listen_slot_leak_test.go > listen_slot_leak_audit_test.go
//	GOWORK=off go test -count=1 -run TestDeadInstanceReplacementLeaksListenSlot -timeout 30s .
//	rm -f listen_slot_leak_audit_test.go
package pigeon

import (
	"context"
	"testing"
)

// TestDeadInstanceReplacementLeaksListenSlot is the order
// TestHubUnregisterOwnershipNoCrossCancel already performs (a dead slot
// is taken over, then the old owner's unregister must not cancel the new
// instance), plus a listen that was parked while the old instance was
// still live. The new owner must be able to park again. Today the old
// listen stays queued and its gauge slot is never released.
func TestDeadInstanceReplacementLeaksListenSlot(t *testing.T) {
	h := newHub()
	h.setLimits(RelayLimits{MaxListens: 1, MaxListensPerInstance: 1})

	ctrlA := newFakeRelaySession()
	a := newInstance("backend", ctrlA)
	if err := h.register(a); err != nil {
		t.Fatalf("register(a): %v", err)
	}
	parked := newFakeRelaySession()
	if err := h.parkListen(context.Background(), a, parked); err != nil {
		t.Fatalf("parkListen(a): %v", err)
	}
	if got := h.listens.n.Load(); got != 1 {
		t.Fatalf("listen gauge after park = %d, want 1", got)
	}

	// The control connection is gone. Its handler has not reached
	// unregister yet. A reconnect takes the dead slot.
	ctrlA.cancel()
	ctrlB := newFakeRelaySession()
	b := newInstance("backend", ctrlB)
	if err := h.register(b); err != nil {
		t.Fatalf("register(b) on a dead slot: %v", err)
	}
	h.unregister(a)

	if got := h.get("backend"); got != b {
		t.Fatalf("takeover disturbed: get = %p, want b %p", got, b)
	}
	if b.ctx.Err() != nil {
		t.Fatal("stale unregister cancelled the new instance")
	}
	// The parked connection dying does not return the slot either.
	_ = parked.Close()

	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	err := h.parkListen(ctx, b, newFakeRelaySession())
	if err != nil {
		t.Fatalf("new owner could not park a listen: %v (listen gauge %d, still queued on the replaced instance: %d)", err, h.listens.n.Load(), len(a.listens))
	}
	if got := h.listens.n.Load(); got != 1 {
		t.Fatalf("listen gauge = %d, want 1 (only the new owner's listen)", got)
	}
	if queued := len(a.listens); queued != 0 {
		t.Fatalf("replaced instance still queues %d listens", queued)
	}
}
