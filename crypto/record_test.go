// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package crypto

import (
	"bytes"
	"crypto/ecdh"
	"crypto/rand"
	"errors"
	"testing"
)

func testRecord(t *testing.T) *PairingRecord {
	t.Helper()
	local, err := ecdh.X25519().GenerateKey(rand.Reader)
	if err != nil {
		t.Fatal(err)
	}
	peer, err := ecdh.X25519().GenerateKey(rand.Reader)
	if err != nil {
		t.Fatal(err)
	}
	secret := make([]byte, 32)
	if _, err := rand.Read(secret); err != nil {
		t.Fatal(err)
	}
	return &PairingRecord{
		Role:              RoleInitiator,
		LocalStaticPublic: local.PublicKey().Bytes(),
		PeerStaticPublic:  peer.PublicKey().Bytes(),
		PeerInstanceID:    InstanceIDFromPublicKey(peer.PublicKey().Bytes()),
		PairingSecret:     secret,
		RelayURL:          "https://relay.example.com",
	}
}

func TestPairingRecordV2RoundTrip(t *testing.T) {
	r := testRecord(t)
	enc, err := r.Marshal()
	if err != nil {
		t.Fatal(err)
	}
	if len(enc) != 124+len(r.RelayURL) || !bytes.HasPrefix(enc, []byte("PGR\x02")) {
		t.Fatalf("layout: %d bytes, prefix %x", len(enc), enc[:4])
	}
	back, err := UnmarshalPairingRecord(enc, r.LocalStaticPublic)
	if err != nil {
		t.Fatal(err)
	}
	if back.Role != r.Role || !bytes.Equal(back.PeerStaticPublic, r.PeerStaticPublic) ||
		back.PeerInstanceID != r.PeerInstanceID || !bytes.Equal(back.PairingSecret, r.PairingSecret) ||
		back.RelayURL != r.RelayURL || !bytes.Equal(back.LocalStaticPublic, r.LocalStaticPublic) {
		t.Fatalf("round trip: got %+v want %+v", back, r)
	}
	// A responder may store an empty relay URL (section 9).
	r.RelayURL = ""
	if enc, err = r.Marshal(); err != nil {
		t.Fatal(err)
	}
	if _, err := UnmarshalPairingRecord(enc, r.LocalStaticPublic); err != nil {
		t.Fatalf("empty relay URL: %v", err)
	}
}

func TestPairingRecordV2TamperRejected(t *testing.T) {
	r := testRecord(t)
	enc, err := r.Marshal()
	if err != nil {
		t.Fatal(err)
	}
	mutate := func(f func([]byte) []byte) []byte {
		c := append([]byte(nil), enc...)
		return f(c)
	}
	cases := map[string][]byte{
		"wrong peer instance ID":  mutate(func(b []byte) []byte { b[69] ^= 1; return b }),
		"peer key without its ID": mutate(func(b []byte) []byte { b[37] ^= 1; return b }),
		"v1 version":              mutate(func(b []byte) []byte { b[3] = 0x01; return b }),
		"bad magic":               mutate(func(b []byte) []byte { b[0] = 'X'; return b }),
		"bad role":                mutate(func(b []byte) []byte { b[4] = 0x03; return b }),
		"trailing byte":           mutate(func(b []byte) []byte { return append(b, 0) }),
		"truncated":               mutate(func(b []byte) []byte { return b[:len(b)-1] }),
		"URL not UTF-8":           mutate(func(b []byte) []byte { b[124] = 0xff; return b }),
	}
	for name, data := range cases {
		if _, err := UnmarshalPairingRecord(data, r.LocalStaticPublic); !errors.Is(err, ErrInvalidPairingRecord) {
			t.Errorf("%s: got %v, want ErrInvalidPairingRecord", name, err)
		}
	}
	other, _ := ecdh.X25519().GenerateKey(rand.Reader)
	if _, err := UnmarshalPairingRecord(enc, other.PublicKey().Bytes()); !errors.Is(err, ErrInvalidPairingRecord) {
		t.Errorf("another identity's record: got %v", err)
	}
	bad := *r
	bad.PeerInstanceID = InstanceIDFromPublicKey(r.LocalStaticPublic)
	if _, err := bad.Marshal(); !errors.Is(err, ErrInvalidPairingRecord) {
		t.Errorf("Marshal with a wrong instance ID: got %v", err)
	}
}
