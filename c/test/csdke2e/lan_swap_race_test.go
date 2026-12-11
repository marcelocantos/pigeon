// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build csdke2e && pigeon_tamper

package csdke2e

// 🎯T99: a KNOWN PRODUCT DEFECT, pinned so it cannot go unnoticed or be
// mistaken for a harness flake.
//
// lan_upgrade.go: the backend swaps its session onto the LAN connection the
// moment the client's challenge verifies, and closes its relay carrier
// lanSwapGrace (50 ms) later, whatever the client has done. The client swaps
// when the backend's "ok" reaches it over the LAN path. If that takes longer
// than the grace (a lossy or slow LAN path: any one-way delay over 50 ms),
// the relay ends the client's relay connection first, the client's session
// reads the end of its primary stream before it has swapped, and declares
// itself lost, although the LAN connection is verified and the swap
// completes a moment later. The backend is lost with it when the client
// closes. TestTamperLANDatagrams/extreme/go-go meets this about one run in
// ten on a busy machine (30% loss and reordering on the LAN path delay the
// "ok" past 50 ms); on a quiet one it passes.
//
// This test makes the delay deterministic: a LAN path with 100 ms one way and
// no loss. It asserts that the session is lost, which is the defect. When the
// defect is fixed (the relay carrier outlives a swap that is still under way,
// or the session survives the end of a carrier it is about to leave) this
// test fails: delete it, and the lossy-LAN scenario then passes reliably.

import (
	"context"
	"errors"
	"fmt"
	"testing"
	"time"

	"github.com/marcelocantos/pigeon"
	"github.com/marcelocantos/pigeon/crypto"
	"github.com/marcelocantos/pigeon/faultproxy"
)

func TestTamperKnownDefectSlowLANPath(t *testing.T) {
	relay := startTamperRelay(t)
	bond := mintInteropBond(t, t.TempDir(), relay.url, "lanslow")

	lan, err := pigeon.NewLANServer("127.0.0.1:0", nil)
	if err != nil {
		t.Fatal(err)
	}
	defer lan.Close()
	proxy, err := faultproxy.New(lan.Addr(), &faultproxy.Profile{Latency: 100 * time.Millisecond})
	if err != nil {
		t.Fatal(err)
	}
	defer proxy.Close()
	lan.SetAdvertisedAddr(proxy.Addr())

	ctx, cancel := context.WithTimeout(context.Background(), 60*time.Second)
	defer cancel()
	l, _, err := pigeon.Register(ctx, &pigeon.RegisterArgs{
		Identity: bond.backendID,
		Pairing: func(peer string) (*crypto.PairingRecord, error) {
			if peer == bond.clientID.InstanceID() {
				return bond.backendGo, nil
			}
			return nil, fmt.Errorf("unknown client %s", peer)
		},
		Relay: relay.url, TLS: clientTLS(t), LAN: lan,
	})
	if err != nil {
		t.Fatal(err)
	}
	defer l.Close()
	for i := 0; i < 200 && l.ParkedListenCount() == 0; i++ {
		time.Sleep(10 * time.Millisecond)
	}
	accepted := make(chan *pigeon.Session, 1)
	go func() {
		if s, err := l.Accept(ctx); err == nil {
			accepted <- s
		}
	}()

	sess, err := pigeon.Connect(ctx, &pigeon.ConnectArgs{Record: bond.clientGo, Identity: bond.clientID, TLS: clientTLS(t), PreferLAN: true})
	if err != nil {
		t.Fatal(err)
	}
	defer sess.Close()

	// The client moves to the LAN path or its session ends, whichever comes
	// first; wait for the session's fate after the move.
	select {
	case <-sess.LANReady():
	case <-sess.Done():
	case <-time.After(15 * time.Second):
		t.Fatal("the session neither moved to the LAN path nor ended")
	}
	select {
	case <-sess.Done():
		if err := sess.Err(); !errors.Is(err, pigeon.ErrSessionLost) {
			t.Fatalf("the session ended %v, want lost (the known defect)", err)
		}
	case <-time.After(3 * time.Second):
		t.Fatalf("the session survived a LAN path with 100 ms one-way delay (UsingLAN=%v): the defect in lan_upgrade.go is fixed; delete this test", sess.UsingLAN())
	}
}
