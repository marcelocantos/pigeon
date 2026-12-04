// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build csdke2e

package csdke2e

// 🎯T94: the C client's LAN upgrade against a Go backend that registers
// with a LAN server. The client connects through a real local relay,
// takes the backend's sealed offer, dials the LAN server directly and
// moves its session there before pigeon_connect returns.

import (
	"context"
	"crypto/tls"
	"fmt"
	"net"
	"strings"
	"testing"
	"time"

	"github.com/marcelocantos/pigeon"
	"github.com/marcelocantos/pigeon/crypto"
	"github.com/quic-go/quic-go"
)

// lanBackend registers a Go backend (with lan, which may be nil) that
// echoes every "chat" stream and answers "ping" datagrams. Accepted
// sessions arrive on the returned channel.
func lanBackend(t *testing.T, ctx context.Context, relay *relayFixture, bond *interopBond,
	lan *pigeon.LANServer, dgs map[string]uint64) <-chan *pigeon.Session {
	t.Helper()
	pairings := map[string]*crypto.PairingRecord{bond.clientID.InstanceID(): bond.backendGo}
	listener, _, err := pigeon.Register(ctx, &pigeon.RegisterArgs{
		Identity: bond.backendID,
		Pairing: func(id string) (*crypto.PairingRecord, error) {
			rec, ok := pairings[id]
			if !ok {
				return nil, fmt.Errorf("unknown client %q", id)
			}
			return rec, nil
		},
		Relay:     relay.url,
		TLS:       clientTLS(t),
		Datagrams: dgs,
		LAN:       lan,
	})
	if err != nil {
		t.Fatalf("pigeon.Register: %v", err)
	}
	t.Cleanup(func() { listener.Close() })

	sessions := make(chan *pigeon.Session, 1)
	go func() {
		bsess, err := listener.Accept(ctx)
		if err != nil {
			return
		}
		sessions <- bsess
		go func() {
			for {
				chat, err := bsess.AcceptStream(ctx, "chat")
				if err != nil {
					return
				}
				go func() {
					for {
						msg, err := chat.Recv(ctx)
						if err != nil {
							return
						}
						_ = chat.Send(append([]byte("echo: "), msg...))
					}
				}()
			}
		}()
		if _, ok := dgs["ping"]; !ok {
			return
		}
		go func() {
			ping := bsess.Datagram("ping")
			for {
				msg, err := ping.Recv(ctx)
				if err != nil {
					return
				}
				_ = ping.Send(append([]byte("pong:"), msg.Payload...))
			}
		}()
	}()
	return sessions
}

// chatRoundTrip opens a "chat" stream and checks one echo.
func chatRoundTrip(t *testing.T, s *sessionHandle, msg string) {
	t.Helper()
	chat, err := s.openStream("chat")
	if err != nil {
		t.Fatalf("openStream(chat): %v", err)
	}
	if err := chat.Send([]byte(msg)); err != nil {
		t.Fatalf("chat Send: %v", err)
	}
	got, err := chat.Recv()
	if err != nil {
		t.Fatalf("chat Recv: %v", err)
	}
	if want := "echo: " + msg; string(got) != want {
		t.Fatalf("chat: got %q want %q", got, want)
	}
}

