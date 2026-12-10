// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"context"
	"crypto/rand"
	"crypto/sha256"
	"crypto/subtle"
	"crypto/tls"
	"crypto/x509"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"log/slog"
	"sync"
	"time"

	"github.com/quic-go/quic-go"

	"github.com/marcelocantos/pigeon/internal/quicdial"
)

// lanUpgradeTimeout bounds how long each side waits for the direct-path
// challenge/response after an offer is sent or received.
const lanUpgradeTimeout = 10 * time.Second

// lanSwapGrace lets in-flight writes on the old carrier finish before it
// is closed.
const lanSwapGrace = 50 * time.Millisecond

// offerLAN runs on the backend after the handshake when RegisterArgs.LAN
// is set. It registers a challenge with the LANServer, opens the LAN
// library stream (its name and the offer are sealed by the record
// layer), sends the offer, and on successful client verification swaps
// the Session's carrier to the direct QUIC connection.
func (s *Session) offerLAN() {
	if s.lanServer == nil || s.peerID == "" {
		return
	}
	challenge := make([]byte, 32)
	if _, err := rand.Read(challenge); err != nil {
		slog.Warn("session: LAN challenge", "err", err)
		return
	}

	handoff := newLANHandoff()
	s.lanServer.RegisterPending(s.peerID, challenge, func(stream io.ReadWriteCloser, conn *quic.Conn) {
		if !handoff.deliver(verifiedLAN{tr: lanTransport(conn, stream, s.peerID), control: stream}) {
			conn.CloseWithError(abortErrorCode, "")
		}
	})
	defer s.lanServer.UnregisterPending(s.peerID)
	// However this function ends, a connection the LAN server verified is
	// either swapped in or closed. The server writes "ok" before it hands
	// the connection over, so the client may already be on it.
	defer func() {
		if v, ok := handoff.giveUp(); ok {
			s.swapTransport(v.tr, v.control)
		}
	}()

	ctx, cancel := context.WithTimeout(s.ctx, lanUpgradeTimeout)
	defer cancel()

	st, err := s.openLibraryStream(lanControlStreamName)
	if err != nil {
		slog.Debug("session: open LAN control stream", "err", err)
		return
	}
	// Keep the control stream open until upgrade completes so the client
	// side does not see an early close while dialing.
	defer st.Close()

	offer := lanOffer{
		Addr:      s.lanServer.Addr(),
		Challenge: challenge,
		CertHash:  s.lanServer.CertHash(),
	}
	payload, err := json.Marshal(offer)
	if err != nil {
		return
	}
	if err := st.Send(payload); err != nil {
		slog.Debug("session: send LAN offer", "err", err)
		return
	}

	select {
	case v := <-handoff.verified:
		s.swapTransport(v.tr, v.control)
		slog.Info("session: backend upgraded to LAN", "peer", s.peerID, "addr", s.lanServer.Addr())
	case <-ctx.Done():
		slog.Debug("session: LAN upgrade timed out (backend)", "peer", s.peerID)
	}
}

// verifiedLAN is a direct connection the LAN server has verified.
type verifiedLAN struct {
	tr      *transport
	control io.ReadWriteCloser
}

// lanHandoff passes one verified connection from the LAN server's
// goroutine to offerLAN. The server has already told the client "ok"
// when it delivers, so the client may be using the connection: it must
// end up as the session's carrier or closed, never open with no owner
// (formal/LANPath.tla, NoSilentPath). After giveUp, deliver refuses.
type lanHandoff struct {
	verified chan verifiedLAN // capacity 1
	mu       sync.Mutex
	gaveUp   bool
}

func newLANHandoff() *lanHandoff {
	return &lanHandoff{verified: make(chan verifiedLAN, 1)}
}

// deliver offers v to offerLAN. It returns false if offerLAN has given
// up or already has a connection; the caller then closes v's connection.
func (h *lanHandoff) deliver(v verifiedLAN) bool {
	h.mu.Lock()
	defer h.mu.Unlock()
	if h.gaveUp {
		return false
	}
	select {
	case h.verified <- v:
		return true
	default:
		return false
	}
}

// giveUp ends the hand-off. It returns a connection that was delivered
// and not yet taken, which the caller now owns.
func (h *lanHandoff) giveUp() (verifiedLAN, bool) {
	h.mu.Lock()
	h.gaveUp = true
	h.mu.Unlock()
	select {
	case v := <-h.verified:
		return v, true
	default:
		return verifiedLAN{}, false
	}
}

// handleLANOffer runs on the client when PreferLAN is set and the LAN
// library stream arrives. It dials the advertised address, checks the
// server certificate against the offered hash, completes the
// challenge/response, and swaps the Session's carrier.
func (s *Session) handleLANOffer(st *Stream) {
	defer st.Close()

	ctx, cancel := context.WithTimeout(s.ctx, lanUpgradeTimeout)
	defer cancel()

	raw, err := st.Recv(ctx)
	if err != nil {
		slog.Debug("session: recv LAN offer", "err", err)
		return
	}
	var offer lanOffer
	if err := json.Unmarshal(raw, &offer); err != nil {
		slog.Debug("session: bad LAN offer", "err", err)
		return
	}
	if offer.Addr == "" || len(offer.Challenge) == 0 {
		return
	}

	tr, control, err := dialLAN(ctx, offer, s.localID, s.lanTLS)
	if err != nil {
		slog.Debug("session: LAN dial", "addr", offer.Addr, "err", err)
		return
	}
	s.swapTransport(tr, control)
	slog.Info("session: client upgraded to LAN", "addr", offer.Addr)
}

