// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon_test

import (
	"context"
	"crypto/tls"
	"fmt"
	"net"
	"sync"
	"sync/atomic"
	"testing"
	"time"

	"github.com/marcelocantos/pigeon"
	"github.com/marcelocantos/pigeon/crypto"
)

// coneNATConn is a full-cone NAT: outbound packets leave from a public
// UDP socket; any external host can send back to that mapping. LocalAddr
// reports an unroutable RFC1918 address so host candidates fail and the
// srflx pair is the one that works (🎯T43 cone-NAT Wi-Fi case).
type coneNATConn struct {
	pub  *net.UDPConn
	fake *net.UDPAddr
}

func newConeNAT(t *testing.T, fakeHost string) *coneNATConn {
	t.Helper()
	pub, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1), Port: 0})
	if err != nil {
		t.Fatalf("cone NAT listen: %v", err)
	}
	port := pub.LocalAddr().(*net.UDPAddr).Port
	return &coneNATConn{
		pub:  pub,
		fake: &net.UDPAddr{IP: net.ParseIP(fakeHost), Port: port},
	}
}

func (c *coneNATConn) ReadFrom(p []byte) (int, net.Addr, error) { return c.pub.ReadFrom(p) }
func (c *coneNATConn) WriteTo(p []byte, addr net.Addr) (int, error) {
	return c.pub.WriteTo(p, addr)
}
func (c *coneNATConn) Close() error                       { return c.pub.Close() }
func (c *coneNATConn) LocalAddr() net.Addr                { return c.fake }
func (c *coneNATConn) SetDeadline(t time.Time) error      { return c.pub.SetDeadline(t) }
func (c *coneNATConn) SetReadDeadline(t time.Time) error  { return c.pub.SetReadDeadline(t) }
func (c *coneNATConn) SetWriteDeadline(t time.Time) error { return c.pub.SetWriteDeadline(t) }

// TestE2ESTUNUpgrade is the 🎯T43 oracle: both peers sit behind in-process
// cone NATs, gather srflx via a pigeon STUN server, run pair_check on the
// candidate pipe, and swap the Session carrier off the relay.
func TestE2ESTUNUpgrade(t *testing.T) {
	t.Parallel()
	relayURL, teardown := startRelay(t)
	defer teardown()
	tlsCfg := &tls.Config{InsecureSkipVerify: true}
	waitRelayQUIC(t, relayURL, tlsCfg)

	stun, err := pigeon.NewStunServer("127.0.0.1:0")
	if err != nil {
		t.Fatalf("NewStunServer: %v", err)
	}
	defer stun.Close()
	stunAddr := stun.Addr()

	backendNAT := newConeNAT(t, "10.0.0.1")
	defer backendNAT.Close()
	clientNAT := newConeNAT(t, "10.0.0.2")
	defer clientNAT.Close()

	bid, cid, brec, crec := pairingPair(t, relayURL)
	pairings := map[string]*crypto.PairingRecord{cid.InstanceID(): brec}

	ctx, cancel := context.WithTimeout(context.Background(), 25*time.Second)
	defer cancel()

	listener, _, err := pigeon.Register(ctx, &pigeon.RegisterArgs{
		Identity: bid,
		Pairing: func(clientInstanceID string) (*crypto.PairingRecord, error) {
			rec, ok := pairings[clientInstanceID]
			if !ok {
				return nil, fmt.Errorf("unknown client %q", clientInstanceID)
			}
			return rec, nil
		},
		Relay:    relayURL,
		TLS:      tlsCfg,
		STUN:     stunAddr,
		StunConn: backendNAT,
	})
	if err != nil {
		t.Fatalf("register: %v", err)
	}
	defer listener.Close()

	bdone := make(chan error, 1)
	var backendSess atomic.Pointer[pigeon.Session]
	go func() {
		sess, err := listener.Accept(ctx)
		if err != nil {
			bdone <- fmt.Errorf("accept: %w", err)
			return
		}
		defer sess.Close()
		backendSess.Store(sess)

		var wg sync.WaitGroup
		echo := func(name string) {
			defer wg.Done()
			st, err := sess.AcceptStream(ctx, name)
			if err != nil {
				bdone <- fmt.Errorf("accept %s: %w", name, err)
				return
			}
			for {
				msg, err := st.Recv(ctx)
				if err != nil {
					return
				}
				if err := st.Send(append([]byte("echo: "), msg...)); err != nil {
					bdone <- fmt.Errorf("send %s: %w", name, err)
					return
				}
			}
		}
		wg.Add(2)
		go echo("chat")
		go echo("chat2")
		<-ctx.Done()
		wg.Wait()
		bdone <- nil
	}()

	waitListenerParked(t, listener, ctx)

	sess, err := pigeon.Connect(ctx, &pigeon.ConnectArgs{
		InstanceID: bid.InstanceID(),
		Record:     crec,
		Identity:   cid,
		Relay:      relayURL,
		TLS:        tlsCfg,
		STUN:       stunAddr,
		StunConn:   clientNAT,
	})
	if err != nil {
		t.Fatalf("connect: %v", err)
	}
	defer sess.Close()

	chat, err := sess.OpenStream(ctx, "chat")
	if err != nil {
		t.Fatalf("open chat: %v", err)
	}
	if err := chat.Send([]byte("relay-hi")); err != nil {
		t.Fatalf("send relay-hi: %v", err)
	}
	got, err := chat.Recv(ctx)
	if err != nil {
		t.Fatalf("recv relay-hi: %v", err)
	}
	if string(got) != "echo: relay-hi" {
		t.Fatalf("relay chat: got %q", got)
	}

	select {
	case <-sess.SrflxReady():
	case <-ctx.Done():
		t.Fatal("client SrflxReady timeout")
	}
	deadline := time.Now().Add(5 * time.Second)
	for {
		bs := backendSess.Load()
		if bs != nil && bs.UsingSrflx() {
			break
		}
		if time.Now().After(deadline) {
			t.Fatal("backend did not upgrade to srflx")
		}
		time.Sleep(20 * time.Millisecond)
	}
	if !sess.UsingSrflx() {
		t.Fatal("client UsingSrflx() = false after SrflxReady")
	}
	if sess.UsingLAN() {
		t.Fatal("STUN upgrade set UsingLAN")
	}

	chat2, err := sess.OpenStream(ctx, "chat2")
	if err != nil {
		t.Fatalf("open chat2: %v", err)
	}
	if err := chat2.Send([]byte("srflx-hi")); err != nil {
		t.Fatalf("send srflx-hi: %v", err)
	}
	got, err = chat2.Recv(ctx)
	if err != nil {
		t.Fatalf("recv srflx-hi: %v", err)
	}
	if string(got) != "echo: srflx-hi" {
		t.Fatalf("srflx chat2: got %q", got)
	}

	_ = sess.Close()
}
