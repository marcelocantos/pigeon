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
	go serveDatagramTunnel(ln, echo.LocalAddr().(*net.UDPAddr), 4)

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
