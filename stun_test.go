// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"bytes"
	"context"
	"io"
	"net"
	"testing"
	"time"
)

func TestStunBindingXORMapped(t *testing.T) {
	srv, err := NewStunServer("127.0.0.1:0")
	if err != nil {
		t.Fatalf("NewStunServer: %v", err)
	}
	defer srv.Close()

	conn, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1), Port: 0})
	if err != nil {
		t.Fatalf("listen: %v", err)
	}
	defer conn.Close()

	ctx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
	defer cancel()
	mapped, err := StunBinding(ctx, conn, srv.Addr())
	if err != nil {
		t.Fatalf("StunBinding: %v", err)
	}
	want := conn.LocalAddr().String()
	if mapped != want {
		t.Fatalf("mapped %q want %q", mapped, want)
	}
}

func TestStunBindingTimeout(t *testing.T) {
	conn, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1), Port: 0})
	if err != nil {
		t.Fatalf("listen: %v", err)
	}
	defer conn.Close()

	ctx, cancel := context.WithTimeout(context.Background(), 200*time.Millisecond)
	defer cancel()
	_, err = StunBinding(ctx, conn, "127.0.0.1:1")
	if err == nil {
		t.Fatal("expected timeout")
	}
}

func TestGatherCandidatesHostAndSrflx(t *testing.T) {
	srv, err := NewStunServer("127.0.0.1:0")
	if err != nil {
		t.Fatalf("NewStunServer: %v", err)
	}
	defer srv.Close()

	conn, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1), Port: 0})
	if err != nil {
		t.Fatalf("listen: %v", err)
	}
	defer conn.Close()

	ctx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
	defer cancel()
	cands, err := GatherCandidates(ctx, conn, srv.Addr())
	if err != nil {
		t.Fatalf("GatherCandidates: %v", err)
	}
	if !hasKind(cands, CandHost) {
		t.Fatalf("missing host: %+v", cands)
	}
	if !hasKind(cands, CandSrflx) {
		t.Fatalf("missing srflx: %+v", cands)
	}
	sorted := sortCandidates(cands)
	if sorted[0].Kind != CandHost {
		t.Fatalf("host should outrank srflx: %+v", sorted)
	}
}

func TestAcceptLoopCandidatesClosedWhenNotSTUN(t *testing.T) {
	acc := &scriptedAcceptor{next: make(chan io.ReadWriteCloser, 1)}
	s := testSession(t)
	s.transport = &transport{acceptor: acc}
	go s.acceptLoop()

	payload := EncodeStreamHeader(candidatesControlStreamName)
	rc := &framedRWC{r: bytes.NewReader(frameMessage(payload))}
	acc.next <- rc
	deadline := time.Now().Add(time.Second)
	for time.Now().Before(deadline) && rc.closes.Load() == 0 {
		time.Sleep(time.Millisecond)
	}
	if rc.closes.Load() != 1 {
		t.Fatal("candidates stream was not closed on non-STUN session")
	}
	if s.bufferedStreamCount() != 0 {
		t.Fatal("candidates stream was parked as an application name")
	}
}
