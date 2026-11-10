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
