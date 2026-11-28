// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Package quicdial dials QUIC like quic.DialAddr, with one difference
// for a loopback destination: the local UDP socket is bound to the
// loopback address instead of the wildcard.
//
// Why: quic.DialAddr binds "udp" 0.0.0.0:0, which on a dual-stack host is
// an IPv6 [::] socket. The kernel keeps IPv6 and IPv4 port spaces apart,
// so it may give that socket an ephemeral port that a socket bound to
// IPv4 127.0.0.1 already holds (seen often on macOS under test load). The dial's packets leave from
// 127.0.0.1:<port>, so the relay replies to 127.0.0.1:<port>, and the
// kernel delivers those replies to the more specific 127.0.0.1 socket,
// not to the dialer. The dial then stalls until its handshake timeout
// ("no recent network activity") or its context ends. A socket bound to
// 127.0.0.1 itself is never given a port another 127.0.0.1 socket holds,
// and it wins over any wildcard socket on that port. A non-loopback
// destination keeps the wildcard bind, which QUIC connection migration
// relies on.
package quicdial

import (
	"context"
	"crypto/tls"
	"net"

	"github.com/quic-go/quic-go"
)

// DialAddr dials addr ("host:port"). early selects quic.DialAddrEarly
// semantics (0-RTT), as HTTP/3 and WebTransport dialers use.
func DialAddr(ctx context.Context, addr string, tlsConf *tls.Config, conf *quic.Config, early bool) (*quic.Conn, error) {
	udpAddr, err := net.ResolveUDPAddr("udp", addr)
	if err != nil {
		return nil, err
	}
	if !udpAddr.IP.IsLoopback() {
		if early {
			return quic.DialAddrEarly(ctx, addr, tlsConf, conf)
		}
		return quic.DialAddr(ctx, addr, tlsConf, conf)
	}
	host, _, err := net.SplitHostPort(addr)
	if err != nil {
		return nil, err
	}
	pc, err := net.ListenUDP("udp", &net.UDPAddr{IP: udpAddr.IP})
	if err != nil {
		return nil, err
	}
	// quic.DialAddr takes the server name from addr's host; quic.Dial
	// only sees the resolved address, so carry the host over.
	tlsConf = tlsConf.Clone()
	if tlsConf.ServerName == "" {
		tlsConf.ServerName = host
	}
	var conn *quic.Conn
	if early {
		conn, err = quic.DialEarly(ctx, pc, udpAddr, tlsConf, conf)
	} else {
		conn, err = quic.Dial(ctx, pc, udpAddr, tlsConf, conf)
	}
	if err != nil {
		_ = pc.Close()
		return nil, err
	}
	// quic.Dial does not own pc: close it when the connection ends.
	context.AfterFunc(conn.Context(), func() { _ = pc.Close() })
	return conn, nil
}
