// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package main

import (
	"bufio"
	"encoding/binary"
	"errors"
	"io"
	"log/slog"
	"net"
	"sync"
	"time"
)

// TCP datagram tunnel: a fallback for networks that drop or throttle UDP to
// the relay (2026-12-04: a home network blocked QUIC to the relay's address
// for minutes after any large transfer, while TCP to it kept working).
//
// Each accepted TCP connection carries QUIC datagrams, each framed as a
// 2-byte big-endian length followed by the datagram. The relay gives the
// connection its own UDP socket and exchanges the datagrams with its raw
// QUIC listener over it, so every tunnelled client is one ordinary QUIC
// connection to the relay. TLS and pigeon's end-to-end encryption run
// inside, unchanged; the tunnel sees only ciphertext.
//
// Client side, anything that frames a local UDP socket onto a TCP connection
// works (spyder's player has one built in, -pigeon_tcp_relay).

const (
	tunnelMaxDatagram = 65535
	tunnelFrameHeader = 2
	// QUIC's own idle timeout is shorter; this only reaps a TCP peer that
	// went silent without closing.
	tunnelIdleTimeout = 5 * time.Minute
)

// serveDatagramTunnel accepts tunnel connections on ln until it is closed,
// relaying each to the raw QUIC listener at quicAddr. At most maxConns
// connections are served at once; further ones are closed on accept.
func serveDatagramTunnel(ln net.Listener, quicAddr *net.UDPAddr, maxConns int) {
	slots := make(chan struct{}, maxConns)
	for {
		c, err := ln.Accept()
		if err != nil {
			if errors.Is(err, net.ErrClosed) {
				return
			}
			slog.Warn("tcp tunnel: accept failed", "err", err)
			time.Sleep(100 * time.Millisecond)
			continue
		}
		select {
		case slots <- struct{}{}:
			go func() {
				defer func() { <-slots }()
				relayTunnelConn(c, quicAddr)
			}()
		default:
			slog.Warn("tcp tunnel: connection limit reached", "remote", c.RemoteAddr().String())
			c.Close()
		}
	}
}

// relayTunnelConn pumps datagrams between one tunnel connection and the QUIC
// listener until either side fails.
func relayTunnelConn(c net.Conn, quicAddr *net.UDPAddr) {
	defer c.Close()
	uc, err := net.DialUDP("udp", nil, quicAddr)
	if err != nil {
		slog.Warn("tcp tunnel: cannot reach the QUIC listener", "addr", quicAddr.String(), "err", err)
		return
	}
	defer uc.Close()
	remote := c.RemoteAddr().String()
	slog.Info("tcp tunnel: connection open", "remote", remote)

	var once sync.Once
	stop := func() {
		once.Do(func() {
			c.Close()
			uc.Close()
		})
	}

	// QUIC listener → TCP.
	go func() {
		defer stop()
		frame := make([]byte, tunnelFrameHeader+tunnelMaxDatagram)
		for {
			n, err := uc.Read(frame[tunnelFrameHeader:])
			if err != nil {
				return
			}
			binary.BigEndian.PutUint16(frame, uint16(n))
			c.SetWriteDeadline(time.Now().Add(tunnelIdleTimeout))
			if _, err := c.Write(frame[:tunnelFrameHeader+n]); err != nil {
				return
			}
		}
	}()

	// TCP → QUIC listener.
	defer stop()
	r := bufio.NewReaderSize(c, 1<<16)
	buf := make([]byte, tunnelMaxDatagram)
	var hdr [tunnelFrameHeader]byte
	for {
		c.SetReadDeadline(time.Now().Add(tunnelIdleTimeout))
		if _, err := io.ReadFull(r, hdr[:]); err != nil {
			break
		}
		n := int(binary.BigEndian.Uint16(hdr[:]))
		if n == 0 {
			// No QUIC packet is empty. Forwarding it would let a peer
			// keep the slot, and the idle deadline, alive for free.
			slog.Warn("tcp tunnel: zero-length frame", "remote", remote)
			break
		}
		if _, err := io.ReadFull(r, buf[:n]); err != nil {
			break
		}
		if _, err := uc.Write(buf[:n]); err != nil {
			break
		}
	}
	slog.Info("tcp tunnel: connection closed", "remote", remote)
}
