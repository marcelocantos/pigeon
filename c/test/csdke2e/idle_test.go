// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build csdke2e

package csdke2e

import (
	"net"
	"strconv"
	"sync"
	"sync/atomic"
	"testing"
	"time"
)

// 🎯T97.13: the C transport sets a local QUIC idle timeout, so a peer or
// relay that goes silent after the handshake ends a blocked read within
// that time instead of holding the connection for ever
// (docs/protocol-v2.md section 14).

// blackholeProxy forwards UDP between one client and the relay until
// silence() is called, then drops every packet in both directions: the
// relay is up but the client hears nothing.
type blackholeProxy struct {
	conn   *net.UDPConn
	up     *net.UDPConn
	client atomic.Pointer[net.UDPAddr]
	silent atomic.Bool
	wg     sync.WaitGroup
}

func startBlackholeProxy(t *testing.T, relayHost, relayPort string) *blackholeProxy {
	t.Helper()
	relay, err := net.ResolveUDPAddr("udp", net.JoinHostPort(relayHost, relayPort))
	if err != nil {
		t.Fatalf("resolve relay: %v", err)
	}
	conn, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.ParseIP("127.0.0.1")})
	if err != nil {
		t.Fatalf("listen: %v", err)
	}
	up, err := net.DialUDP("udp", nil, relay)
	if err != nil {
		t.Fatalf("dial relay: %v", err)
	}
	p := &blackholeProxy{conn: conn, up: up}
	p.wg.Add(2)
	go func() { // client -> relay
		defer p.wg.Done()
		buf := make([]byte, 65536)
		for {
			n, from, err := conn.ReadFromUDP(buf)
			if err != nil {
				return
			}
			p.client.Store(from)
			if !p.silent.Load() {
				_, _ = up.Write(buf[:n])
			}
		}
	}()
	go func() { // relay -> client
		defer p.wg.Done()
		buf := make([]byte, 65536)
		for {
			n, err := up.Read(buf)
			if err != nil {
				return
			}
			if c := p.client.Load(); c != nil && !p.silent.Load() {
				_, _ = conn.WriteToUDP(buf[:n], c)
			}
		}
	}()
	return p
}

func (p *blackholeProxy) port() string {
	return strconv.Itoa(p.conn.LocalAddr().(*net.UDPAddr).Port)
}

func (p *blackholeProxy) silence() { p.silent.Store(true) }

func (p *blackholeProxy) stop() {
	_ = p.conn.Close()
	_ = p.up.Close()
	p.wg.Wait()
}

// idleBound is how long the test lets a read block waiting for the idle
// timeout before it gives up and reports that nothing ended it.
const idleBound = 20 * time.Second

func TestCTransportIdleTimeoutDropsSilentPeer(t *testing.T) {
	const idle = 1500 * time.Millisecond
	relay := startRelay(t)
	defer relay.stop()
	proxy := startBlackholeProxy(t, relay.host, relay.port)
	defer proxy.stop()

	tr, err := openIdleTransport("127.0.0.1", proxy.port(), idle)
	if err != nil {
		t.Fatalf("dial through the proxy: %v", err)
	}
	defer tr.close()
	if got := tr.advertised(); got != idle {
		t.Fatalf("advertised idle timeout = %v, want %v", got, idle)
	}

	proxy.silence()
	rv, took := tr.read(idleBound)
	if rv == transportResultTimeout {
		t.Fatalf("a silent peer held the read for the whole %v bound: no idle timeout ended the connection", idleBound)
	}
	if rv != -1 {
		t.Fatalf("read returned %d, want -1 (the connection ended)", rv)
	}
	if took < idle-500*time.Millisecond || took > 8*time.Second {
		t.Fatalf("the read ended after %v, want about the idle timeout %v", took, idle)
	}
}

// The default is 60 s, the Go relay's value; a healthy idle connection
// (the relay's keep-alives) is not dropped by a shorter wait.
func TestCTransportIdleTimeoutDefault(t *testing.T) {
	relay := startRelay(t)
	defer relay.stop()
	tr, err := openIdleTransport(relay.host, relay.port, 0)
	if err != nil {
		t.Fatalf("dial: %v", err)
	}
	defer tr.close()
	if got := tr.advertised(); got != 60*time.Second {
		t.Fatalf("default idle timeout = %v, want 60s", got)
	}
}
