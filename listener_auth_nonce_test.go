// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon_test

import (
	"context"
	"crypto/tls"
	"fmt"
	"testing"
	"time"

	"github.com/marcelocantos/pigeon"
	"github.com/marcelocantos/pigeon/crypto"
)

// TestT55_2RegisterAuthNonceStoreLifetime verifies pigeon.Register wires a
// persistent BackendAuthNonceStore for the listener lifetime and tears it
// down on Close (product path; replay semantics covered in cwire + C tests).
func TestT55_2RegisterAuthNonceStoreLifetime(t *testing.T) {
	relayURL, teardown := startRelay(t)
	defer teardown()
	time.Sleep(200 * time.Millisecond)

	bid, cid, brec, _ := pairingPair(t, relayURL)
	pairings := map[string]*crypto.PairingRecord{cid.InstanceID(): brec}

	ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()

	tlsCfg := &tls.Config{InsecureSkipVerify: true}

	listener, _, err := pigeon.Register(ctx, &pigeon.RegisterArgs{
		Identity: bid,
		Pairing: func(clientInstanceID string) (*crypto.PairingRecord, error) {
			rec, ok := pairings[clientInstanceID]
			if !ok {
				return nil, fmt.Errorf("unknown client %q", clientInstanceID)
			}
			return rec, nil
		},
		Relay: relayURL,
		TLS:   tlsCfg,
	})
	if err != nil {
		t.Fatalf("Register: %v", err)
	}
	if listener.AuthNonceStoreForTest() == nil {
		t.Fatal("Register must initialise auth nonce store")
	}
	if err := listener.Close(); err != nil {
		t.Fatalf("Close: %v", err)
	}
	if listener.AuthNonceStoreForTest() != nil {
		t.Fatal("Close must release auth nonce store")
	}
}
