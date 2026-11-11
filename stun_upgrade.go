// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"context"
	"crypto/rand"
	"crypto/tls"
	"encoding/json"
	"fmt"
	"io"
	"log/slog"
	"net"
	"time"

	"github.com/quic-go/quic-go"
)

const stunUpgradeTimeout = 10 * time.Second

// offerSTUN runs on the backend after activation when RegisterArgs.STUN
// is set (and LAN is not). It gathers host + srflx candidates from a
// UDP socket, listens for the candidate-pair handshake, advertises the
// set over the relay, and swaps the Session carrier on pair_check_ack.
func (s *Session) offerSTUN() {
	if s.stunServer == "" || s.peerID == "" {
		return
	}
	ctx, cancel := context.WithTimeout(s.ctx, stunUpgradeTimeout)
	defer cancel()

	conn := s.stunConn
	owns := false
	if conn == nil {
		c, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4zero, Port: 0})
		if err != nil {
			slog.Debug("session: stun listen", "err", err)
			return
		}
		conn = c
		owns = true
	}

	cands, err := gatherCandidates(ctx, conn, s.stunServer, s.stunGatherHost)
	if err != nil && len(cands) == 0 {
		slog.Debug("session: stun gather", "err", err)
		if owns {
			_ = conn.Close()
		}
		return
	}
	if !hasKind(cands, CandSrflx) {
		slog.Debug("session: stun gather produced no srflx", "err", err, "n", len(cands))
		if owns {
			_ = conn.Close()
		}
		return
	}

	path, err := listenDirectPath(conn, nil)
	if err != nil {
		slog.Debug("session: stun direct listen", "err", err)
		if owns {
			_ = conn.Close()
		}
		return
	}
	path.ownsConn = owns
	s.directPath = path

	challenge := make([]byte, 32)
	if _, err := rand.Read(challenge); err != nil {
		_ = path.Close()
		return
	}

	verified := make(chan *transport, 1)
	path.registerPending(challenge, func(tr *transport) {
		select {
		case verified <- tr:
		default:
		}
	})
	defer path.unregisterPending()

	st, err := s.OpenStream(ctx, candidatesControlStreamName)
	if err != nil {
		slog.Debug("session: open candidates stream", "err", err)
		_ = path.Close()
		return
	}
	defer st.Close()

	offer := candidatesOffer{Challenge: challenge, Set: toWireCandidates(cands)}
	if err := writeJSONStream(st, offer); err != nil {
		slog.Debug("session: send candidates", "err", err)
		_ = path.Close()
		return
	}

	select {
	case tr := <-verified:
		if s.swapTransport(tr) {
			s.markSrflx()
		}
		slog.Info("session: backend upgraded to srflx", "peer", s.peerID)
	case <-ctx.Done():
		slog.Debug("session: stun upgrade timed out (backend)", "peer", s.peerID)
		_ = path.Close()
	}
}

// handleSTUNOffer runs on the client when ConnectArgs.STUN is set and
// the reserved candidates control stream arrives. It dials advertised
// candidates (host then srflx) using the pair_check handshake.
func (s *Session) handleSTUNOffer(rwc io.ReadWriteCloser) {
	defer rwc.Close()
	st := &Stream{
		name:    candidatesControlStreamName,
		rwc:     rwc,
		channel: s.streamChannel(candidatesControlStreamName),
	}
	ctx, cancel := context.WithTimeout(s.ctx, stunUpgradeTimeout)
	defer cancel()

	var offer candidatesOffer
	if err := readJSONStream(ctx, st, &offer); err != nil {
		slog.Debug("session: recv candidates", "err", err)
		return
	}
	cands := sortCandidates(fromWireCandidates(offer.Set))
	if len(cands) == 0 || len(offer.Challenge) == 0 {
		return
	}

	conn := s.stunConn
	owns := false
	if conn == nil {
		c, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4zero, Port: 0})
		if err != nil {
			slog.Debug("session: client stun listen", "err", err)
			return
		}
		conn = c
		owns = true
	}
	if s.stunServer != "" {
		if _, err := StunBinding(ctx, conn, s.stunServer); err != nil {
			slog.Debug("session: client stun binding", "err", err)
			// Continue: full-cone mappings can still form on Dial.
		}
	}

	tr := &quic.Transport{Conn: conn}
	s.stunTr = tr
	s.stunOwnsConn = owns

	tlsConfig := s.lanTLS
	if tlsConfig == nil {
		tlsConfig = &tls.Config{
			InsecureSkipVerify: true,
			NextProtos:         []string{pigeonDirectALPN},
		}
	} else {
		tlsConfig = tlsConfig.Clone()
		tlsConfig.NextProtos = []string{pigeonDirectALPN}
	}

	check := pairCheckPayload{
		Challenge:  offer.Challenge,
		InstanceID: s.localID,
	}
	var lastErr error
	for _, cand := range cands {
		check.PairID = cand.CandId
		dctx, dcancel := context.WithTimeout(ctx, candidateDialTimeout)
		got, err := dialOnTransport(dctx, tr, cand.Addr, check, tlsConfig)
		dcancel()
		if err != nil {
			lastErr = err
			slog.Debug("session: candidate dial", "kind", cand.Kind, "addr", cand.Addr, "err", err)
			continue
		}
		if s.swapTransport(got) {
			s.markSrflx()
		}
		slog.Info("session: client upgraded to srflx", "kind", cand.Kind, "addr", cand.Addr)
		return
	}
	slog.Debug("session: no candidate pair succeeded", "err", lastErr)
}

