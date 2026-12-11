// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"context"
	"crypto/tls"
)

// ProbeRelayQUIC checks that the relay is accepting QUIC dials on relayURL.
// Used by E2E harnesses instead of a fixed sleep after startRelay.
func ProbeRelayQUIC(ctx context.Context, relayURL string, tlsCfg *tls.Config) error {
	conn, stream, err := dialRelayQUIC(ctx, relayURL, Config{TLS: tlsCfg})
	if err != nil {
		return err
	}
	_ = stream.Close()
	return conn.CloseWithError(0, "")
}

// ProbeRelayWebTransport checks that the relay is accepting WebTransport
// dials on relayURL/pigeon.
func ProbeRelayWebTransport(ctx context.Context, relayURL string, tlsCfg *tls.Config) error {
	session, stream, err := dialRelayWebTransport(ctx, relayURL, Config{TLS: tlsCfg})
	if err != nil {
		return err
	}
	_ = stream.Close()
	return session.CloseWithError(0, "")
}

// Test hooks for 🎯T63 stream-lifecycle oracles.

// BufferedStreamCount is the number of unmatched incoming streams
// currently parked for AcceptStream.
func (s *Session) BufferedStreamCount() int { return s.bufferedStreamCount() }

// PendingAcceptCount is the number of AcceptStream calls waiting for a
// stream named name (🎯T99).
func (s *Session) PendingAcceptCount(name string) int {
	s.streamMu.Lock()
	defer s.streamMu.Unlock()
	return len(s.pendingOpens[name])
}

// Test hooks for 🎯T97.12: what a session holds per stream.

// LiveStreams is the number of streams the session's core holds: opened or
// accepted and not yet released.
func (s *Session) LiveStreams() int { return s.core.StreamCount() }

// TransportHandles is the number of stream handles the session's
// transport holds (the primary stream's among them).
func (s *Session) TransportHandles() int {
	s.tr.mu.Lock()
	defer s.tr.mu.Unlock()
	return len(s.tr.handles)
}
