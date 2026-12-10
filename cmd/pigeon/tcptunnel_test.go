// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package main

import (
	"bytes"
	"encoding/binary"
	"io"
	"net"
	"testing"
	"time"

	"github.com/marcelocantos/pigeon"
)

// A UDP echo socket stands in for the QUIC listener: every datagram framed
// onto the tunnel must come back framed, byte for byte, and two tunnel
// connections must reach the listener from distinct UDP sources.
func TestDatagramTunnelRoundTrip(t *testing.T) {
	echo, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1)})
	if err != nil {
		t.Fatal(err)
	}
	defer echo.Close()
	sources := make(chan string, 16)
	go func() {
		buf := make([]byte, tunnelMaxDatagram)
		for {
			n, from, err := echo.ReadFromUDP(buf)
			if err != nil {
				return
			}
			sources <- from.String()
			echo.WriteToUDP(buf[:n], from)
		}
	}()

	ln, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	defer ln.Close()
	go serveDatagramTunnel(ln, echo.LocalAddr().(*net.UDPAddr), nil, 4, 4)

	roundTrip := func(c net.Conn, payload []byte) {
		t.Helper()
		frame := binary.BigEndian.AppendUint16(nil, uint16(len(payload)))
		if _, err := c.Write(append(frame, payload...)); err != nil {
			t.Fatal(err)
		}
		c.SetReadDeadline(time.Now().Add(5 * time.Second))
		var hdr [tunnelFrameHeader]byte
		if _, err := io.ReadFull(c, hdr[:]); err != nil {
			t.Fatal(err)
		}
		got := make([]byte, binary.BigEndian.Uint16(hdr[:]))
		if _, err := io.ReadFull(c, got); err != nil {
			t.Fatal(err)
		}
		if !bytes.Equal(got, payload) {
			t.Fatalf("echo mismatch: got %d bytes, want %d", len(got), len(payload))
		}
	}

	a, err := net.Dial("tcp", ln.Addr().String())
	if err != nil {
		t.Fatal(err)
	}
	defer a.Close()
	b, err := net.Dial("tcp", ln.Addr().String())
	if err != nil {
		t.Fatal(err)
	}
	defer b.Close()

	big := bytes.Repeat([]byte{0xa5}, 1400) // a full-size QUIC packet
	roundTrip(a, []byte("hello"))
	roundTrip(a, big)
	roundTrip(b, []byte("second connection"))

	srcA1, srcA2, srcB := <-sources, <-sources, <-sources
	if srcA1 != srcA2 {
		t.Fatalf("one tunnel connection used two UDP sources: %s, %s", srcA1, srcA2)
	}
	if srcA1 == srcB {
		t.Fatalf("two tunnel connections shared UDP source %s", srcA1)
	}
}

// A zero-length frame is not a QUIC datagram. The tunnel must drop the
// connection instead of forwarding an empty datagram: otherwise a peer
// that writes 00 00 forever holds a tunnel slot and never reaches the
// QUIC greeting deadline (docs/audit/grok-2026-12.md, L1).
func TestDatagramTunnelClosesOnZeroLengthFrame(t *testing.T) {
	quic, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1)})
	if err != nil {
		t.Fatal(err)
	}
	defer quic.Close()
	forwarded := make(chan int, 16)
	go func() {
		buf := make([]byte, tunnelMaxDatagram)
		for {
			n, _, err := quic.ReadFromUDP(buf)
			if err != nil {
				return
			}
			forwarded <- n
		}
	}()

	ln, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	defer ln.Close()
	go serveDatagramTunnel(ln, quic.LocalAddr().(*net.UDPAddr), nil, 2, 2)

	c, err := net.Dial("tcp", ln.Addr().String())
	if err != nil {
		t.Fatal(err)
	}
	defer c.Close()
	if _, err := c.Write([]byte{0, 0}); err != nil {
		t.Fatal(err)
	}

	c.SetReadDeadline(time.Now().Add(2 * time.Second))
	if _, err := c.Read(make([]byte, 1)); err != io.EOF {
		t.Fatalf("after a zero-length frame the tunnel read gave %v, want the connection closed (EOF)", err)
	}
	select {
	case n := <-forwarded:
		t.Fatalf("the tunnel forwarded a %d-byte datagram for a zero-length frame", n)
	case <-time.After(200 * time.Millisecond):
	}
}

