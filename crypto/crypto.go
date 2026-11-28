// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Package crypto holds pigeon's long-term key handling in Go: the
// Identity interface (an endpoint's X25519 static key), instance IDs
// derived from it, the protocol v2 stored PairingRecord, and the
// relay-auth key derivation the Go relay checks ownership proofs with.
//
// It has no handshake and no AEAD. The Noise_IKpsk2 handshake and the
// record layer are implemented once, in the C core, and Go reaches them
// through package cwire (docs/protocol-v2.md section 2, 🎯T73 decision
// 6). No API here takes or returns a symmetric traffic key.
package crypto

import (
	"crypto/ecdh"
	"crypto/sha256"

	"golang.org/x/crypto/hkdf"
)

// DeriveSessionKey performs X25519 with peerPub and derives a 32-byte key
// with HKDF-SHA256 (empty salt) under info. It is the relay-auth KDF of
// docs/protocol-v2.md section 5.3 (info "pigeon/v2/relay-auth"); crypto/ecdh
// rejects an all-zero X25519 result.
func DeriveSessionKey(priv *ecdh.PrivateKey, peerPub *ecdh.PublicKey, info []byte) ([]byte, error) {
	shared, err := priv.ECDH(peerPub)
	if err != nil {
		return nil, err
	}
	defer clear(shared)
	return hkdfDerive(shared, info)
}

func hkdfDerive(ikm, info []byte) ([]byte, error) {
	r := hkdf.New(sha256.New, ikm, nil, info)
	key := make([]byte, 32)
	if _, err := r.Read(key); err != nil {
		return nil, err
	}
	return key, nil
}
