// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pairing_test

import (
	"context"
	"crypto/tls"
	"crypto/x509"
	"fmt"
	"net"
	"os"
	"strings"
	"testing"
	"time"

	"github.com/marcelocantos/pigeon"
	"github.com/marcelocantos/pigeon/crypto"
	"github.com/marcelocantos/pigeon/pairing"
)

// TestPairingArgsTLSThreadedToRegister (🎯T60.7 / ENT-007) asserts that
// pairing.Args.TLS with verification enabled and a custom RootCAs is what
// pigeon.Register uses: an empty pool fails closed; a pool containing the
// relay cert succeeds.
func TestPairingArgsTLSThreadedToRegister(t *testing.T) {
	t.Parallel()

	relayURL, relayCert := startTestRelayWithCert(t)
	tmp := t.TempDir()
	bid, err := crypto.NewFileIdentity(tmp + "/acceptor-id.json")
	if err != nil {
		t.Fatalf("acceptor identity: %v", err)
	}

	trustedPool := x509.NewCertPool()
	trustedPool.AddCert(relayCert)

	ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()

	untrustedTLS := &tls.Config{
		RootCAs:            x509.NewCertPool(),
		InsecureSkipVerify: false,
	}
	pairer, err := pairing.Register(ctx, &pairing.Args{
		Relay:    relayURL,
		Identity: bid,
		TLS:      untrustedTLS,
	})
	if err != nil {
		t.Fatalf("pairing.Register: %v", err)
	}
	defer pairer.Close()

	_, err = pairer.Accept(ctx)
	if err == nil {
		t.Fatal("Accept: expected TLS verify failure with empty RootCAs, got nil")
	}
	if !strings.Contains(err.Error(), "tls") && !strings.Contains(err.Error(), "certificate") {
		t.Fatalf("Accept: want TLS/cert error, got: %v", err)
	}

	pairer2, err := pairing.Register(ctx, &pairing.Args{
		Relay:    relayURL,
		Identity: bid,
		TLS: &tls.Config{
			RootCAs:            trustedPool,
			InsecureSkipVerify: false,
		},
	})
	if err != nil {
		t.Fatalf("pairing.Register (trusted): %v", err)
	}
	defer pairer2.Close()

	cer, err := pairer2.Accept(ctx)
	if err != nil {
		t.Fatalf("Accept with pinned relay CA: %v", err)
	}
	defer cer.Close()
	if cer.Token == "" {
		t.Fatal("Accept: expected non-empty rendezvous token")
	}
}

// TestPairingInitiateArgsTLSThreadedToConnect mirrors the acceptor test on
// the initiator's rendezvous dial.
func TestPairingInitiateArgsTLSThreadedToConnect(t *testing.T) {
	t.Parallel()

	relayURL, relayCert := startTestRelayWithCert(t)
	trustedPool := x509.NewCertPool()
	trustedPool.AddCert(relayCert)

	tmp := t.TempDir()
	bid, err := crypto.NewFileIdentity(tmp + "/acceptor-id.json")
	if err != nil {
		t.Fatalf("acceptor identity: %v", err)
	}
	cid, err := crypto.NewFileIdentity(tmp + "/initiator-id.json")
	if err != nil {
		t.Fatalf("initiator identity: %v", err)
	}

	ctx, cancel := context.WithTimeout(context.Background(), 15*time.Second)
	defer cancel()

	skipTLS := &tls.Config{InsecureSkipVerify: true}
	pairer, err := pairing.Register(ctx, &pairing.Args{
		Relay:    relayURL,
		Identity: bid,
		TLS:      skipTLS,
	})
	if err != nil {
		t.Fatalf("pairing.Register: %v", err)
	}
	defer pairer.Close()

	tokenCh := make(chan string, 1)
	holdAcceptor := make(chan struct{})
	go func() {
		cer, err := pairer.Accept(ctx)
		if err != nil {
			t.Errorf("acceptor Accept: %v", err)
			return
		}
		defer cer.Close()
		tokenCh <- cer.Token
		<-holdAcceptor
	}()
	defer close(holdAcceptor)

	var token string
	select {
	case token = <-tokenCh:
	case <-time.After(5 * time.Second):
		t.Fatal("timed out waiting for acceptor token")
	}

	_, err = pairing.Initiate(ctx, &pairing.InitiateArgs{
		Rendezvous: token,
		Identity:   cid,
		TLS: &tls.Config{
			RootCAs:            x509.NewCertPool(),
			InsecureSkipVerify: false,
		},
	})
	if err == nil {
		t.Fatal("Initiate: expected TLS verify failure with empty RootCAs")
	}

	icer, err := pairing.Initiate(ctx, &pairing.InitiateArgs{
		Rendezvous: token,
		Identity:   cid,
		TLS: &tls.Config{
			RootCAs:            trustedPool,
			InsecureSkipVerify: false,
		},
	})
	if err != nil {
		t.Fatalf("Initiate with pinned relay CA: %v", err)
	}
	defer icer.Close()
}

// TestPairingGoNoHardcodedInsecureSkipVerify is the ENT-007 ratchet: pairing
// must not hardcode skip-verify; nil TLS defers to pigeon.Register/Connect.
func TestPairingGoNoHardcodedInsecureSkipVerify(t *testing.T) {
	t.Parallel()
	data, err := os.ReadFile("pairing.go")
	if err != nil {
		t.Fatalf("read pairing.go: %v", err)
	}
	if strings.Contains(string(data), "InsecureSkipVerify: true") {
		t.Fatal("pairing.go must not contain a literal InsecureSkipVerify: true")
	}
}

func startTestRelayWithCert(t *testing.T) (relayURL string, leaf *x509.Certificate) {
	t.Helper()
	cert := selfSignedCert(t)
	leaf, err := x509.ParseCertificate(cert.Certificate[0])
	if err != nil {
		t.Fatalf("parse leaf cert: %v", err)
	}
	relayURL = startTestRelayFromCert(t, cert)
	return relayURL, leaf
}

func startTestRelayFromCert(t *testing.T, cert tls.Certificate) string {
	t.Helper()
	tlsCfg := &tls.Config{Certificates: []tls.Certificate{cert}}

	wtSrv, err := pigeon.NewWebTransportServer("127.0.0.1:0", tlsCfg, pigeon.Auth{})
	if err != nil {
		t.Fatalf("wt server: %v", err)
	}
	udpAddr, _ := net.ResolveUDPAddr("udp", "127.0.0.1:0")
	udpConn, err := net.ListenUDP("udp", udpAddr)
	if err != nil {
		t.Fatalf("listen udp: %v", err)
	}
	port := udpConn.LocalAddr().(*net.UDPAddr).Port
	qSrv := pigeon.NewQUICServer(fmt.Sprintf("127.0.0.1:%d", port), tlsCfg, pigeon.Auth{}, wtSrv.Hub())
	go qSrv.ServeWithTLS(udpConn, tlsCfg)
	t.Cleanup(func() {
		_ = qSrv.Close()
		_ = wtSrv.Close()
	})
	time.Sleep(150 * time.Millisecond)
	return fmt.Sprintf("https://127.0.0.1:%d", port)
}
