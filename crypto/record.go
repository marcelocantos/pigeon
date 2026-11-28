// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package crypto

import (
	"bytes"
	"crypto/subtle"
	"errors"
	"fmt"
	"unicode/utf8"
)

// Role is an endpoint's role in sessions with a paired peer
// (docs/protocol-v2.md section 1): the initiator dials connect:<id>, the
// responder registers and parks listens.
type Role byte

const (
	RoleInitiator Role = 0x01
	RoleResponder Role = 0x02
)

// Stored pairing record layout (docs/protocol-v2.md section 9).
const (
	recordVersion        = 0x02
	recordKeyLen         = 32
	recordInstanceIDLen  = 22
	recordSecretLen      = 32
	recordMaxRelayURLLen = 255

	recordRoleOffset    = 4
	recordLocalOffset   = 5
	recordPeerOffset    = recordLocalOffset + recordKeyLen
	recordPeerIDOffset  = recordPeerOffset + recordKeyLen
	recordSecretOffset  = recordPeerIDOffset + recordInstanceIDLen
	recordURLLenOffset  = recordSecretOffset + recordSecretLen
	recordURLOffset     = recordURLLenOffset + 1
	recordMinLen        = recordURLOffset                        // 124
	recordMaxLen        = recordURLOffset + recordMaxRelayURLLen // 379
	recordMagicAndVers  = "PGR\x02"
	recordMagicLen      = 3
	recordVersionOffset = recordMagicLen
)

// ErrInvalidPairingRecord is returned for a record that fails to decode
// or check. It carries no detail about which check failed.
var ErrInvalidPairingRecord = errors.New("crypto: invalid pairing record")

// PairingRecord is what both sides store after a v2 pairing
// (docs/protocol-v2.md section 9): the peer's authenticated static
// public key, its instance ID computed from that key, the pairing secret
// (the psk of every later session handshake), the relay URL, and this
// side's role in those sessions.
//
// It holds no private key: the local static private key stays in the
// Identity. It does hold the pairing secret, so store it under OS
// protection (Keychain, a 0600 file created atomically). Persist it with
// Marshal and load it with UnmarshalPairingRecord, which checks it
// against the Identity in use.
type PairingRecord struct {
	Role              Role
	LocalStaticPublic []byte // 32 bytes: this side's Identity.PublicKey()
	PeerStaticPublic  []byte // 32 bytes: the peer's authenticated static key
	PeerInstanceID    string // InstanceIDFromPublicKey(PeerStaticPublic)
	PairingSecret     []byte // 32 bytes
	RelayURL          string
}

func (r *PairingRecord) check() error {
	if r.Role != RoleInitiator && r.Role != RoleResponder {
		return ErrInvalidPairingRecord
	}
	if len(r.LocalStaticPublic) != recordKeyLen || len(r.PeerStaticPublic) != recordKeyLen ||
		len(r.PairingSecret) != recordSecretLen {
		return ErrInvalidPairingRecord
	}
	if len(r.RelayURL) > recordMaxRelayURLLen || !utf8.ValidString(r.RelayURL) ||
		bytes.IndexByte([]byte(r.RelayURL), 0) >= 0 {
		return ErrInvalidPairingRecord
	}
	// The stored ID is lookup convenience only: it must be recomputable
	// from the key (section 3).
	if r.PeerInstanceID != InstanceIDFromPublicKey(r.PeerStaticPublic) {
		return ErrInvalidPairingRecord
	}
	return nil
}

// Marshal encodes the record in the "PGR" version 2 layout. It refuses a
// record whose peer instance ID is not computed from its peer key.
func (r *PairingRecord) Marshal() ([]byte, error) {
	if err := r.check(); err != nil {
		return nil, err
	}
	out := make([]byte, 0, recordURLOffset+len(r.RelayURL))
	out = append(out, recordMagicAndVers...)
	out = append(out, byte(r.Role))
	out = append(out, r.LocalStaticPublic...)
	out = append(out, r.PeerStaticPublic...)
	out = append(out, r.PeerInstanceID...)
	out = append(out, r.PairingSecret...)
	out = append(out, byte(len(r.RelayURL)))
	out = append(out, r.RelayURL...)
	return out, nil
}

// UnmarshalPairingRecord decodes and checks a record for the Identity
// whose public key is localStaticPublic. It rejects a wrong magic or
// version (v1 records are version 0x01), an invalid role, a stored peer
// instance ID that is not InstanceID of the stored peer key, a record
// made for another identity, and trailing bytes.
func UnmarshalPairingRecord(data, localStaticPublic []byte) (*PairingRecord, error) {
	if len(data) < recordMinLen || len(data) > recordMaxLen {
		return nil, ErrInvalidPairingRecord
	}
	if string(data[:recordVersionOffset+1]) != recordMagicAndVers {
		return nil, ErrInvalidPairingRecord
	}
	urlLen := int(data[recordURLLenOffset])
	if recordURLOffset+urlLen != len(data) {
		return nil, ErrInvalidPairingRecord
	}
	local := data[recordLocalOffset:recordPeerOffset]
	if len(localStaticPublic) != recordKeyLen || subtle.ConstantTimeCompare(local, localStaticPublic) != 1 {
		return nil, ErrInvalidPairingRecord
	}
	r := &PairingRecord{
		Role:              Role(data[recordRoleOffset]),
		LocalStaticPublic: append([]byte(nil), local...),
		PeerStaticPublic:  append([]byte(nil), data[recordPeerOffset:recordPeerIDOffset]...),
		PeerInstanceID:    string(data[recordPeerIDOffset:recordSecretOffset]),
		PairingSecret:     append([]byte(nil), data[recordSecretOffset:recordURLLenOffset]...),
		RelayURL:          string(data[recordURLOffset:]),
	}
	if err := r.check(); err != nil {
		return nil, err
	}
	return r, nil
}

// String omits the pairing secret.
func (r *PairingRecord) String() string {
	return fmt.Sprintf("PairingRecord{role=%d peer=%s relay=%q}", r.Role, r.PeerInstanceID, r.RelayURL)
}
