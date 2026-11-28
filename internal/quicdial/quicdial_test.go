// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package quicdial

import (
	"context"
	"crypto/ecdsa"
	"crypto/elliptic"
	"crypto/rand"
	"crypto/tls"
	"crypto/x509"
	"math/big"
	"net"
	"testing"
	"time"

	"github.com/quic-go/quic-go"
)

const alpn = "quicdial-test"

func startServer(t *testing.T) string {
	t.Helper()
	key, err := ecdsa.GenerateKey(elliptic.P256(), rand.Reader)
	if err != nil {
		t.Fatal(err)
	}
	tmpl := &x509.Certificate{
		SerialNumber: big.NewInt(1),
		IPAddresses:  []net.IP{net.IPv4(127, 0, 0, 1)},
		NotBefore:    time.Now().Add(-time.Hour),
		NotAfter:     time.Now().Add(time.Hour),
	}
	der, err := x509.CreateCertificate(rand.Reader, tmpl, tmpl, &key.PublicKey, key)
	if err != nil {
		t.Fatal(err)
	}
	ln, err := quic.ListenAddr("127.0.0.1:0", &tls.Config{
		Certificates: []tls.Certificate{{Certificate: [][]byte{der}, PrivateKey: key}},
		NextProtos:   []string{alpn},
	}, nil)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { _ = ln.Close() })
	go func() {
		for {
			c, err := ln.Accept(context.Background())
			if err != nil {
				return
			}
			_ = c
		}
	}()
	return ln.Addr().String()
}

var clientTLS = &tls.Config{InsecureSkipVerify: true, NextProtos: []string{alpn}}

// A dial to a loopback server binds its socket to the loopback address.
func TestLoopbackDialBindsLoopback(t *testing.T) {
	addr := startServer(t)
	for _, early := range []bool{false, true} {
		ctx, cancel := context.WithTimeout(context.Background(), 5*time.Second)
		conn, err := DialAddr(ctx, addr, clientTLS, nil, early)
		cancel()
		if err != nil {
			t.Fatalf("early=%v: dial: %v", early, err)
		}
		local := conn.LocalAddr().(*net.UDPAddr)
		if !local.IP.IsLoopback() {
			t.Fatalf("early=%v: local address %v, want a loopback bind", early, local)
		}
		_ = conn.CloseWithError(0, "")
	}
}

// overlappingPair finds a wildcard UDP socket, bound as quic.DialAddr
// binds, and a 127.0.0.1 socket that the kernel gave the same ephemeral
// port. It returns nil, nil if none turns up.
func overlappingPair(t *testing.T) (wild, loop *net.UDPConn) {
	t.Helper()
	const attempts = 4000
	loops := map[int]*net.UDPConn{}
	wilds := map[int]*net.UDPConn{}
	defer func() {
		for _, c := range loops {
			if c != loop {
				_ = c.Close()
			}
		}
		for _, c := range wilds {
			if c != wild {
				_ = c.Close()
			}
		}
	}()
	for i := 0; i < attempts; i++ {
		l, err := net.ListenUDP("udp4", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1)})
		if err != nil {
			t.Fatal(err)
		}
		lp := l.LocalAddr().(*net.UDPAddr).Port
		if w, ok := wilds[lp]; ok {
			wild, loop = w, l
			return wild, loop
		}
		loops[lp] = l
		// Exactly quic.DialAddr's bind: on a dual-stack host this is an
		// IPv6 [::] socket, whose port space the kernel keeps apart from
		// IPv4 127.0.0.1 sockets.
		w, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4zero})
		if err != nil {
			t.Fatal(err)
		}
		wp := w.LocalAddr().(*net.UDPAddr).Port
		if l, ok := loops[wp]; ok {
			wild, loop = w, l
			return wild, loop
		}
		wilds[wp] = w
	}
	return nil, nil
}

// The mechanism behind the dial stalls (🎯T73.13): when a wildcard socket
// and a 127.0.0.1 socket share a port, replies to 127.0.0.1:<port> reach
// the 127.0.0.1 socket. A dial from the wildcard socket (quic.DialAddr's
// bind) therefore hears nothing, and a dial from the 127.0.0.1 socket
// (this package's bind) completes. Skipped where the kernel never gives
// the two families one port.
func TestLoopbackBindWinsOverWildcardOnTheSamePort(t *testing.T) {
	addr := startServer(t)
	raddr, err := net.ResolveUDPAddr("udp", addr)
	if err != nil {
		t.Fatal(err)
	}
	wild, loop := overlappingPair(t)
	if wild == nil {
		t.Skip("the kernel never gave a wildcard and a loopback socket one port")
	}
	defer wild.Close()
	defer loop.Close()

	ctx, cancel := context.WithTimeout(context.Background(), 2*time.Second)
	conn, err := quic.Dial(ctx, wild, raddr, clientTLS, nil)
	cancel()
	if err == nil {
		_ = conn.CloseWithError(0, "")
		t.Fatal("the wildcard dial completed although a loopback socket holds its port: the mechanism is not what this test says")
	}

	ctx, cancel = context.WithTimeout(context.Background(), 5*time.Second)
	defer cancel()
	conn, err = quic.Dial(ctx, loop, raddr, clientTLS, nil)
	if err != nil {
		t.Fatalf("the loopback-bound dial lost its replies to the wildcard socket: %v", err)
	}
	_ = conn.CloseWithError(0, "")
}
