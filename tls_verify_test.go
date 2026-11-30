// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon_test

import (
	"context"
	"crypto/ecdsa"
	"crypto/elliptic"
	"crypto/rand"
	"crypto/tls"
	"crypto/x509"
	"crypto/x509/pkix"
	"encoding/binary"
	"fmt"
	"io"
	"math/big"
	"net"
	"strings"
	"testing"
	"time"

	"github.com/quic-go/quic-go"

	"github.com/marcelocantos/pigeon"
	"github.com/marcelocantos/pigeon/crypto"
)

// 🎯T72.2: with a nil TLS config, Register, Connect, ListenPairing and
// DialPairing verify the relay's certificate against the system roots
// and its host, before the greeting (which carries the bearer token) is
// sent. Each negative test here fails if a nil TLS falls back to
// InsecureSkipVerify again.

// tlsCert is a test certificate and its parsed form.
type tlsCert struct {
	tls  tls.Certificate
	x509 *x509.Certificate
	key  *ecdsa.PrivateKey
}

// newTLSCert makes a certificate for dns / ips, signed by parent (nil =
// self-signed); isCA makes it a CA.
func newTLSCert(t *testing.T, dns []string, ips []net.IP, isCA bool, parent *tlsCert) *tlsCert {
	t.Helper()
	key, err := ecdsa.GenerateKey(elliptic.P256(), rand.Reader)
	if err != nil {
		t.Fatal(err)
	}
	serial, _ := rand.Int(rand.Reader, new(big.Int).Lsh(big.NewInt(1), 128))
	notBefore := time.Now().Add(-time.Hour)
	tmpl := &x509.Certificate{
		SerialNumber: serial,
		Subject:      pkix.Name{CommonName: "pigeon test relay"},
		DNSNames:     dns,
		IPAddresses:  ips,
		NotBefore:    notBefore,
		NotAfter:     notBefore.Add(24 * time.Hour),
		KeyUsage:     x509.KeyUsageDigitalSignature,
		ExtKeyUsage:  []x509.ExtKeyUsage{x509.ExtKeyUsageServerAuth},
	}
	if isCA {
		tmpl.Subject.CommonName = "pigeon test CA"
		tmpl.IsCA, tmpl.BasicConstraintsValid = true, true
		tmpl.KeyUsage = x509.KeyUsageCertSign | x509.KeyUsageDigitalSignature
		tmpl.ExtKeyUsage = nil
	}
	issuer, signer := tmpl, key
	if parent != nil {
		issuer, signer = parent.x509, parent.key
	}
	der, err := x509.CreateCertificate(rand.Reader, tmpl, issuer, &key.PublicKey, signer)
	if err != nil {
		t.Fatal(err)
	}
	cert, err := x509.ParseCertificate(der)
	if err != nil {
		t.Fatal(err)
	}
	chain := [][]byte{der}
	if parent != nil {
		chain = append(chain, parent.x509.Raw)
	}
	return &tlsCert{tls: tls.Certificate{Certificate: chain, PrivateKey: key}, x509: cert, key: key}
}

func trusting(c *tlsCert) *tls.Config {
	roots := x509.NewCertPool()
	roots.AddCert(c.x509)
	return &tls.Config{RootCAs: roots}
}

// startRelayServing brings up a raw QUIC relay on 127.0.0.1 serving cert.
func startRelayServing(t *testing.T, cert tls.Certificate) string {
	t.Helper()
	tlsCfg := &tls.Config{Certificates: []tls.Certificate{cert}}
	wtSrv, err := pigeon.NewWebTransportServer("127.0.0.1:0", tlsCfg, pigeon.Auth{})
	if err != nil {
		t.Fatal(err)
	}
	udp, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1)})
	if err != nil {
		t.Fatal(err)
	}
	port := udp.LocalAddr().(*net.UDPAddr).Port
	qSrv := pigeon.NewQUICServer(fmt.Sprintf("127.0.0.1:%d", port), tlsCfg, pigeon.Auth{}, wtSrv.Hub())
	go func() { _ = qSrv.ServeWithTLS(udp, tlsCfg) }()
	t.Cleanup(func() {
		_ = qSrv.Close()
		_ = wtSrv.Close()
	})
	time.Sleep(150 * time.Millisecond)
	return fmt.Sprintf("https://127.0.0.1:%d", port)
}