func TestCClientLANUpgrade(t *testing.T) {
	relay := startRelay(t)
	relayStopped := false
	defer func() {
		if !relayStopped {
			relay.stop()
		}
	}()
	bond := mintInteropBond(t, t.TempDir(), relay.url, "lan-up")
	dgs := map[string]uint64{"ping": 1}
	ctx, cancel := context.WithTimeout(context.Background(), 30*time.Second)
	defer cancel()

	lan, err := pigeon.NewLANServer("127.0.0.1:0", nil)
	if err != nil {
		t.Fatalf("NewLANServer: %v", err)
	}
	defer lan.Close()
	sessions := lanBackend(t, ctx, relay, bond, lan, dgs)

	conn, err := connectClientLAN(relay.host, relay.port, bond.backendID.InstanceID(),
		bond.clientID.InstanceID(), bond.clientCView, "", trustedRelayPEM, dgs, 2000, 3000)
	if err != nil {
		t.Fatalf("connectClientLAN: %v", err)
	}
	defer conn.Close()

	status := conn.lanStatus()
	if !conn.usingLAN() || status != "lan "+lan.Addr() {
		t.Fatalf("not upgraded: usingLAN=%v status=%q want %q", conn.usingLAN(), status, "lan "+lan.Addr())
	}

	var bsess *pigeon.Session
	select {
	case bsess = <-sessions:
	case <-ctx.Done():
		t.Fatal("backend never accepted the session")
	}
	select {
	case <-bsess.LANReady():
	case <-time.After(5 * time.Second):
		t.Fatal("backend session never moved to LAN")
	}
	if !bsess.UsingLAN() {
		t.Fatal("backend reports the relay path after LANReady")
	}

	s := conn.Session()
	chatRoundTrip(t, s, "over lan")

	// The session no longer needs the relay: stop it, then use both a
	// new stream and a datagram.
	relay.stop()
	relayStopped = true
	time.Sleep(300 * time.Millisecond)
	chatRoundTrip(t, s, "relay gone")

	ping, err := s.datagram("ping")
	if err != nil {
		t.Fatalf("datagram(ping): %v", err)
	}
	if err := ping.Send([]byte("p1")); err != nil {
		t.Fatalf("ping Send: %v", err)
	}
	got, err := ping.Recv()
	if err != nil {
		t.Fatalf("ping Recv: %v", err)
	}
	if string(got) != "pong:p1" {
		t.Fatalf("ping: got %q want %q", got, "pong:p1")
	}
}

// A LAN address that does not answer leaves the session on the relay.
func TestCClientLANDialFailsStaysOnRelay(t *testing.T) {
	relay := startRelay(t)
	defer relay.stop()
	bond := mintInteropBond(t, t.TempDir(), relay.url, "lan-dead")
	ctx, cancel := context.WithTimeout(context.Background(), 30*time.Second)
	defer cancel()

	lan, err := pigeon.NewLANServer("127.0.0.1:0", nil)
	if err != nil {
		t.Fatalf("NewLANServer: %v", err)
	}
	lan.Close() // the offer still names its address; nothing listens there
	lanBackend(t, ctx, relay, bond, lan, nil)

	start := time.Now()
	conn, err := connectClientLAN(relay.host, relay.port, bond.backendID.InstanceID(),
		bond.clientID.InstanceID(), bond.clientCView, "", trustedRelayPEM, nil, 2000, 1500)
	if err != nil {
		t.Fatalf("connectClientLAN: %v", err)
	}
	defer conn.Close()
	if took := time.Since(start); took > 6*time.Second {
		t.Fatalf("a dead LAN address held connect for %v", took)
	}
	status := conn.lanStatus()
	if conn.usingLAN() || !strings.HasPrefix(status, "relay: LAN dial "+lan.Addr()+" failed") {
		t.Fatalf("usingLAN=%v status=%q", conn.usingLAN(), status)
	}
	chatRoundTrip(t, conn.Session(), "still on the relay")
}

// A LAN address that swallows packets without answering (a blackholed
// Wi-Fi path, or an OS holding packets behind a permission prompt) must not
// hold connect past the LAN timeout; the session stays on the relay.
func TestCClientLANSilentAddressStaysOnRelay(t *testing.T) {
	relay := startRelay(t)
	defer relay.stop()
	bond := mintInteropBond(t, t.TempDir(), relay.url, "lan-silent")
	ctx, cancel := context.WithTimeout(context.Background(), 60*time.Second)
	defer cancel()

	lan, err := pigeon.NewLANServer("127.0.0.1:0", nil)
	if err != nil {
		t.Fatalf("NewLANServer: %v", err)
	}
	lan.Close()
	var sink net.PacketConn
	for deadline := time.Now().Add(3 * time.Second); ; {
		sink, err = net.ListenPacket("udp", lan.Addr())
		if err == nil || time.Now().After(deadline) {
			break
		}
		time.Sleep(50 * time.Millisecond)
	}
	if err != nil {
		t.Fatalf("silent listener on %s: %v", lan.Addr(), err)
	}
	defer sink.Close()
	received := make(chan int, 1)
	go func() {
		buf := make([]byte, 2048)
		n := 0
		for {
			if _, _, err := sink.ReadFrom(buf); err != nil {
				received <- n
				return
			}
			n++
		}
	}()
	lanBackend(t, ctx, relay, bond, lan, nil)

	const lanTimeoutMs = 1500
	start := time.Now()
	conn, err := connectClientLAN(relay.host, relay.port, bond.backendID.InstanceID(),
		bond.clientID.InstanceID(), bond.clientCView, "", trustedRelayPEM, nil, 2000, lanTimeoutMs)
	took := time.Since(start)
	if err != nil {
		t.Fatalf("connectClientLAN after %v: %v", took, err)
	}
	defer conn.Close()
	t.Logf("connect took %v; status %q", took, conn.lanStatus())
	if took > 2000*time.Millisecond+lanTimeoutMs*time.Millisecond+2*time.Second {
		t.Fatalf("a silent LAN address held connect for %v", took)
	}
	if conn.usingLAN() || !strings.HasPrefix(conn.lanStatus(), "relay: LAN dial "+lan.Addr()+" failed") {
		t.Fatalf("usingLAN=%v status=%q", conn.usingLAN(), conn.lanStatus())
	}
	chatRoundTrip(t, conn.Session(), "still on the relay")
	sink.Close()
	if n := <-received; n == 0 {
		t.Fatal("the client never sent anything to the silent address")
	}
}

