// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Package pigeon provides client-side connectivity to a pigeon relay server
// and the relay server library itself.
//
// Backends call Register to obtain a Listener and a stable instance ID;
// each Listener.Accept returns one Session for a newly paired client.
// Clients call Connect with a known instance ID and receive a Session.
// A Session carries named, reliable, message-framed streams (Primary,
// OpenStream/AcceptStream) and pre-declared datagram channels (Datagram),
// all end-to-end encrypted — the relay forwards only ciphertext and never
// sees session keys.
//
// The relay bridges native clients over raw QUIC (ALPN "pigeon") and
// browsers over WebTransport (HTTP/3); see WebTransportServer and
// NewQUICServer for the server side.
//
// Sub-packages provide E2E encryption (crypto/), protocol state machines
// (protocol/), and QR code rendering (qr/).
package pigeon

import (
	"context"
	"crypto/tls"
	_ "embed"
	"fmt"
	"io"
	"net"
	"net/http"
	"net/url"
	"strings"
	"time"

	"github.com/quic-go/quic-go"
	"github.com/quic-go/webtransport-go"
)

//go:embed agents-guide.md
var AgentGuide string

// Config configures a relay connection.
type Config struct {
	// Token is the bearer token for authentication on /register.
	Token string

	// InstanceID sets a persistent instance ID for registration. If set,
	// the relay uses this ID instead of generating a random one.
	InstanceID string

	// TLS is the TLS config for the QUIC connection. nil ⇒ the system
	// roots and a hostname check (🎯T72.2). Set RootCAs to trust a
	// private or self-signed relay.
	TLS *tls.Config

	// WebTransport forces WebTransport (HTTP/3) instead of raw QUIC.
	WebTransport bool

	// QUICPort overrides the default QUIC port (4433) for raw QUIC
	// connections.
	QUICPort string

	// LANServer, if set on low-level dial helpers, is unused by the
	// Session API. Prefer RegisterArgs.LAN (🎯T48).
	LANServer *LANServer

	// LAN enables LAN upgrade on low-level dial helpers. Prefer
	// ConnectArgs.PreferLAN (🎯T48).
	LAN bool

	// LANTLS is the TLS config for LAN connections (client side).
	// Prefer ConnectArgs.LANTLS (🎯T48).
	LANTLS *tls.Config
}

// WakeRelay sends an HTTPS request to the relay's /health endpoint,
// which triggers Fly.io's proxy to start a stopped machine. Call this
// before Register or Connect if the relay may be auto-stopped.
// The relay URL should be the same one passed to Register/Connect.
//
// A relay on a loopback address has no machine to wake, and WakeRelay
// returns nil at once: the request would go to whatever happens to hold
// that TCP port number (a QUIC relay listens on UDP), and an unrelated
// listener that never answers would stall every dial for the 10 s
// timeout.
func WakeRelay(ctx context.Context, relayURL string, c Config) error {
	if u, err := url.Parse(relayURL); err == nil && isLoopbackHost(u.Hostname()) {
		return nil
	}
	tlsConfig := c.TLS
	if tlsConfig == nil {
		tlsConfig = &tls.Config{}
	}

	client := &http.Client{
		Transport: &http.Transport{TLSClientConfig: tlsConfig},
		Timeout:   10 * time.Second,
	}

	req, err := http.NewRequestWithContext(ctx, "GET", relayURL+"/health", nil)
	if err != nil {
		return fmt.Errorf("wake relay: %w", err)
	}

	resp, err := client.Do(req)
	if err != nil {
		return fmt.Errorf("wake relay: %w", err)
	}
	resp.Body.Close()
	return nil
}

// isLoopbackHost reports whether host is "localhost" or a loopback IP.
func isLoopbackHost(host string) bool {
	if strings.EqualFold(host, "localhost") {
		return true
	}
	ip := net.ParseIP(host)
	return ip != nil && ip.IsLoopback()
}

// --- Raw QUIC client ---

func quicTLSConfig(c Config) *tls.Config {
	cfg := c.TLS
	if cfg == nil {
		cfg = &tls.Config{}
	} else {
		cfg = cfg.Clone()
	}
	cfg.NextProtos = []string{pigeonALPN}
	return cfg
}

// quicAddr derives the raw QUIC address from a relay URL. Precedence:
// (1) explicit Config.QUICPort, (2) port encoded in the URL, (3) 4433.
func quicAddr(relayURL string, c Config) (string, error) {
	u, err := url.Parse(relayURL)
	if err != nil {
		return "", fmt.Errorf("parse relay URL: %w", err)
	}
	host := u.Hostname()
	port := c.QUICPort
	if port == "" {
		port = u.Port()
	}
	if port == "" {
		port = "4433"
	}
	return host + ":" + port, nil
}

// quicCloser wraps *quic.Conn to satisfy io.Closer.
type quicCloser struct {
	conn *quic.Conn
}

func (c quicCloser) Close() error {
	return c.conn.CloseWithError(0, "")
}

// quicOpener adapts *quic.Conn to the streamOpener interface.
type quicOpener struct{ conn *quic.Conn }

func (o quicOpener) OpenStream() (io.ReadWriteCloser, error) {
	return o.conn.OpenStream()
}

func (o quicOpener) OpenStreamContext(ctx context.Context) (io.ReadWriteCloser, error) {
	return o.conn.OpenStreamSync(ctx)
}

type quicAcceptor struct{ conn *quic.Conn }

func (a quicAcceptor) AcceptStream(ctx context.Context) (io.ReadWriteCloser, error) {
	return a.conn.AcceptStream(ctx)
}

// wtCloser wraps webtransport.Session to satisfy io.Closer.
type wtCloser struct {
	session *webtransport.Session
}

func (c wtCloser) Close() error {
	return c.session.CloseWithError(0, "")
}

// wtOpener adapts *webtransport.Session to the streamOpener interface.
type wtOpener struct{ session *webtransport.Session }

func (o wtOpener) OpenStream() (io.ReadWriteCloser, error) {
	return o.session.OpenStream()
}

func (o wtOpener) OpenStreamContext(ctx context.Context) (io.ReadWriteCloser, error) {
	return o.session.OpenStreamSync(ctx)
}

type wtAcceptor struct{ session *webtransport.Session }

func (a wtAcceptor) AcceptStream(ctx context.Context) (io.ReadWriteCloser, error) {
	return a.session.AcceptStream(ctx)
}