func dialOnTransport(ctx context.Context, tr *quic.Transport, addr string, check pairCheckPayload, tlsConfig *tls.Config) (*transport, error) {
	udpAddr, err := net.ResolveUDPAddr("udp", addr)
	if err != nil {
		return nil, fmt.Errorf("resolve candidate: %w", err)
	}
	qconn, err := tr.Dial(ctx, udpAddr, tlsConfig, directQUICConfig)
	if err != nil {
		return nil, fmt.Errorf("dial candidate: %w", err)
	}
	stream, err := qconn.OpenStream()
	if err != nil {
		qconn.CloseWithError(1, "open stream")
		return nil, fmt.Errorf("open pair_check stream: %w", err)
	}
	payload, err := json.Marshal(check)
	if err != nil {
		qconn.CloseWithError(1, "marshal")
		return nil, err
	}
	if err := writeMessage(stream, payload); err != nil {
		qconn.CloseWithError(1, "write pair_check")
		return nil, fmt.Errorf("write pair_check: %w", err)
	}
	resp, err := readMessage(stream)
	if err != nil || string(resp) != "ok" {
		qconn.CloseWithError(1, "pair_check rejected")
		if err != nil {
			return nil, fmt.Errorf("read pair_check_ack: %w", err)
		}
		return nil, fmt.Errorf("pair_check rejected")
	}
	return lanTransport(qconn, stream, check.InstanceID), nil
}

func hasKind(cands []Candidate, kind string) bool {
	for _, c := range cands {
		if c.Kind == kind {
			return true
		}
	}
	return false
}

func (s *Session) markSrflx() {
	s.transportMu.Lock()
	s.onSrflx = true
	s.transportMu.Unlock()
	s.signalSrflxReady()
}

func (s *Session) signalSrflxReady() {
	s.srflxReadyOnce.Do(func() {
		if s.srflxReady != nil {
			close(s.srflxReady)
		}
	})
}

// SrflxReady returns a channel closed when this Session has upgraded
// to a STUN-reflexive path. If STUN was not configured, it is already
// closed (non-blocking).
func (s *Session) SrflxReady() <-chan struct{} {
	if s.srflxReady == nil {
		ch := make(chan struct{})
		close(ch)
		return ch
	}
	return s.srflxReady
}

// UsingSrflx reports whether the Session's active carrier is the
// STUN-reflexive path (post-upgrade).
func (s *Session) UsingSrflx() bool {
	s.transportMu.RLock()
	defer s.transportMu.RUnlock()
	return s.onSrflx
}

func (s *Session) closeStunResources() {
	if s.directPath != nil {
		_ = s.directPath.Close()
		s.directPath = nil
	}
	if s.stunTr != nil {
		_ = s.stunTr.Close()
		s.stunTr = nil
	}
	if s.stunOwnsConn && s.stunConn != nil {
		_ = s.stunConn.Close()
	}
}
