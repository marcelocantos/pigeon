// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build csdke2e

package csdke2e

import (
	"context"
	"crypto/tls"
	"encoding/binary"
	"io"
	"net"
	"strings"
	"testing"
	"time"

	"github.com/quic-go/quic-go"
)

// 🎯T72.2: the C SDK verifies the relay's certificate and host by
// default, before the greeting (which carries the bearer token) is
// sent. Each test here fails if init_ssl stops setting SSL_VERIFY_PEER
// or the host check (c/src/ngtcp2_transport.c).

const verifyFailed = "relay certificate verification failed"

// greetingRecorder is a fake relay: it completes the QUIC handshake with
// its certificate and records the first frame on the first stream (the
// greeting), then closes the connection, so a dial that gets that far
// fails on the missing ack; what matters is whether the greeting was
// sent.
type greetingRecorder struct {
	ln        *quic.Listener
	port      string
	greetings chan string
}

func startGreetingRecorder(t *testing.T, cert tls.Certificate) *greetingRecorder {
	t.Helper()
	ln, err := quic.ListenAddr("127.0.0.1:0", recorderTLS(cert), &quic.Config{EnableDatagrams: true})
	if err != nil {
		t.Fatal(err)
	}
	_, port, _ := net.SplitHostPort(ln.Addr().String())
	r := &greetingRecorder{ln: ln, port: port, greetings: make(chan string, 4)}
	go r.serve(ln)
	t.Cleanup(func() { _ = ln.Close() })
	return r
}

// startLocalhostGreetingRecorder is startGreetingRecorder on both
// loopback addresses at one port, so that a client dialling the name
// "localhost" reaches it whichever address it resolves first.
func startLocalhostGreetingRecorder(t *testing.T, cert tls.Certificate) *greetingRecorder {
	t.Helper()
	for attempt := 0; attempt < 20; attempt++ {
		v4, err := quic.ListenAddr("127.0.0.1:0", recorderTLS(cert), &quic.Config{EnableDatagrams: true})
		if err != nil {
			t.Fatal(err)
		}
		_, port, _ := net.SplitHostPort(v4.Addr().String())
		v6, err := quic.ListenAddr(net.JoinHostPort("::1", port), recorderTLS(cert), &quic.Config{EnableDatagrams: true})
		if err != nil {
			_ = v4.Close() // the port is taken on ::1; try another
			continue
		}
		r := &greetingRecorder{ln: v4, port: port, greetings: make(chan string, 4)}
		go r.serve(v4)
		go r.serve(v6)
		t.Cleanup(func() { _ = v4.Close(); _ = v6.Close() })
		return r
	}
	t.Fatal("no port free on both loopback addresses")
	return nil
}

func recorderTLS(cert tls.Certificate) *tls.Config {
	return &tls.Config{Certificates: []tls.Certificate{cert}, NextProtos: []string{"pigeon"}}
}

func (r *greetingRecorder) serve(ln *quic.Listener) {
	for {
		conn, err := ln.Accept(context.Background())
		if err != nil {
			return
		}
		go func() {
			st, err := conn.AcceptStream(context.Background())
			if err != nil {
				return
			}
			var n [4]byte
			if _, err := io.ReadFull(st, n[:]); err != nil {
				return
			}
			msg := make([]byte, binary.BigEndian.Uint32(n[:]))
			if _, err := io.ReadFull(st, msg); err != nil {
				return
			}
			r.greetings <- string(msg)
			_ = conn.CloseWithError(0, "recorded")
		}()
	}
}

// greeting returns the recorded greeting, or "" if none arrived within d.
func (r *greetingRecorder) greeting(d time.Duration) string {
	select {
	case g := <-r.greetings:
		return g
	case <-time.After(d):
		return ""
	}
}

// A C client with the default config refuses a self-signed relay whose
// certificate it was not given, and the bearer token never leaves it.
func TestCVerifyRefusesUntrustedRelay(t *testing.T) {
	cert, pem := testRelayCert(t)
	rec := startGreetingRecorder(t, cert)

	err := dialC("127.0.0.1", rec.port, roleRegister, "", "secret-token", "", false)
	if err == nil || !strings.Contains(err.Error(), verifyFailed) {
		t.Fatalf("default dial to an untrusted relay: got %v, want %q", err, verifyFailed)
	}
	if g := rec.greeting(500 * time.Millisecond); g != "" {
		t.Fatalf("the relay received the greeting %q from an unverified connection", g)
	}

	// Control: given the certificate, the same dial sends the greeting
	// (with the token) and then fails only on the recorder's silence.
	_ = dialC("127.0.0.1", rec.port, roleRegister, "", "secret-token", pem, false)
	if g := rec.greeting(5 * time.Second); !strings.HasPrefix(g, "register:secret-token") {
		t.Fatalf("trusted dial: recorder saw greeting %q, want the register greeting with the token", g)
	}
}

// The high-level entry points default to verification too: a zero
// pigeon_register_args.tls / pigeon_connect_args.tls refuses a relay
// whose certificate the platform does not trust.
func TestCVerifyHighLevelDefaults(t *testing.T) {
	relay := startRelay(t)
	defer relay.stop()
	tmp := t.TempDir()
	b := mintBond(t, tmp, relay.url, "defaults")
	resolve := func(string) (*PairingRecord, bool) { return b.backendView, true }

	if l, err := registerBackendTrusting(relay.host, relay.port, b.backendID.InstanceID(), b.backendID.InstanceID(), "", nil, resolve); err == nil {
		l.Close()
		t.Fatal("pigeon_register with default TLS registered with an untrusted relay")
	}
	if c, err := connectClientTrusting(relay.host, relay.port, b.backendID.InstanceID(), b.clientID.InstanceID(), b.clientView, "", "", nil); err == nil {
		c.Close()
		t.Fatal("pigeon_connect with default TLS connected to an untrusted relay")
	}
	if err := dialC(relay.host, relay.port, roleConnect, b.backendID.InstanceID(), "", "", false); err == nil || !strings.Contains(err.Error(), verifyFailed) {
		t.Fatalf("CONNECT with default TLS: got %v, want %q", err, verifyFailed)
	}

	// The explicit opt-out still connects (development relays).
	if err := dialC(relay.host, relay.port, roleRegister, "", "", "", true); err != nil {
		t.Fatalf("insecure_skip_verify register: %v", err)
	}
}

