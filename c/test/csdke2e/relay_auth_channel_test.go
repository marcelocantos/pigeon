// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build csdke2e

package csdke2e

import (
	"context"
	"crypto/tls"
	"io"
	"net"
	"sync"
	"sync/atomic"
	"testing"
	"time"

	"github.com/quic-go/quic-go"
)

// 🎯T97.15 (ProVerif lemma RC1) for the C SDK: a relay-auth proof the C
// core makes is accepted only on the connection it was made on.
//
// Relay X is a relay the attacker runs and that the C backend B also
// uses. X terminates B's QUIC connection and forwards the bytes of B's
// primary stream, both ways, to honest relay Y over X's own connection.
// Y's challenge reaches B as if X had issued it and B's answer reaches
// Y. Without the TLS exporter in the tag, Y would register B's ID, or
// park a listen for it, on X's connection.

type cRelayX struct {
	host, port string
	fromY      atomic.Int64
	fromB      atomic.Int64
	wg         sync.WaitGroup
}

// startCRelayX serves the shared test relay certificate (which the C
// dials trust) on loopback and forwards every connection to y.
func startCRelayX(t *testing.T, y *relayFixture) *cRelayX {
	t.Helper()
	cert, _ := testRelayCert(t)
	udp, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1)})
	if err != nil {
		t.Fatalf("relay X: listen udp: %v", err)
	}
	ln, err := quic.Listen(udp, &tls.Config{
		Certificates: []tls.Certificate{cert},
		NextProtos:   []string{"pigeon"},
	}, &quic.Config{EnableDatagrams: true})
	if err != nil {
		t.Fatalf("relay X: listen: %v", err)
	}
	host, port, _ := net.SplitHostPort(ln.Addr().String())
	x := &cRelayX{host: host, port: port}
	t.Cleanup(func() {
		_ = ln.Close()
		x.wg.Wait()
		_ = udp.Close()
	})
	upstream := clientTLS(t)
	upstream.NextProtos = []string{"pigeon"}
	go func() {
		for {
			conn, err := ln.Accept(context.Background())
			if err != nil {
				return
			}
			x.wg.Add(1)
			go func() {
				defer x.wg.Done()
				x.forward(conn, net.JoinHostPort(y.host, y.port), upstream)
			}()
		}
	}()
	return x
}

type countingWriter struct {
	w io.Writer
	n *atomic.Int64
}

func (c countingWriter) Write(p []byte) (int, error) {
	n, err := c.w.Write(p)
	c.n.Add(int64(n))
	return n, err
}

// forward carries one connection from B to Y until either side ends.
func (x *cRelayX) forward(fromB *quic.Conn, yAddr string, upstream *tls.Config) {
	defer fromB.CloseWithError(0, "")
	ctx, cancel := context.WithTimeout(context.Background(), 5*time.Second)
	defer cancel()
	streamB, err := fromB.AcceptStream(ctx)
	if err != nil {
		return
	}
	toY, err := quic.DialAddr(ctx, yAddr, upstream, &quic.Config{EnableDatagrams: true})
	if err != nil {
		return
	}
	defer toY.CloseWithError(0, "")
	streamY, err := toY.OpenStream()
	if err != nil {
		return
	}
	done := make(chan struct{}, 2)
	go func() {
		_, _ = io.Copy(countingWriter{streamY, &x.fromB}, streamB)
		done <- struct{}{}
	}()
	go func() {
		_, _ = io.Copy(countingWriter{streamB, &x.fromY}, streamY)
		done <- struct{}{}
	}()
	<-done
}

// requireExchangeCrossed fails unless Y's 32-byte challenge reached B and
// B's 64-byte proof reached Y through X (each with its 4-byte frame
// header), so the refusal is Y's verdict on the proof.
func (x *cRelayX) requireExchangeCrossed(t *testing.T, what string) {
	t.Helper()
	if got := x.fromY.Load(); got < 4+32 {
		t.Fatalf("%s: X carried %d bytes from Y, less than Y's challenge", what, got)
	}
	if got := x.fromB.Load(); got < 4+64 {
		t.Fatalf("%s: X carried %d bytes from B, less than a greeting and proof", what, got)
	}
}

// TestCSDKRelayAuthProofBoundToConnection: Y refuses the C backend's
// register and listen when they come through X; the same register and
// listen made directly at Y succeed.
func TestCSDKRelayAuthProofBoundToConnection(t *testing.T) {
	y := startRelay(t)
	defer y.stop()
	b, err := newBackendIdentity(t.TempDir() + "/b.json")
	if err != nil {
		t.Fatalf("identity: %v", err)
	}
	id := b.InstanceID()

	x := startCRelayX(t, y)
	if err := dialCProof(x.host, x.port, roleRegister, id); err == nil {
		t.Fatal("Y registered B's ID from a proof the C core made on its connection to X")
	}
	x.requireExchangeCrossed(t, "register")

	// B registers at Y itself (Y holds nothing for B from the relayed
	// attempt, or this would be refused as a duplicate).
	refuse := func(string) (*PairingRecord, bool) { return nil, false }
	l, err := registerBackend(y.host, y.port, id, nil, refuse)
	if err != nil {
		t.Fatalf("B's own register at Y: %v", err)
	}
	defer l.Close()

	x = startCRelayX(t, y)
	if err := dialCProof(x.host, x.port, roleListen, id); err == nil {
		t.Fatal("Y parked a listen for B from a proof the C core made on its connection to X")
	}
	x.requireExchangeCrossed(t, "listen")

	if err := dialCProof(y.host, y.port, roleListen, id); err != nil {
		t.Fatalf("B's own listen at Y: %v", err)
	}
}
