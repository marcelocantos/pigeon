// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"context"
	"crypto/tls"
	"io"
	"sync"
	"sync/atomic"
	"testing"

	"github.com/quic-go/quic-go"
)

// Oracle for 🎯T97.15 (ProVerif lemma RC1): a relay-auth proof is
// accepted only on the connection it was made on.
//
// Relay X is a relay the attacker runs and that backend B also uses. X
// terminates B's QUIC connection and forwards the bytes of B's primary
// stream, both ways, to honest relay Y over X's own connection to Y. So
// Y's challenge reaches B as if X had issued it, and B's answer reaches
// Y. Without the channel binding in the tag (docs/protocol-v2.md section
// 5.3) Y would register B's instance ID, or park a listen for it, on X's
// connection.

// relayX is the forwarding relay. fromY and fromB count the bytes it
// carried each way, so a refusal can be shown to come after Y's
// challenge and B's answer crossed it.
type relayX struct {
	url   string
	fromY atomic.Int64
	fromB atomic.Int64
	wg    sync.WaitGroup
}

// startRelayX starts relay X on loopback, serving the test relay
// certificate (which B trusts), forwarding every connection to y.
func startRelayX(t *testing.T, y authTestRelay) *relayX {
	t.Helper()
	tlsCfg := &tls.Config{
		Certificates: []tls.Certificate{authTestCert(t)},
		NextProtos:   []string{pigeonALPN},
	}
	ln, err := quic.Listen(listenUDP(t), tlsCfg, &quic.Config{EnableDatagrams: true})
	if err != nil {
		t.Fatalf("relay X: listen: %v", err)
	}
	x := &relayX{url: "https://" + ln.Addr().String()}
	t.Cleanup(func() {
		_ = ln.Close()
		x.wg.Wait()
	})
	go func() {
		for {
			conn, err := ln.Accept(context.Background())
			if err != nil {
				return
			}
			x.wg.Add(1)
			go func() {
				defer x.wg.Done()
				x.forward(conn, y)
			}()
		}
	}()
	return x
}

// countingWriter counts what it passes on.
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
func (x *relayX) forward(fromB *quic.Conn, y authTestRelay) {
	defer fromB.CloseWithError(0, "")
	ctx, cancel := context.WithTimeout(context.Background(), authTestDialTimeout)
	defer cancel()
	streamB, err := fromB.AcceptStream(ctx)
	if err != nil {
		return
	}
	cfg := Config{TLS: authTestClientTLS()}
	var streamY io.ReadWriter
	if y.webTransport {
		sess, st, err := dialRelayWebTransport(ctx, y.url, cfg)
		if err != nil {
			return
		}
		defer sess.CloseWithError(0, "")
		streamY = st
	} else {
		conn, st, err := dialRelayQUIC(ctx, y.url, cfg)
		if err != nil {
			return
		}
		defer conn.CloseWithError(0, "")
		streamY = st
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

// requireExchangeCrossed fails unless Y's challenge frame reached B and
// B's proof frame reached Y through X, so that the refusal being tested
// is Y's verdict on the proof and not a broken forward.
func (x *relayX) requireExchangeCrossed(t *testing.T, what string) {
	t.Helper()
	const frameHeader = 4
	if got := x.fromY.Load(); got < frameHeader+x25519KeySize {
		t.Fatalf("%s: X carried %d bytes from Y, less than Y's challenge", what, got)
	}
	if got := x.fromB.Load(); got < frameHeader+relayAuthProofSize {
		t.Fatalf("%s: X carried %d bytes from B, less than a greeting and proof", what, got)
	}
}

// TestRelayAuthProofBoundToConnection: Y refuses B's register and B's
// listen when they arrive through X, on both of Y's transports; B's own
// register and listen at Y succeed (so the refusal is the binding's).
func TestRelayAuthProofBoundToConnection(t *testing.T) {
	for _, y := range startAuthTestRelays(t, Auth{}) {
		// The two transports share one hub: a fresh B for each.
		b := newAuthTestIdentity(t, "backend-b-"+y.name)
		ctx, cancel := context.WithTimeout(context.Background(), authTestDialTimeout)

		// Register through X: refused, and Y holds nothing for B.
		x := startRelayX(t, y)
		viaX := Config{InstanceID: b.InstanceID(), TLS: authTestClientTLS()}
		if tr, err := dialRegister(ctx, x.url, viaX, b); err == nil {
			_ = tr.Close()
			t.Fatalf("Y over %s registered B's ID from a proof B made on its connection to X", y.name)
		}
		x.requireExchangeCrossed(t, y.name+" register")
		if y.hub.get(b.InstanceID()) != nil {
			t.Fatalf("Y over %s holds B's instance after the relayed register", y.name)
		}

		// B registers at Y itself.
		control, err := tryRegister(t, y, "", b.InstanceID(), b)
		if err != nil {
			t.Fatalf("Y over %s: B's own register: %v", y.name, err)
		}

		// Listen through X: refused.
		x = startRelayX(t, y)
		cred := relayCredential{identity: b}
		if tr, err := dialListen(ctx, x.url, b.InstanceID(), viaX, cred); err == nil {
			_ = tr.Close()
			t.Fatalf("Y over %s parked a listen for B from a proof B made on its connection to X", y.name)
		}
		x.requireExchangeCrossed(t, y.name+" listen")

		// B's own listen at Y is accepted.
		listen, err := tryListen(t, y, "", b.InstanceID(), cred)
		if err != nil {
			t.Fatalf("Y over %s: B's own listen: %v", y.name, err)
		}
		_ = listen.Close()
		_ = control.Close()
		cancel()
	}
}
