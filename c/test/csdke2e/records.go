// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package csdke2e

import (
	"crypto/rand"

	"github.com/marcelocantos/pigeon/crypto"
)

// PairingRecord is the v2 stored record (docs/protocol-v2.md section 9).
type PairingRecord = crypto.PairingRecord

// mintRecords returns the backend's (responder) and the client's
// (initiator) records of one pairing, skipping the ceremony.
func mintRecords(backend, client crypto.Identity, relayURL string) (backendView, clientView *PairingRecord, err error) {
	secret := make([]byte, 32)
	if _, err := rand.Read(secret); err != nil {
		return nil, nil, err
	}
	backendView = &PairingRecord{
		Role: crypto.RoleResponder, LocalStaticPublic: backend.PublicKey(),
		PeerStaticPublic: client.PublicKey(), PeerInstanceID: client.InstanceID(),
		PairingSecret: secret,
	}
	clientView = &PairingRecord{
		Role: crypto.RoleInitiator, LocalStaticPublic: client.PublicKey(),
		PeerStaticPublic: backend.PublicKey(), PeerInstanceID: backend.InstanceID(),
		PairingSecret: append([]byte(nil), secret...), RelayURL: relayURL,
	}
	return backendView, clientView, nil
}
