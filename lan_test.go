// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"context"
	"crypto/sha256"
	"encoding/binary"
	"io"
	"testing"
	"time"

	"github.com/quic-go/quic-go"

	"github.com/marcelocantos/pigeon/internal/quicdial"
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
	lan.RegisterPending("client-1", challenge, func(io.ReadWriteCloser, *quic.Conn) bool { verified <- struct{}{}; return true })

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
	lan.RegisterPending("client-1", challenge, func(io.ReadWriteCloser, *quic.Conn) bool { verified <- struct{}{}; return true })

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

// dialLANRaw completes the QUIC handshake with lan and nothing more.
func dialLANRaw(t *testing.T, ctx context.Context, lan *LANServer) *quic.Conn {
	t.Helper()
	tlsConfig, err := lanTLSConfig(lanOffer{CertHash: lan.CertHash()}, nil)
	if err != nil {
		t.Fatal(err)
	}
	conn, err := quicdial.DialAddr(ctx, lan.Addr(), tlsConfig, &quic.Config{
		MaxIdleTimeout:       60 * time.Second,
		KeepAlivePeriod:      10 * time.Second,
		HandshakeIdleTimeout: 10 * time.Second,
	}, false)
	if err != nil {
		t.Fatalf("dial: %v", err)
	}
	t.Cleanup(func() { _ = conn.CloseWithError(1, "") })
	return conn
}

// requireClosed fails unless the server closes conn within limit.
func requireClosed(t *testing.T, conn *quic.Conn, limit time.Duration, what string) {
	t.Helper()
	select {
	case <-conn.Context().Done():
	case <-time.After(limit):
		t.Fatalf("%s: still open after %v", what, limit)
	}
}

// An accepted connection has the verify budget to finish verifying,
// whatever it sends: nothing, a stream with no message, or a message
// that stops after its length. A length over the verify cap is refused
// at once. (Grok relay review 2026-12, M1.)
func TestLANUnverifiedConnectionClosedAtDeadline(t *testing.T) {
	const budget = 500 * time.Millisecond
	// Far past the budget, far short of the 60s idle timeout, which the
	// peers' keep-alives would refresh anyway.
	const limit = 8 * time.Second

	lan, err := newLANServer("127.0.0.1:0", nil, budget)
	if err != nil {
		t.Fatal(err)
	}
	defer lan.Close()
	ctx, cancel := context.WithTimeout(context.Background(), 20*time.Second)
	defer cancel()

	silent := dialLANRaw(t, ctx, lan)

	noMessage := dialLANRaw(t, ctx, lan)
	st, err := noMessage.OpenStreamSync(ctx)
	if err != nil {
		t.Fatal(err)
	}
	// One byte opens the stream on the server; the header stays short.
	if _, err := st.Write([]byte{0}); err != nil {
		t.Fatal(err)
	}

	noBody := dialLANRaw(t, ctx, lan)
	st, err = noBody.OpenStreamSync(ctx)
	if err != nil {
		t.Fatal(err)
	}
	var hdr [4]byte
	binary.BigEndian.PutUint32(hdr[:], lanMaxVerifySize)
	if _, err := st.Write(hdr[:]); err != nil {
		t.Fatal(err)
	}

	requireClosed(t, silent, limit, "a connection that opened no stream")
	requireClosed(t, noMessage, limit, "a stream that stopped inside the length")
	requireClosed(t, noBody, limit, "a message that stopped after its length")
	requireNoUnverified(t, lan, "the connections were closed")
}

// requireNoUnverified waits for the server to hold no unverified slots. A
// peer sees its connection closed when the server sends the close, and the
// server's handler gives the slot back only when it returns, a moment
// later: reading the count the instant the peer sees the close fails on a
// slow runner.
func requireNoUnverified(t *testing.T, lan *LANServer, after string) {
	t.Helper()
	deadline := time.Now().Add(5 * time.Second)
	for lan.unverified.n.Load() != 0 {
		if time.Now().After(deadline) {
			t.Fatalf("unverified connections still counted after %s: %d", after, lan.unverified.n.Load())
		}
		time.Sleep(5 * time.Millisecond)
	}
}

// A verify message longer than the cap is refused on its length, before
// the body is read or a buffer for it allocated.
func TestLANOversizedVerifyRefused(t *testing.T) {
	// A budget longer than the test: only the size check can close it.
	lan, err := newLANServer("127.0.0.1:0", nil, time.Hour)
	if err != nil {
		t.Fatal(err)
	}
	defer lan.Close()
	ctx, cancel := context.WithTimeout(context.Background(), 20*time.Second)
	defer cancel()

	conn := dialLANRaw(t, ctx, lan)
	st, err := conn.OpenStreamSync(ctx)
	if err != nil {
		t.Fatal(err)
	}
	var hdr [4]byte
	binary.BigEndian.PutUint32(hdr[:], lanMaxVerifySize+1)
	if _, err := st.Write(hdr[:]); err != nil {
		t.Fatal(err)
	}
	requireClosed(t, conn, 8*time.Second, "a verify message over the size cap")
}

