// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build ignore

// Regression for the 2026-12 review (docs/audit/grok-2026-12.md, L1).
//
// tcptunnel.go is package main, so this file is excluded from the module
// build. The command below copies it beside the tunnel and runs it.
// It fails on the current tunnel: a length of zero is forwarded as an
// empty UDP datagram and the connection stays open.
//
//	dir=$(mktemp -d)
//	cp cmd/pigeon/tcptunnel.go "$dir/"
//	sed '/^\/\/go:build ignore$/d' docs/audit/regression-2026-12/tcptunnel_zerolen_test.go > "$dir/tcptunnel_zerolen_test.go"
//	cd "$dir" && go mod init audit && GOWORK=off go test -count=1 -timeout 30s -run TestAuditTCPTunnelRejectsZeroLength -v .

package main

import (
	"net"
	"sync/atomic"
	"testing"
	"time"
)

// TestAuditTCPTunnelRejectsZeroLength is the behaviour the tunnel should
// have. A 2-byte length of zero is not a QUIC datagram. The tunnel must
// not write it to the listener, and must close the TCP connection so the
// peer cannot refresh the idle deadline forever.
func TestAuditTCPTunnelRejectsZeroLength(t *testing.T) {
	udp, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1)})
	if err != nil {
		t.Fatal(err)
	}
	defer udp.Close()

	var empty, other atomic.Int64
	go func() {
		buf := make([]byte, tunnelMaxDatagram)
		for {
			_ = udp.SetReadDeadline(time.Now().Add(2 * time.Second))
			n, _, err := udp.ReadFromUDP(buf)
			if err != nil {
				return
			}
			if n == 0 {
				empty.Add(1)
			} else {
				other.Add(1)
			}
		}
	}()

	ln, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	defer ln.Close()
	go serveDatagramTunnel(ln, udp.LocalAddr().(*net.UDPAddr), 2)

	c, err := net.Dial("tcp", ln.Addr().String())
	if err != nil {
		t.Fatal(err)
	}
	defer c.Close()

	frame := []byte{0, 0}
	deadline := time.Now().Add(time.Second)
	sent := 0
	for time.Now().Before(deadline) {
		if n, o := empty.Load(), other.Load(); n > 0 || o > 0 {
			t.Fatalf("zero-length frame was forwarded: %d empty and %d other UDP datagram(s) after %d frames", n, o, sent)
		}
		_ = c.SetWriteDeadline(time.Now().Add(200 * time.Millisecond))
		if _, err := c.Write(frame); err != nil {
			time.Sleep(50 * time.Millisecond)
			if n, o := empty.Load(), other.Load(); n != 0 || o != 0 {
				t.Fatalf("tunnel closed only after forwarding %d empty and %d other UDP datagrams", n, o)
			}
			return
		}
		sent++
	}
	t.Fatalf("tunnel stayed open after %d zero-length frames and forwarded %d empty and %d other UDP datagrams", sent, empty.Load(), other.Load())
}
