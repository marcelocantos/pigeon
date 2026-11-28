// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"context"
	"crypto/tls"
	"net"
	"net/url"
	"sync"
	"testing"
	"time"
)

// 🎯T73.13 flake: every register and connect dial first sent WakeRelay's
// HTTPS GET to the relay URL's host and port over TCP. A local relay
// serves QUIC on a UDP port, and TCP has its own port space, so under
// parallel load some unrelated process could hold a TCP listener on the
// same port number; the GET then connected, got no answer, and stalled
// the dial for WakeRelay's 10 s timeout, using up the caller's context.
// A loopback relay has no machine to wake, so WakeRelay skips it.
func TestWakeRelaySkipsLoopback(t *testing.T) {
	relay, _ := startTapRelay(t)
	u, err := url.Parse(relay)
	if err != nil {
		t.Fatal(err)
	}
	// A TCP listener on the relay's port number that accepts and never
	// answers, as a stranger's listener would.
	ln, err := net.Listen("tcp4", net.JoinHostPort(u.Hostname(), u.Port()))
	if err != nil {
		t.Skipf("TCP port %s is taken: %v", u.Port(), err)
	}
	defer ln.Close()
	var mu sync.Mutex
	var held []net.Conn
	go func() {
		for {
			c, err := ln.Accept()
			if err != nil {
				return
			}
			mu.Lock()
			held = append(held, c)
			mu.Unlock()
		}
	}()
	defer func() {
		mu.Lock()
		defer mu.Unlock()
		for _, c := range held {
			_ = c.Close()
		}
	}()

	ctx, cancel := context.WithTimeout(context.Background(), 20*time.Second)
	defer cancel()
	start := time.Now()
	tr, err := dialRegister(ctx, relay, Config{TLS: &tls.Config{InsecureSkipVerify: true}}, nil)
	if err != nil {
		t.Fatalf("register: %v", err)
	}
	defer tr.Close()
	if took := time.Since(start); took > 3*time.Second {
		t.Fatalf("register to a loopback relay took %v behind a silent TCP listener on its port", took)
	}
}