// lanTLSConfig returns the TLS config for the direct dial. The server's
// certificate must hash (SHA-256 of the DER leaf) to the value in the
// offer, which arrived sealed by the record layer: that pins the LAN
// server to the backend that made the offer. With no hash in the offer
// the dial is allowed only with an application LANTLS that verifies the
// server itself.
func lanTLSConfig(offer lanOffer, lanTLS *tls.Config) (*tls.Config, error) {
	var cfg *tls.Config
	if lanTLS != nil {
		cfg = lanTLS.Clone()
	} else {
		if len(offer.CertHash) != sha256.Size {
			return nil, errors.New("LAN offer has no certificate hash")
		}
		// The self-signed certificate is checked by hash below.
		cfg = &tls.Config{InsecureSkipVerify: true}
	}
	cfg.NextProtos = []string{"pigeon-lan"}
	if len(offer.CertHash) == 0 {
		return cfg, nil
	}
	want := append([]byte(nil), offer.CertHash...)
	appVerify := cfg.VerifyPeerCertificate
	cfg.VerifyPeerCertificate = func(rawCerts [][]byte, chains [][]*x509.Certificate) error {
		if len(rawCerts) == 0 {
			return errors.New("LAN server sent no certificate")
		}
		got := sha256.Sum256(rawCerts[0])
		if subtle.ConstantTimeCompare(got[:], want) != 1 {
			return errors.New("LAN server certificate does not match the offer")
		}
		if appVerify != nil {
			return appVerify(rawCerts, chains)
		}
		return nil
	}
	return cfg, nil
}

// dialLAN connects to the backend's LANServer, sends lanVerify, and
// returns a transport wrapping the verified connection and its control
// stream (the session's primary stream from then on).
func dialLAN(ctx context.Context, offer lanOffer, clientID string, lanTLS *tls.Config) (*transport, io.ReadWriteCloser, error) {
	tlsConfig, err := lanTLSConfig(offer, lanTLS)
	if err != nil {
		return nil, nil, err
	}
	conn, err := quicdial.DialAddr(ctx, offer.Addr, tlsConfig, &quic.Config{
		EnableDatagrams:      true,
		MaxIdleTimeout:       60 * time.Second,
		KeepAlivePeriod:      10 * time.Second,
		HandshakeIdleTimeout: 10 * time.Second,
	}, false)
	if err != nil {
		return nil, nil, fmt.Errorf("dial: %w", err)
	}

	stream, err := conn.OpenStream()
	if err != nil {
		conn.CloseWithError(abortErrorCode, "")
		return nil, nil, fmt.Errorf("open stream: %w", err)
	}

	verify := lanVerify{
		Challenge:  offer.Challenge,
		InstanceID: clientID,
	}
	data, err := json.Marshal(verify)
	if err != nil {
		conn.CloseWithError(abortErrorCode, "")
		return nil, nil, err
	}
	if err := writeMessage(stream, data); err != nil {
		conn.CloseWithError(abortErrorCode, "")
		return nil, nil, fmt.Errorf("write verify: %w", err)
	}

	resp, err := readMessage(stream)
	if err != nil || string(resp) != "ok" {
		conn.CloseWithError(abortErrorCode, "")
		if err != nil {
			return nil, nil, fmt.Errorf("read confirm: %w", err)
		}
		return nil, nil, fmt.Errorf("verify rejected")
	}

	return lanTransport(conn, stream, clientID), stream, nil
}

// lanTransport wraps a verified direct QUIC connection as a Session carrier.
// primary is the handshake stream (already consumed for lanVerify); after
// the swap it carries the session's close record, and app traffic uses
// additional streams and datagrams on conn.
func lanTransport(conn *quic.Conn, primary io.ReadWriteCloser, id string) *transport {
	return &transport{
		primary:    primary,
		opener:     quicOpener{conn},
		acceptor:   quicAcceptor{conn},
		dg:         conn,
		closer:     quicCloser{conn},
		instanceID: id,
		abort:      func() error { return conn.CloseWithError(abortErrorCode, "") },
		connDone:   conn.Context().Done(),
	}
}

// swapTransport makes the direct LAN connection the Session's carrier.
// The C session's keys, stream numbers and datagram sequence carry on
// unchanged (they are per session, not per carrier); new streams and
// datagrams use the LAN path, and the primary stream's handle moves to
// control. Streams already open on the relay carrier end when it closes.
func (s *Session) swapTransport(tr *transport, control io.ReadWriteCloser) {
	if tr == nil {
		return
	}
	s.onLANMu.Lock()
	if s.onLAN || s.ctx.Err() != nil {
		s.onLANMu.Unlock()
		_ = tr.Close()
		return
	}
	s.onLAN = true
	old := s.tr.swapCarrier(tr, s.primaryHandle, control)
	s.onLANMu.Unlock()

	s.signalLANReady()

	if old != nil {
		go func() {
			time.Sleep(lanSwapGrace)
			_ = old.Close()
		}()
	}
}

func (s *Session) signalLANReady() {
	s.lanReadyOnce.Do(func() {
		if s.lanReady != nil {
			close(s.lanReady)
		}
	})
}

// LANReady returns a channel that is closed when this Session has
// upgraded to a direct LAN path. If LAN upgrade was not configured on
// this side, the returned channel is already closed (non-blocking).
func (s *Session) LANReady() <-chan struct{} {
	if s.lanReady == nil {
		ch := make(chan struct{})
		close(ch)
		return ch
	}
	return s.lanReady
}

// UsingLAN reports whether the Session's active carrier is the direct
// LAN path (post-upgrade).
func (s *Session) UsingLAN() bool {
	s.onLANMu.Lock()
	defer s.onLANMu.Unlock()
	return s.onLAN
}
