// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"net"
	"net/netip"
	"sync"
)

// TunnelSources maps the local address of each TCP-tunnel UDP socket to
// the TCP peer the tunnel accepted it for (cmd/pigeon/tcptunnel.go).
//
// A tunnelled client reaches the relay's QUIC listener from a socket the
// relay itself opened, so the packet's source is the relay's own address,
// and a per-source limit would count every tunnel peer as one source. The
// QUIC server, given a TunnelSources, counts such a connection against
// the real peer instead.
//
// The relay is the only writer: Register is called from the tunnel with
// the address the TCP accept returned and the socket the relay dialled,
// never with anything a client sent. A client cannot make its connection
// resolve to another address: it would have to send from the tunnel
// socket's own local address, which only a process on the relay's host
// can do, and a connection that does not resolve is counted as its own
// source.
type TunnelSources struct {
	mu sync.Mutex
	m  map[netip.AddrPort]net.Addr
}

// Register records that datagrams from local reach the QUIC listener on
// behalf of real. It returns the function that forgets them, which the
// tunnel calls when the TCP connection ends.
func (t *TunnelSources) Register(local, real net.Addr) (unregister func()) {
	key, ok := addrPortOf(local)
	if t == nil || !ok {
		return func() {}
	}
	t.mu.Lock()
	if t.m == nil {
		t.m = make(map[netip.AddrPort]net.Addr)
	}
	t.m[key] = real
	t.mu.Unlock()
	var once sync.Once
	return func() {
		once.Do(func() {
			t.mu.Lock()
			delete(t.m, key)
			t.mu.Unlock()
		})
	}
}

// Lookup returns the TCP peer behind a connection from addr, and whether
// addr is a tunnel socket.
func (t *TunnelSources) Lookup(addr net.Addr) (net.Addr, bool) {
	if t == nil {
		return nil, false
	}
	key, ok := addrPortOf(addr)
	if !ok {
		return nil, false
	}
	t.mu.Lock()
	defer t.mu.Unlock()
	real, ok := t.m[key]
	return real, ok
}

// resolve is addr, or the TCP peer behind it when addr is a tunnel socket.
func (t *TunnelSources) resolve(addr net.Addr) net.Addr {
	if real, ok := t.Lookup(addr); ok {
		return real
	}
	return addr
}

func addrPortOf(addr net.Addr) (netip.AddrPort, bool) {
	var ap netip.AddrPort
	switch a := addr.(type) {
	case *net.UDPAddr:
		ap = a.AddrPort()
	case *net.TCPAddr:
		ap = a.AddrPort()
	default:
		return netip.AddrPort{}, false
	}
	return netip.AddrPortFrom(ap.Addr().Unmap(), ap.Port()), ap.IsValid()
}