// Liveness is keyed on what the QUIC listener sends back (🎯T97.7): a peer
// that streams non-empty junk the listener never answers is closed after
// tunnelFirstReply, however busy it keeps its side.
func TestDatagramTunnelClosesWithoutListenerReplies(t *testing.T) {
	prevFirst, prevIdle := tunnelFirstReply, tunnelIdle
	tunnelFirstReply, tunnelIdle = 300*time.Millisecond, 300*time.Millisecond
	defer func() { tunnelFirstReply, tunnelIdle = prevFirst, prevIdle }()

	quic, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1)})
	if err != nil {
		t.Fatal(err)
	}
	defer quic.Close()
	go func() { // a listener that reads and never answers
		buf := make([]byte, tunnelMaxDatagram)
		for {
			if _, _, err := quic.ReadFromUDP(buf); err != nil {
				return
			}
		}
	}()
	ln, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	defer ln.Close()
	go serveDatagramTunnel(ln, quic.LocalAddr().(*net.UDPAddr), nil, 2, 2)

	c, err := net.Dial("tcp", ln.Addr().String())
	if err != nil {
		t.Fatal(err)
	}
	defer c.Close()
	closed := make(chan struct{})
	go func() {
		_, _ = io.Copy(io.Discard, c)
		close(closed)
	}()
	junk := binary.BigEndian.AppendUint16(nil, 8)
	junk = append(junk, "junkjunk"...)
	start := time.Now()
	for {
		select {
		case <-closed:
			if d := time.Since(start); d > 2*time.Second {
				t.Fatalf("closed only after %v", d)
			}
			return
		case <-time.After(20 * time.Millisecond):
		}
		if time.Since(start) > 3*time.Second {
			t.Fatal("a peer the listener never answered kept its tunnel connection for 3 s")
		}
		_, _ = c.Write(junk)
	}
}

// One source holds at most maxPerSource tunnel connections.
func TestDatagramTunnelPerSourceLimit(t *testing.T) {
	quic, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1)})
	if err != nil {
		t.Fatal(err)
	}
	defer quic.Close()
	ln, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	defer ln.Close()
	go serveDatagramTunnel(ln, quic.LocalAddr().(*net.UDPAddr), nil, 8, 1)

	first, err := net.Dial("tcp", ln.Addr().String())
	if err != nil {
		t.Fatal(err)
	}
	defer first.Close()
	time.Sleep(100 * time.Millisecond) // the first is accepted and counted
	second, err := net.Dial("tcp", ln.Addr().String())
	if err != nil {
		t.Fatal(err)
	}
	defer second.Close()
	second.SetReadDeadline(time.Now().Add(2 * time.Second))
	if _, err := second.Read(make([]byte, 1)); err != io.EOF {
		t.Fatalf("a second connection from one source: read gave %v, want EOF", err)
	}
}

// The tunnel enters each connection's UDP socket in the relay's source
// map under the TCP peer's address (🎯T97.16), and takes it out when the
// connection ends, so the QUIC server's per-source limit counts the peer.
func TestDatagramTunnelNamesItsPeer(t *testing.T) {
	echo, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1)})
	if err != nil {
		t.Fatal(err)
	}
	defer echo.Close()
	froms := make(chan net.Addr, 4)
	go func() {
		buf := make([]byte, tunnelMaxDatagram)
		for {
			_, from, err := echo.ReadFromUDP(buf)
			if err != nil {
				return
			}
			froms <- from
		}
	}()
	ln, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	defer ln.Close()
	sources := &pigeon.TunnelSources{}
	go serveDatagramTunnel(ln, echo.LocalAddr().(*net.UDPAddr), sources, 4, 4)

	c, err := net.Dial("tcp", ln.Addr().String())
	if err != nil {
		t.Fatal(err)
	}
	defer c.Close()
	if _, err := c.Write(append(binary.BigEndian.AppendUint16(nil, 5), "hello"...)); err != nil {
		t.Fatal(err)
	}
	var from net.Addr
	select {
	case from = <-froms:
	case <-time.After(5 * time.Second):
		t.Fatal("the datagram never reached the listener")
	}
	real, ok := sources.Lookup(from)
	if !ok {
		t.Fatalf("the tunnel socket %v is not in the source map", from)
	}
	if real.String() != c.LocalAddr().String() {
		t.Fatalf("the source map names %v for the TCP peer %v", real, c.LocalAddr())
	}

	c.Close()
	deadline := time.Now().Add(5 * time.Second)
	for {
		if _, ok := sources.Lookup(from); !ok {
			return
		}
		if time.Now().After(deadline) {
			t.Fatal("the source map kept a closed tunnel connection")
		}
		time.Sleep(20 * time.Millisecond)
	}
}
