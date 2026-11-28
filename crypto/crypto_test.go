// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package crypto

import (
	"bytes"
	"crypto/ecdh"
	"crypto/rand"
	"testing"
)

func TestDeriveSessionKeyAgrees(t *testing.T) {
	a, err := ecdh.X25519().GenerateKey(rand.Reader)
	if err != nil {
		t.Fatal(err)
	}
	b, err := ecdh.X25519().GenerateKey(rand.Reader)
	if err != nil {
		t.Fatal(err)
	}
	ka, err := DeriveSessionKey(a, b.PublicKey(), []byte("pigeon/v2/relay-auth"))
	if err != nil {
		t.Fatal(err)
	}
	kb, err := DeriveSessionKey(b, a.PublicKey(), []byte("pigeon/v2/relay-auth"))
	if err != nil {
		t.Fatal(err)
	}
	if !bytes.Equal(ka, kb) || len(ka) != 32 {
		t.Fatal("the two sides derive different keys")
	}
	other, err := DeriveSessionKey(a, b.PublicKey(), []byte("another label"))
	if err != nil {
		t.Fatal(err)
	}
	if bytes.Equal(ka, other) {
		t.Fatal("the info label does not separate keys")
	}
}

func TestDeriveSessionKeyBadKey(t *testing.T) {
	// X25519 private key with a P-256 public key: ECDH must fail.
	x, err := ecdh.X25519().GenerateKey(rand.Reader)
	if err != nil {
		t.Fatal(err)
	}
	p256Priv, err := ecdh.P256().GenerateKey(rand.Reader)
	if err != nil {
		t.Fatal(err)
	}
	if _, err := DeriveSessionKey(x, p256Priv.PublicKey(), []byte("info")); err == nil {
		t.Fatal("expected error for cross-curve ECDH")
	}
}
