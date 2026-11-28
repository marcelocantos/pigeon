// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"context"
	"crypto/sha256"
	"io"
	"testing"
	"time"

	"github.com/quic-go/quic-go"
)

// The LAN client pins the LAN server's certificate to the hash in the
// (sealed) offer, and refuses an offer with no hash unless the
// application verifies the server itself.
func TestLANDialChecksOfferedCertHash(t *testing.T) {
	lan, err := NewLANServer("127.0.0.1:0", nil)
	if err != nil {
		t.Fatal(err)
	}
	defer lan.Close()
	challenge := []byte("0123456789abcdef0123456789abcdef")
	verified := make(chan struct{}, 1)
	lan.RegisterPending("client-1", challenge, func(io.ReadWriteCloser, *quic.Conn) { verified <- struct{}{} })

	ctx, cancel := context.WithTimeout(context.Background(), 5*time.Second)
	defer cancel()

	wrong := sha256.Sum256([]byte("another certificate"))
	if _, _, err := dialLAN(ctx, lanOffer{Addr: lan.Addr(), Challenge: challenge, CertHash: wrong[:]}, "client-1", nil); err == nil {
		t.Fatal("dial succeeded against a certificate that does not match the offer")
	}
	if _, _, err := dialLAN(ctx, lanOffer{Addr: lan.Addr(), Challenge: challenge}, "client-1", nil); err == nil {
		t.Fatal("dial succeeded with no certificate hash and no LANTLS")
	}
	tr, _, err := dialLAN(ctx, lanOffer{Addr: lan.Addr(), Challenge: challenge, CertHash: lan.CertHash()}, "client-1", nil)
	if err != nil {
		t.Fatalf("dial with the offered hash: %v", err)
	}
	defer tr.Close()
	select {
	case <-verified:
	case <-ctx.Done():
		t.Fatal("the LAN server did not verify the client")
	}
}

// A dialer presenting a wrong challenge is refused without consuming the
// pending entry, so the real client still upgrades afterwards.
func TestLANWrongChallengeKeepsPendingEntry(t *testing.T) {
	lan, err := NewLANServer("127.0.0.1:0", nil)
	if err != nil {
		t.Fatal(err)
	}
	defer lan.Close()
	challenge := []byte("0123456789abcdef0123456789abcdef")
	verified := make(chan struct{}, 1)
	lan.RegisterPending("client-1", challenge, func(io.ReadWriteCloser, *quic.Conn) { verified <- struct{}{} })

	ctx, cancel := context.WithTimeout(context.Background(), 5*time.Second)
	defer cancel()
	bad := append([]byte(nil), challenge...)
	bad[0] ^= 1
	if _, _, err := dialLAN(ctx, lanOffer{Addr: lan.Addr(), Challenge: bad, CertHash: lan.CertHash()}, "client-1", nil); err == nil {
		t.Fatal("a wrong challenge was accepted")
	}
	tr, _, err := dialLAN(ctx, lanOffer{Addr: lan.Addr(), Challenge: challenge, CertHash: lan.CertHash()}, "client-1", nil)
	if err != nil {
		t.Fatalf("the real client was refused after a wrong-challenge dial: %v", err)
	}
	defer tr.Close()
	select {
	case <-verified:
	case <-ctx.Done():
		t.Fatal("the LAN server did not verify the real client")
	}
}