// startGreetingRecorder is a fake relay: it completes the QUIC handshake
// with cert, records the first frame of the first stream (the greeting)
// and closes the connection.
func startGreetingRecorder(t *testing.T, cert tls.Certificate) (string, <-chan string) {
	t.Helper()
	ln, err := quic.ListenAddr("127.0.0.1:0", &tls.Config{
		Certificates: []tls.Certificate{cert}, NextProtos: []string{"pigeon"},
	}, &quic.Config{EnableDatagrams: true})
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { _ = ln.Close() })
	greetings := make(chan string, 4)
	go func() {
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
				greetings <- string(msg)
				_ = conn.CloseWithError(0, "recorded")
			}()
		}
	}()
	return "https://" + ln.Addr().String(), greetings
}

func greetingWithin(ch <-chan string, d time.Duration) string {
	select {
	case g := <-ch:
		return g
	case <-time.After(d):
		return ""
	}
}

func noPairing(string) (*crypto.PairingRecord, error) { return nil, fmt.Errorf("no record") }

func registerWith(ctx context.Context, t *testing.T, relayURL string, tlsCfg *tls.Config) (*pigeon.Listener, error) {
	t.Helper()
	id, err := crypto.NewFileIdentity(t.TempDir() + "/backend.json")
	if err != nil {
		t.Fatal(err)
	}
	l, _, err := pigeon.Register(ctx, &pigeon.RegisterArgs{
		Identity: id, Relay: relayURL, TLS: tlsCfg, Token: "secret-token", Pairing: noPairing,
	})
	return l, err
}

// The Go SDK with a nil TLS refuses a self-signed relay on every entry
// point, and the bearer token never reaches it.
func TestGoDefaultTLSRefusesUntrustedRelay(t *testing.T) {
	ctx, cancel := context.WithTimeout(context.Background(), 20*time.Second)
	defer cancel()
	cert := newTLSCert(t, []string{"localhost"}, []net.IP{net.IPv4(127, 0, 0, 1)}, false, nil)

	recURL, greetings := startGreetingRecorder(t, cert.tls)
	if l, err := registerWith(ctx, t, recURL, nil); err == nil {
		l.Close()
		t.Fatal("Register with nil TLS succeeded against an untrusted relay")
	} else if !strings.Contains(err.Error(), "certificate") {
		t.Fatalf("Register with nil TLS: %v, want a certificate error", err)
	}
	if g := greetingWithin(greetings, 500*time.Millisecond); g != "" {
		t.Fatalf("the relay received the greeting %q from an unverified connection", g)
	}
	// Control: trusting the certificate, the greeting (and token) is sent.
	_, _ = registerWith(ctx, t, recURL, trusting(cert))
	if g := greetingWithin(greetings, 5*time.Second); !strings.HasPrefix(g, "register:secret-token") {
		t.Fatalf("trusted Register: recorder saw %q, want the register greeting with the token", g)
	}

	relayURL := startRelayServing(t, cert.tls)
	bid, cid, _, crec := pairingPair(t, relayURL)
	_ = bid
	if s, err := pigeon.Connect(ctx, &pigeon.ConnectArgs{Record: crec, Identity: cid, Relay: relayURL}); err == nil {
		s.Close()
		t.Fatal("Connect with nil TLS succeeded against an untrusted relay")
	}
	if l, err := pigeon.ListenPairing(ctx, &pigeon.PairingListenArgs{Relay: relayURL}); err == nil {
		l.Close()
		t.Fatal("ListenPairing with nil TLS succeeded against an untrusted relay")
	}
	if p, err := pigeon.DialPairing(ctx, &pigeon.PairingDialArgs{Relay: relayURL, InstanceID: "x"}); err == nil {
		p.Close()
		t.Fatal("DialPairing with nil TLS succeeded against an untrusted relay")
	}
	// The explicit opt-out still registers.
	l, err := registerWith(ctx, t, relayURL, &tls.Config{InsecureSkipVerify: true})
	if err != nil {
		t.Fatalf("Register with InsecureSkipVerify: %v", err)
	}
	l.Close()
}

