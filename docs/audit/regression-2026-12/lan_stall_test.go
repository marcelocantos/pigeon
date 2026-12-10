//go:build ignore

// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// A LAN peer that finishes the QUIC handshake, opens one stream and
// sends a length header, then writes nothing, is not bound by the 10s
// context in LANServer.handleConn. That context covers only
// AcceptStream. readMessage then blocks with no deadline, and
// acceptLoop has no connection cap.
//
// From the module root:
//
//	sed '/^\/\/go:build ignore$/d' docs/audit/regression-2026-12/lan_stall_test.go > lan_stall_audit_test.go
//	GOWORK=off go test -count=1 -run TestLANStalledHeaderHoldsConnection -timeout 90s .
//	rm -f lan_stall_audit_test.go
package pigeon

import (
	"context"
	"encoding/binary"
	"io"
	"testing"
	"time"

	"github.com/quic-go/quic-go"

	"github.com/marcelocantos/pigeon/internal/quicdial"
)

// TestLANStalledHeaderHoldsConnection dials several peers that each send
// a 1 MiB length and then stop. handleConn's 10s budget must close them.
// It does not: every dial is accepted, and each connection is still up
// well after that budget. A real client's pending upgrade still
// completes, so the stall does not consume it.
func TestLANStalledHeaderHoldsConnection(t *testing.T) {
	lan, err := NewLANServer("127.0.0.1:0", nil)
	if err != nil {
		t.Fatal(err)
	}
	defer lan.Close()

	challenge := []byte("0123456789abcdef0123456789abcdef")
	verified := make(chan struct{}, 1)
	lan.RegisterPending("client-1", challenge, func(io.ReadWriteCloser, *quic.Conn) {
		verified <- struct{}{}
	})

	tlsConfig, err := lanTLSConfig(lanOffer{CertHash: lan.CertHash()}, nil)
	if err != nil {
		t.Fatal(err)
	}
	qcfg := &quic.Config{
		MaxIdleTimeout:       60 * time.Second,
		KeepAlivePeriod:      10 * time.Second,
		HandshakeIdleTimeout: 10 * time.Second,
	}

	const n = 8
	conns := make([]*quic.Conn, 0, n)
	dialCtx, dialCancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer dialCancel()
	var hdr [4]byte
	binary.BigEndian.PutUint32(hdr[:], uint32(maxMessageSize))
	for i := 0; i < n; i++ {
		conn, err := quicdial.DialAddr(dialCtx, lan.Addr(), tlsConfig, qcfg, false)
		if err != nil {
			t.Fatalf("dial %d: %v (accepted %d, so a cap may exist)", i, err, len(conns))
		}
		st, err := conn.OpenStreamSync(dialCtx)
		if err != nil {
			conn.CloseWithError(1, "")
			t.Fatalf("open stream %d: %v", i, err)
		}
		if _, err := st.Write(hdr[:]); err != nil {
			conn.CloseWithError(1, "")
			t.Fatalf("write length %d: %v", i, err)
		}
		conns = append(conns, conn)
	}
	t.Cleanup(func() {
		for _, c := range conns {
			_ = c.CloseWithError(1, "")
		}
	})

	// The stalled handshakes must not consume the real client's pending entry.
	okCtx, okCancel := context.WithTimeout(context.Background(), 5*time.Second)
	defer okCancel()
	tr, _, err := dialLAN(okCtx, lanOffer{
		Addr:      lan.Addr(),
		Challenge: challenge,
		CertHash:  lan.CertHash(),
	}, "client-1", nil)
	if err != nil {
		t.Fatalf("real client after %d stalled peers: %v", n, err)
	}
	defer tr.Close()
	select {
	case <-verified:
	case <-okCtx.Done():
		t.Fatal("LAN server did not verify the real client")
	}

	// handleConn's context is 10s and starts before AcceptStream. Past
	// that, a budget that covered readMessage would have closed these.
	time.Sleep(12 * time.Second)
	alive := 0
	for _, c := range conns {
		if c.Context().Err() == nil {
			alive++
		}
	}
	if alive == 0 {
		t.Fatal("every stalled connection closed inside 12s; the 10s budget does cover the verify read")
	}
	t.Fatalf("%d/%d stalled LAN connections still open 12s after a %d-byte length header; acceptLoop has no cap and readMessage has no deadline", alive, n, maxMessageSize)
}