// At most lanMaxUnverified connections are being verified at once. One
// more is closed on accept, and a real client verifies once the stalled
// ones have gone. (Grok relay review 2026-12, M1.)
func TestLANUnverifiedConnectionCap(t *testing.T) {
	// A budget longer than the test: only the cap can close a connection.
	lan, err := newLANServer("127.0.0.1:0", nil, time.Hour)
	if err != nil {
		t.Fatal(err)
	}
	defer lan.Close()
	challenge := []byte("0123456789abcdef0123456789abcdef")
	verified := make(chan struct{}, 1)
	lan.RegisterPending("client-1", challenge, func(io.ReadWriteCloser, *quic.Conn) bool { verified <- struct{}{}; return true })

	ctx, cancel := context.WithTimeout(context.Background(), 60*time.Second)
	defer cancel()

	stalled := make([]*quic.Conn, lanMaxUnverified)
	for i := range stalled {
		stalled[i] = dialLANRaw(t, ctx, lan)
	}
	// The server accepts a connection a moment after the dial returns.
	for lan.unverified.n.Load() < lanMaxUnverified {
		if ctx.Err() != nil {
			t.Fatalf("server holds %d unverified connections, want %d", lan.unverified.n.Load(), lanMaxUnverified)
		}
		time.Sleep(10 * time.Millisecond)
	}

	extra := dialLANRaw(t, ctx, lan)
	requireClosed(t, extra, 8*time.Second, "a connection beyond the unverified cap")
	for i, c := range stalled {
		if c.Context().Err() != nil {
			t.Fatalf("stalled connection %d was closed; the cap must refuse the newcomer, not evict", i)
		}
	}

	for _, c := range stalled {
		_ = c.CloseWithError(1, "")
	}
	for lan.unverified.n.Load() > 0 {
		if ctx.Err() != nil {
			t.Fatalf("server still holds %d unverified connections after their peers closed", lan.unverified.n.Load())
		}
		time.Sleep(10 * time.Millisecond)
	}
	tr, _, err := dialLAN(ctx, lanOffer{Addr: lan.Addr(), Challenge: challenge, CertHash: lan.CertHash()}, "client-1", nil)
	if err != nil {
		t.Fatalf("the real client was refused after the stalled connections closed: %v", err)
	}
	defer tr.Close()
	select {
	case <-verified:
	case <-ctx.Done():
		t.Fatal("the LAN server did not verify the real client")
	}
	requireNoUnverified(t, lan, "the client was verified")
}

// A verified connection the session does not take (it has ended, or is
// already on a LAN path) is closed and the dialer is never told "ok": the
// client cannot move to a connection nobody serves (formal/LANPath.tla,
// NoSilentPath).
func TestLANRefusedHandOffIsNotConfirmed(t *testing.T) {
	lan, err := NewLANServer("127.0.0.1:0", nil)
	if err != nil {
		t.Fatal(err)
	}
	defer lan.Close()
	challenge := []byte("0123456789abcdef0123456789abcdef")
	lan.RegisterPending("client-1", challenge, func(io.ReadWriteCloser, *quic.Conn) bool { return false })

	ctx, cancel := context.WithTimeout(context.Background(), 5*time.Second)
	defer cancel()
	tr, _, err := dialLAN(ctx, lanOffer{Addr: lan.Addr(), Challenge: challenge, CertHash: lan.CertHash()}, "client-1", nil)
	if err == nil {
		tr.Close()
		t.Fatal("the dialer was told ok for a connection the session refused")
	}
}

// "ok" is written only after the session has taken the connection
// (🎯T97.18): a client that acts on "ok" by leaving its relay carrier
// must find the backend already off it. With "ok" written first, a
// backend that had not swapped yet read the end of its relay carrier as
// the loss of the session.
func TestLANConfirmsOnlyAfterTheHandOff(t *testing.T) {
	lan, err := NewLANServer("127.0.0.1:0", nil)
	if err != nil {
		t.Fatal(err)
	}
	defer lan.Close()
	challenge := []byte("0123456789abcdef0123456789abcdef")
	taken := make(chan struct{})
	entered := make(chan struct{})
	lan.RegisterPending("client-1", challenge, func(io.ReadWriteCloser, *quic.Conn) bool {
		close(entered)
		<-taken
		return true
	})

	ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()
	dialed := make(chan error, 1)
	go func() {
		tr, _, err := dialLAN(ctx, lanOffer{Addr: lan.Addr(), Challenge: challenge, CertHash: lan.CertHash()}, "client-1", nil)
		if err == nil {
			defer tr.Close()
		}
		dialed <- err
	}()
	select {
	case <-entered:
	case <-ctx.Done():
		t.Fatal("the LAN server never handed the connection over")
	}
	select {
	case err := <-dialed:
		t.Fatalf("the dialer had its answer (%v) while the hand-off was still under way", err)
	case <-time.After(300 * time.Millisecond):
	}
	close(taken)
	select {
	case err := <-dialed:
		if err != nil {
			t.Fatalf("dial after the hand-off: %v", err)
		}
	case <-ctx.Done():
		t.Fatal("the dialer never got ok after the hand-off")
	}
}