// A C client refuses a relay whose certificate it trusts but which
// names another host.
func TestCVerifyRefusesWrongHost(t *testing.T) {
	for _, tc := range []struct {
		name string
		spec certSpec
		want string
	}{
		{"dns-only-cert", certSpec{dns: []string{"localhost"}}, "IP address mismatch"},
		{"other-ip", certSpec{ips: []net.IP{net.IPv4(127, 0, 0, 2)}}, "IP address mismatch"},
		{"other-name", certSpec{dns: []string{"relay.wrong.example"}}, "IP address mismatch"},
	} {
		t.Run(tc.name, func(t *testing.T) {
			c, err := newCert(tc.spec)
			if err != nil {
				t.Fatal(err)
			}
			rec := startGreetingRecorder(t, c.tls)
			err = dialC("127.0.0.1", rec.port, roleRegister, "", "secret-token", c.pem, false)
			if err == nil || !strings.Contains(err.Error(), verifyFailed) || !strings.Contains(err.Error(), tc.want) {
				t.Fatalf("got %v, want %q (%s)", err, verifyFailed, tc.want)
			}
			if g := rec.greeting(500 * time.Millisecond); g != "" {
				t.Fatalf("the relay received the greeting %q from a wrong-host connection", g)
			}
		})
	}
}

// A C client dialling a DNS name refuses a trusted certificate that names
// another host, and sends the greeting once the certificate names the
// one it dialled.
func TestCVerifyRefusesWrongHostName(t *testing.T) {
	wrong, err := newCert(certSpec{dns: []string{"relay.wrong.example"}})
	if err != nil {
		t.Fatal(err)
	}
	rec := startLocalhostGreetingRecorder(t, wrong.tls)
	err = dialC("localhost", rec.port, roleRegister, "", "secret-token", wrong.pem, false)
	if err == nil || !strings.Contains(err.Error(), verifyFailed) || !strings.Contains(err.Error(), "hostname mismatch") {
		t.Fatalf("dial localhost, certificate for relay.wrong.example: got %v, want %q (hostname mismatch)", err, verifyFailed)
	}
	if g := rec.greeting(500 * time.Millisecond); g != "" {
		t.Fatalf("the relay received the greeting %q from a wrong-host connection", g)
	}

	// Control: a certificate naming localhost verifies and the greeting
	// is sent.
	right, err := newCert(certSpec{dns: []string{"localhost"}})
	if err != nil {
		t.Fatal(err)
	}
	rec = startLocalhostGreetingRecorder(t, right.tls)
	_ = dialC("localhost", rec.port, roleRegister, "", "secret-token", right.pem, false)
	if g := rec.greeting(5 * time.Second); !strings.HasPrefix(g, "register:secret-token") {
		t.Fatalf("dial localhost, certificate for localhost: recorder saw %q, want the register greeting", g)
	}
}

// A C client given the relay's CA (not the leaf) verifies the chain and
// connects, through the low-level transport and through pigeon_register
// + pigeon_connect with a session round trip.
func TestCVerifyTrustsGivenCA(t *testing.T) {
	ca, err := newCert(certSpec{isCA: true})
	if err != nil {
		t.Fatal(err)
	}
	leaf, err := newCert(certSpec{ips: []net.IP{net.IPv4(127, 0, 0, 1)}, parent: ca})
	if err != nil {
		t.Fatal(err)
	}
	relay := startRelayWithCert(t, leaf.tls)
	defer relay.stop()

	if err := dialC(relay.host, relay.port, roleRegister, "", "", ca.pem, false); err != nil {
		t.Fatalf("dial trusting the CA: %v", err)
	}
	// A different CA is not enough.
	other, err := newCert(certSpec{isCA: true})
	if err != nil {
		t.Fatal(err)
	}
	if err := dialC(relay.host, relay.port, roleRegister, "", "", other.pem, false); err == nil || !strings.Contains(err.Error(), verifyFailed) {
		t.Fatalf("dial trusting another CA: got %v, want %q", err, verifyFailed)
	}

	tmp := t.TempDir()
	b := mintBond(t, tmp, relay.url, "ca")
	l, err := registerBackendTrusting(relay.host, relay.port, b.backendID.InstanceID(), b.backendID.InstanceID(), ca.pem, nil,
		func(string) (*PairingRecord, bool) { return b.backendView, true })
	if err != nil {
		t.Fatalf("pigeon_register trusting the CA: %v", err)
	}
	defer l.Close()

	accepted := make(chan error, 1)
	go func() {
		s, err := l.Accept() // the listen dial reuses the register's TLS config
		if err == nil {
			s.Close()
		}
		accepted <- err
	}()
	conn, err := connectClientTrusting(relay.host, relay.port, b.backendID.InstanceID(), b.clientID.InstanceID(), b.clientView, "", ca.pem, nil)
	if err != nil {
		t.Fatalf("pigeon_connect trusting the CA: %v", err)
	}
	defer conn.Close()
	select {
	case err := <-accepted:
		if err != nil {
			t.Fatalf("pigeon_listener_accept: %v", err)
		}
	case <-time.After(15 * time.Second):
		t.Fatal("no accept within 15 s")
	}
}
