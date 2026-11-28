// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"context"
	"crypto/tls"
	"errors"
	"fmt"
	"testing"
	"time"

	"github.com/marcelocantos/pigeon/crypto"
)

// 🎯T73.13: a graceful close crosses the relay (docs/protocol-v2.md
// section 13). The relay used to tear a bridge down as soon as either
// primary stream ended, which could discard the close record in flight,
// so the peer saw a lost session instead of a clean close.

// startCloseRelay starts a relay with both carriers on one hub and
// returns its raw QUIC and WebTransport URLs.
func startCloseRelay(t *testing.T) (quicURL, wtURL string) {
	t.Helper()
	tlsCfg := &tls.Config{Certificates: []tls.Certificate{authTestCert(t)}}
	wtConn := listenUDP(t)
	wtSrv, err := NewWebTransportServer(wtConn.LocalAddr().String(), tlsCfg, Auth{})
	if err != nil {
		t.Fatal(err)
	}
	go func() { _ = wtSrv.Serve(wtConn) }()
	qConn := listenUDP(t)
	qSrv := NewQUICServer(qConn.LocalAddr().String(), tlsCfg, Auth{}, wtSrv.Hub())
	go func() { _ = qSrv.ServeWithTLS(qConn, tlsCfg) }()
	t.Cleanup(func() {
		_ = qSrv.Close()
		_ = wtSrv.Close()
	})
	quicURL = "https://" + qConn.LocalAddr().String()
	ctx, cancel := context.WithTimeout(context.Background(), authTestDialTimeout)
	defer cancel()
	if err := ProbeRelayQUIC(ctx, quicURL, &tls.Config{InsecureSkipVerify: true}); err != nil {
		t.Fatalf("probe relay: %v", err)
	}
	return quicURL, "https://" + wtConn.LocalAddr().String()
}

// closePair connects one client session to one backend session over the
// given carrier and returns both.
func closePair(t *testing.T, ctx context.Context, relay string, wt bool) (client, backend *Session) {
	t.Helper()
	bid, cid := testIdentity(t, "backend"), testIdentity(t, "client")
	crec, brec := testRecords(t, cid, bid, relay)
	l, _, err := Register(ctx, &RegisterArgs{
		Identity: bid,
		Pairing: func(peer string) (*crypto.PairingRecord, error) {
			if peer != cid.InstanceID() {
				return nil, fmt.Errorf("unknown client %s", peer)
			}
			return brec, nil
		},
		Relay:        relay,
		TLS:          &tls.Config{InsecureSkipVerify: true},
		WebTransport: wt,
	})
	if err != nil {
		t.Fatalf("register: %v", err)
	}
	t.Cleanup(func() { _ = l.Close() })
	accepted := make(chan acceptOutcome, 1)
	go func() {
		s, err := l.Accept(ctx)
		accepted <- acceptOutcome{s, err}
	}()
	client, err = Connect(ctx, &ConnectArgs{
		Record: crec, Identity: cid, Relay: relay,
		TLS: &tls.Config{InsecureSkipVerify: true}, WebTransport: wt,
	})
	if err != nil {
		t.Fatalf("connect: %v", err)
	}
	t.Cleanup(func() { _ = client.Close() })
	o := <-accepted
	if o.err != nil {
		t.Fatalf("accept: %v", o.err)
	}
	t.Cleanup(func() { _ = o.sess.Close() })
	return client, o.sess
}

func awaitEnd(t *testing.T, s *Session, within time.Duration) error {
	t.Helper()
	select {
	case <-s.Done():
		return s.Err()
	case <-time.After(within):
		t.Fatalf("session still live %v after the peer's close", within)
		return nil
	}
}

func TestSessionCloseIsCleanThroughTheRelay(t *testing.T) {
	quicURL, wtURL := startCloseRelay(t)
	for _, c := range []struct {
		name  string
		relay string
		wt    bool
	}{{"quic", quicURL, false}, {"webtransport", wtURL, true}} {
		t.Run(c.name, func(t *testing.T) {
			ctx, cancel := context.WithTimeout(context.Background(), 30*time.Second)
			defer cancel()

			// The client closes: the backend sees the verified close
			// record, every time.
			for i := range 5 {
				client, backend := closePair(t, ctx, c.relay, c.wt)
				if err := client.Err(); err != nil {
					t.Fatalf("live session reports %v", err)
				}
				closed := make(chan error, 1)
				go func() { closed <- client.Close() }()
				if err := awaitEnd(t, backend, 5*time.Second); !errors.Is(err, ErrPeerClosed) {
					t.Fatalf("run %d: backend saw %v, want ErrPeerClosed", i, err)
				}
				// The backend closes as soon as it has seen the close, as
				// an application would; its answering close record must
				// still reach the client.
				if err := backend.Close(); err != nil {
					t.Fatal(err)
				}
				if err := <-closed; err != nil {
					t.Fatal(err)
				}
				if err := client.Err(); !errors.Is(err, ErrSessionClosed) {
					t.Fatalf("run %d: closing side reports %v, want ErrSessionClosed", i, err)
				}
				// The backend answered with its own close record, and
				// that reached the client too before anything closed.
				if client.watchErr != nil {
					t.Fatalf("run %d: closing side read %v, want the peer's close record", i, client.watchErr)
				}
			}

			// The backend closes: the client sees the clean close.
			client, backend := closePair(t, ctx, c.relay, c.wt)
			if err := backend.Close(); err != nil {
				t.Fatal(err)
			}
			if err := awaitEnd(t, client, 5*time.Second); !errors.Is(err, ErrPeerClosed) {
				t.Fatalf("client saw %v, want ErrPeerClosed", err)
			}

			// A connection that ends without a close record is a lost
			// session, never a clean close.
			client, backend = closePair(t, ctx, c.relay, c.wt)
			if tr := client.tr.current(); tr != nil {
				_ = tr.abortConn()
			}
			if err := awaitEnd(t, backend, 5*time.Second); !errors.Is(err, ErrSessionLost) {
				t.Fatalf("backend saw %v after an abort, want ErrSessionLost", err)
			}
		})
	}
}