// A backend with no LAN server sends no offer; the client stays on the
// relay after the wait.
func TestCClientNoLANOffer(t *testing.T) {
	relay := startRelay(t)
	defer relay.stop()
	bond := mintInteropBond(t, t.TempDir(), relay.url, "lan-none")
	ctx, cancel := context.WithTimeout(context.Background(), 30*time.Second)
	defer cancel()
	lanBackend(t, ctx, relay, bond, nil, nil)

	conn, err := connectClientLAN(relay.host, relay.port, bond.backendID.InstanceID(),
		bond.clientID.InstanceID(), bond.clientCView, "", trustedRelayPEM, nil, 500, 0)
	if err != nil {
		t.Fatalf("connectClientLAN: %v", err)
	}
	defer conn.Close()
	if conn.usingLAN() || conn.lanStatus() != "relay: no LAN offer" {
		t.Fatalf("usingLAN=%v status=%q", conn.usingLAN(), conn.lanStatus())
	}
	chatRoundTrip(t, conn.Session(), "relay only")
}

// A server at the offered address whose certificate does not hash to the
// offer's value is refused before the challenge is sent, and the session
// stays on the relay.
func TestCClientLANRefusesUnpinnedServer(t *testing.T) {
	relay := startRelay(t)
	defer relay.stop()
	bond := mintInteropBond(t, t.TempDir(), relay.url, "lan-pin")
	ctx, cancel := context.WithTimeout(context.Background(), 30*time.Second)
	defer cancel()

	lan, err := pigeon.NewLANServer("127.0.0.1:0", nil)
	if err != nil {
		t.Fatalf("NewLANServer: %v", err)
	}
	lan.Close()
	// An impostor takes over the offered address with another certificate.
	// The closed server's socket can take a moment to free its port.
	cert, _ := testRelayCert(t)
	var impostor *quic.Listener
	for deadline := time.Now().Add(3 * time.Second); ; {
		impostor, err = quic.ListenAddr(lan.Addr(), &tls.Config{
			Certificates: []tls.Certificate{cert},
			NextProtos:   []string{"pigeon-lan"},
		}, &quic.Config{EnableDatagrams: true})
		if err == nil || time.Now().After(deadline) {
			break
		}
		time.Sleep(50 * time.Millisecond)
	}
	if err != nil {
		t.Fatalf("impostor listen on %s: %v", lan.Addr(), err)
	}
	defer impostor.Close()
	gotStream := make(chan struct{}, 1)
	go func() {
		for {
			qc, err := impostor.Accept(ctx)
			if err != nil {
				return
			}
			go func() {
				if _, err := qc.AcceptStream(ctx); err == nil {
					gotStream <- struct{}{}
				}
			}()
		}
	}()
	lanBackend(t, ctx, relay, bond, lan, nil)

	conn, err := connectClientLAN(relay.host, relay.port, bond.backendID.InstanceID(),
		bond.clientID.InstanceID(), bond.clientCView, "", trustedRelayPEM, nil, 2000, 3000)
	if err != nil {
		t.Fatalf("connectClientLAN: %v", err)
	}
	defer conn.Close()
	status := conn.lanStatus()
	if conn.usingLAN() || !strings.Contains(status, "LAN server certificate does not match the offer") {
		t.Fatalf("usingLAN=%v status=%q", conn.usingLAN(), status)
	}
	select {
	case <-gotStream:
		t.Fatal("the client sent its challenge to an unpinned server")
	case <-time.After(300 * time.Millisecond):
	}
	chatRoundTrip(t, conn.Session(), "pinned out")
}