// The WebTransport (HTTP/3) dial verifies by default too: Register with
// WebTransport set and a nil TLS refuses a self-signed relay, and
// trusting its certificate registers (so the refusal is the
// certificate's, not the path's).
func TestGoDefaultTLSRefusesUntrustedRelayWebTransport(t *testing.T) {
	ctx, cancel := context.WithTimeout(context.Background(), 20*time.Second)
	defer cancel()
	cert := newTLSCert(t, []string{"localhost"}, []net.IP{net.IPv4(127, 0, 0, 1)}, false, nil)
	wtSrv, err := pigeon.NewWebTransportServer("127.0.0.1:0", &tls.Config{Certificates: []tls.Certificate{cert.tls}}, pigeon.Auth{})
	if err != nil {
		t.Fatal(err)
	}
	udp, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1)})
	if err != nil {
		t.Fatal(err)
	}
	go func() { _ = wtSrv.Serve(udp) }()
	t.Cleanup(func() { _ = wtSrv.Close() })
	relayURL := fmt.Sprintf("https://127.0.0.1:%d", udp.LocalAddr().(*net.UDPAddr).Port)

	register := func(tlsCfg *tls.Config) (*pigeon.Listener, error) {
		id, err := crypto.NewFileIdentity(t.TempDir() + "/backend.json")
		if err != nil {
			t.Fatal(err)
		}
		l, _, err := pigeon.Register(ctx, &pigeon.RegisterArgs{
			Identity: id, Relay: relayURL, TLS: tlsCfg, WebTransport: true, Pairing: noPairing,
		})
		return l, err
	}
	if l, err := register(nil); err == nil {
		l.Close()
		t.Fatal("WebTransport Register with nil TLS succeeded against an untrusted relay")
	} else if !strings.Contains(err.Error(), "certificate") {
		t.Fatalf("WebTransport Register with nil TLS: %v, want a certificate error", err)
	}
	l, err := register(trusting(cert))
	if err != nil {
		t.Fatalf("WebTransport Register trusting the certificate: %v", err)
	}
	l.Close()
}

// The Go SDK refuses a relay whose certificate it trusts but which names
// another host.
func TestGoRefusesWrongHost(t *testing.T) {
	ctx, cancel := context.WithTimeout(context.Background(), 20*time.Second)
	defer cancel()
	for _, tc := range []struct {
		name string
		dns  []string
		ips  []net.IP
	}{
		{"dns-only-cert", []string{"localhost"}, nil},
		{"other-ip", nil, []net.IP{net.IPv4(127, 0, 0, 2)}},
		{"other-name", []string{"relay.wrong.example"}, nil},
	} {
		t.Run(tc.name, func(t *testing.T) {
			cert := newTLSCert(t, tc.dns, tc.ips, false, nil)
			recURL, greetings := startGreetingRecorder(t, cert.tls)
			l, err := registerWith(ctx, t, recURL, trusting(cert))
			if err == nil {
				l.Close()
				t.Fatal("Register succeeded against a wrong-host certificate")
			}
			if !strings.Contains(err.Error(), "127.0.0.1") {
				t.Fatalf("Register: %v, want a host mismatch for 127.0.0.1", err)
			}
			if g := greetingWithin(greetings, 500*time.Millisecond); g != "" {
				t.Fatalf("the relay received the greeting %q from a wrong-host connection", g)
			}
		})
	}
}

// Given the relay's CA (not the leaf), Register and Connect verify the
// chain and a session runs.
func TestGoTrustsGivenCA(t *testing.T) {
	ctx, cancel := context.WithTimeout(context.Background(), 20*time.Second)
	defer cancel()
	ca := newTLSCert(t, nil, nil, true, nil)
	leaf := newTLSCert(t, nil, []net.IP{net.IPv4(127, 0, 0, 1)}, false, ca)
	relayURL := startRelayServing(t, leaf.tls)

	bid, cid, brec, crec := pairingPair(t, relayURL)
	l, _, err := pigeon.Register(ctx, &pigeon.RegisterArgs{
		Identity: bid, Relay: relayURL, TLS: trusting(ca),
		Pairing: func(peer string) (*crypto.PairingRecord, error) {
			if peer != cid.InstanceID() {
				return nil, fmt.Errorf("unknown peer %q", peer)
			}
			return brec, nil
		},
	})
	if err != nil {
		t.Fatalf("Register trusting the CA: %v", err)
	}
	defer l.Close()
	accepted := make(chan error, 1)
	go func() {
		s, err := l.Accept(ctx)
		if err == nil {
			s.Close()
		}
		accepted <- err
	}()
	s, err := pigeon.Connect(ctx, &pigeon.ConnectArgs{Record: crec, Identity: cid, Relay: relayURL, TLS: trusting(ca)})
	if err != nil {
		t.Fatalf("Connect trusting the CA: %v", err)
	}
	defer s.Close()
	if err := <-accepted; err != nil {
		t.Fatalf("Accept: %v", err)
	}

	// Another CA is not enough.
	other := newTLSCert(t, nil, nil, true, nil)
	if s, err := pigeon.Connect(ctx, &pigeon.ConnectArgs{Record: crec, Identity: cid, Relay: relayURL, TLS: trusting(other)}); err == nil {
		s.Close()
		t.Fatal("Connect trusting another CA succeeded")
	}
}
