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

	"github.com/marcelocantos/pigeon"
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
)

// Tunnel liveness is keyed on traffic coming back from the QUIC listener,
// which answers only valid packets (🎯T97.7): junk from the TCP peer keeps
// nothing alive. A connection whose listener has not answered within
// tunnelFirstReply is closed, and so is one whose listener has been
// silent for tunnelIdle (QUIC's own keepalives, every 10 s, keep a live
// connection well inside it). Variables so a test can shorten them.
var (
	tunnelFirstReply = 10 * time.Second
	tunnelIdle       = 2 * time.Minute
)

// serveDatagramTunnel accepts tunnel connections on ln until it is closed,
// relaying each to the raw QUIC listener at quicAddr. At most maxConns
// connections are served at once, and at most maxPerSource from one
// source (an IPv4 address or IPv6 /64); further ones are closed on accept.
// Each connection's UDP socket is entered in sources, so the QUIC
// server's own per-source limit counts the TCP peer and not the relay's
// address (🎯T97.16). sources may be nil.
func serveDatagramTunnel(ln net.Listener, quicAddr *net.UDPAddr, sources *pigeon.TunnelSources, maxConns, maxPerSource int) {
	slots := make(chan struct{}, maxConns)
	var mu sync.Mutex
	perSource := make(map[string]int)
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
		src := tunnelSourceKey(c.RemoteAddr())
		mu.Lock()
		full := perSource[src] >= maxPerSource
		if !full {
			perSource[src]++
		}
		mu.Unlock()
		if full {
			slog.Warn("tcp tunnel: source limit reached", "remote", c.RemoteAddr().String())
			c.Close()
			continue
		}
		release := func() {
			mu.Lock()
			if perSource[src]--; perSource[src] <= 0 {
				delete(perSource, src)
			}
			mu.Unlock()
		}
		select {
		case slots <- struct{}{}:
			go func() {
				defer func() { <-slots }()
				defer release()
				relayTunnelConn(c, quicAddr, sources)
			}()
		default:
			release()
			slog.Warn("tcp tunnel: connection limit reached", "remote", c.RemoteAddr().String())
			c.Close()
		}
	}
}

// tunnelSourceKey is the per-source key of a tunnel peer: its IPv4
// address, or the /64 of its IPv6 address.
func tunnelSourceKey(addr net.Addr) string {
	a, ok := addr.(*net.TCPAddr)
	if !ok {
		return addr.String()
	}
	if ip4 := a.IP.To4(); ip4 != nil {
		return ip4.String()
	}
	return a.IP.Mask(net.CIDRMask(64, 128)).String() + "/64"
}

// relayTunnelConn pumps datagrams between one tunnel connection and the QUIC
// listener until either side fails.
func relayTunnelConn(c net.Conn, quicAddr *net.UDPAddr, sources *pigeon.TunnelSources) {
	defer c.Close()
	uc, err := net.DialUDP("udp", nil, quicAddr)
	if err != nil {
		slog.Warn("tcp tunnel: cannot reach the QUIC listener", "addr", quicAddr.String(), "err", err)
		return
	}
	defer uc.Close()
	// Before the first datagram, so the QUIC server never sees this
	// socket as anything but the TCP peer's.
	defer sources.Register(uc.LocalAddr(), c.RemoteAddr())()
	remote := c.RemoteAddr().String()
	slog.Info("tcp tunnel: connection open", "remote", remote)

	var once sync.Once
	stop := func() {
		once.Do(func() {
			c.Close()
			uc.Close()
		})
	}
	// The listener must answer within tunnelFirstReply, and then at
	// least every tunnelIdle; only its replies reset the watchdog.
	watchdog := time.AfterFunc(tunnelFirstReply, func() {
		slog.Info("tcp tunnel: QUIC listener silent, closing", "remote", remote)
		stop()
	})
	defer watchdog.Stop()

	// QUIC listener → TCP.
	go func() {
		defer stop()
		frame := make([]byte, tunnelFrameHeader+tunnelMaxDatagram)
		for {
			n, err := uc.Read(frame[tunnelFrameHeader:])
			if err != nil {
				return
			}
			watchdog.Reset(tunnelIdle)
			binary.BigEndian.PutUint16(frame, uint16(n))
			c.SetWriteDeadline(time.Now().Add(tunnelIdle))
			if _, err := c.Write(frame[:tunnelFrameHeader+n]); err != nil {
				return
			}
		}
	}()

	// TCP → QUIC listener. Reads have no deadline of their own: the
	// watchdog closes the connection.
	defer stop()
	r := bufio.NewReaderSize(c, 1<<16)
	buf := make([]byte, tunnelMaxDatagram)
	var hdr [tunnelFrameHeader]byte
	for {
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
