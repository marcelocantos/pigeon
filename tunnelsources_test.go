// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"context"
	"crypto/tls"
	"net"
	"testing"
	"time"

	"github.com/quic-go/quic-go"
)

// TestSourceLimitCountsTunnelPeers (🎯T97.16): connections that reach the
// QUIC listener from a TCP-tunnel socket are counted against the TCP
// peer behind the socket, so one peer at its ceiling does not take the
// slots of another. The tunnel's sockets are all the relay's own address
// (here 127.0.0.1 with different ports), which without the mapping is
// one source.
func TestSourceLimitCountsTunnelPeers(t *testing.T) {
	const perSource = 2
	tlsCfg := &tls.Config{Certificates: []tls.Certificate{authTestCert(t)}}
	wtConn := listenUDP(t)
	wtSrv, err := NewWebTransportServer(wtConn.LocalAddr().String(), tlsCfg, Auth{})
	if err != nil {
		t.Fatal(err)
	}
	wtSrv.SetLimits(RelayLimits{MaxPerSource: perSource, GreetingTimeout: time.Minute})
	go func() { _ = wtSrv.Serve(wtConn) }()
	qConn := listenUDP(t)
	qSrv := NewQUICServer(qConn.LocalAddr().String(), tlsCfg, Auth{}, wtSrv.Hub())
	tunnel := &TunnelSources{}
	qSrv.Tunnel = tunnel
	go func() { _ = qSrv.ServeWithTLS(qConn, tlsCfg) }()
	t.Cleanup(func() {
		_ = qSrv.Close()
		_ = wtSrv.Close()
	})
	hub := wtSrv.Hub()

	peerA := &net.TCPAddr{IP: net.IPv4(203, 0, 113, 1), Port: 40001}
	peerB := &net.TCPAddr{IP: net.IPv4(203, 0, 113, 2), Port: 40002}

	// dial opens a QUIC connection to the relay from a fresh UDP socket
	// that the tunnel has registered for peer, and says whether the relay
	// kept it.
	var conns []*quic.Conn
	t.Cleanup(func() {
		for _, c := range conns {
			_ = c.CloseWithError(0, "")
		}
	})
	dial := func(peer net.Addr) (kept bool) {
		t.Helper()
		sock := listenUDP(t)
		t.Cleanup(func() { sock.Close() })
		defer tunnel.Register(sock.LocalAddr(), peer)()
		ctx, cancel := context.WithTimeout(context.Background(), authTestDialTimeout)
		defer cancel()
		tr := &quic.Transport{Conn: sock}
		conn, err := tr.Dial(ctx, qConn.LocalAddr(), quicTLSConfig(Config{TLS: authTestClientTLS()}), relayQUICConfig)
		if err != nil {
			t.Fatalf("dial for %v: %v", peer, err)
		}
		conns = append(conns, conn)
		// A kept connection holds its source slot while it sends no
		// greeting; a refused one is closed by the relay at once.
		select {
		case <-conn.Context().Done():
			return false
		case <-time.After(300 * time.Millisecond):
			return true
		}
	}

	for i := 0; i < perSource; i++ {
		if !dial(peerA) {
			t.Fatalf("peer A connection %d was refused below its ceiling", i+1)
		}
	}
	if sourceCount(hub, "203.0.113.1") != perSource {
		t.Fatalf("peer A holds %d slots under its own address, want %d (127.0.0.1 holds %d)",
			sourceCount(hub, "203.0.113.1"), perSource, sourceCount(hub, "127.0.0.1"))
	}
	if dial(peerA) {
		t.Fatal("peer A got a connection beyond its ceiling")
	}
	if !dial(peerB) {
		t.Fatal("peer B was refused because peer A is at its ceiling")
	}
	if n := sourceCount(hub, "203.0.113.2"); n != 1 {
		t.Fatalf("peer B holds %d slots under its own address, want 1", n)
	}
	if n := sourceCount(hub, "127.0.0.1"); n != 0 {
		t.Fatalf("%d slots counted against the relay's own address", n)
	}
}

// A socket that is not a registered tunnel socket is its own source, and a
// forgotten one stops resolving.
func TestTunnelSourcesLookup(t *testing.T) {
	ts := &TunnelSources{}
	local := &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1), Port: 5000}
	peer := &net.TCPAddr{IP: net.IPv4(198, 51, 100, 7), Port: 6000}
	forget := ts.Register(local, peer)
	if got, ok := ts.Lookup(&net.UDPAddr{IP: net.IPv4(127, 0, 0, 1), Port: 5000}); !ok || got != net.Addr(peer) {
		t.Fatalf("Lookup of a registered socket = %v, %v", got, ok)
	}
	if _, ok := ts.Lookup(&net.UDPAddr{IP: net.IPv4(127, 0, 0, 1), Port: 5001}); ok {
		t.Fatal("another port of the same host resolved")
	}
	if _, ok := ts.Lookup(&net.UDPAddr{IP: net.IPv4(198, 51, 100, 7), Port: 5000}); ok {
		t.Fatal("a direct client resolved")
	}
	forget()
	forget()
	if _, ok := ts.Lookup(local); ok {
		t.Fatal("a forgotten socket still resolves")
	}
	var none *TunnelSources
	if got := none.resolve(local); got != net.Addr(local) {
		t.Fatalf("nil TunnelSources changed an address: %v", got)
	}
}
