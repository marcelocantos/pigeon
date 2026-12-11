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
	"time"

	"github.com/quic-go/quic-go"

	"github.com/marcelocantos/pigeon/internal/quicdial"
)

// lanUpgradeTimeout bounds how long each side waits for the direct-path
// challenge/response after an offer is sent or received.
const lanUpgradeTimeout = 10 * time.Second

// lanSwapGrace is how long a side that has swapped keeps reading its old
// primary stream, and how long the client keeps its relay carrier, so
// writes in flight on the old carrier can finish.
const lanSwapGrace = 50 * time.Millisecond

// offerLAN runs on the backend after the handshake when RegisterArgs.LAN
// is set. It registers a challenge with the LANServer, opens the LAN
// library stream (its name and the offer are sealed by the record
// layer) and sends the offer. When the LAN server has verified the
// client's connection it hands it to the session, which swaps its carrier
// to it before the client is told "ok" (LANServer.RegisterPending).
func (s *Session) offerLAN() {
	if s.lanServer == nil || s.peerID == "" {
		return
	}
	challenge := make([]byte, 32)
	if _, err := rand.Read(challenge); err != nil {
		slog.Warn("session: LAN challenge", "err", err)
		return
	}

	// The connection is the session's carrier or it is closed, in the LAN
	// server's own goroutine, before the client can be on it: it is never
	// open with no owner (formal/LANPath.tla, NoSilentPath). The backend
	// keeps its relay carrier for lanUpgradeTimeout, or until the relay
	// ends it: the client is still on the relay until "ok" reaches it,
	// however slow the LAN path is, and would read the end of the relay
	// connection as the loss of the session (🎯T97.18).
	s.lanServer.RegisterPending(s.peerID, challenge, func(stream io.ReadWriteCloser, conn *quic.Conn) bool {
		if !s.swapTransport(lanTransport(conn, stream, s.peerID), stream, lanUpgradeTimeout) {
			return false
		}
		slog.Info("session: backend upgraded to LAN", "peer", s.peerID, "addr", s.lanServer.Addr())
		return true
	})
	defer s.lanServer.UnregisterPending(s.peerID)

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
	case <-s.lanReady:
	case <-ctx.Done():
		slog.Debug("session: LAN upgrade timed out (backend)", "peer", s.peerID)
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
	// "ok" says the backend is already on this connection, so the relay
	// carrier can go once writes in flight on it have had their moment.
	if s.swapTransport(tr, control, lanSwapGrace) {
		slog.Info("session: client upgraded to LAN", "addr", offer.Addr)
	}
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

// swapTransport makes the direct LAN connection the Session's carrier and
// reports whether it did (false, with tr closed, if the session is already
// on a LAN path or has ended). The C session's keys, stream numbers and
// datagram sequence carry on unchanged (they are per session, not per
// carrier); new streams and datagrams use the LAN path, and the primary
// stream's handle moves to control. Streams already open on the old
// carrier end when it closes.
//
// The old carrier is closed keepOld after the swap, or as soon as its
// connection has ended. The close watcher reads the old primary stream
// for lanSwapGrace more (a close record the peer sent before its own
// swap arrives there) and then the new one.
func (s *Session) swapTransport(tr *transport, control io.ReadWriteCloser, keepOld time.Duration) bool {
	if tr == nil {
		return false
	}
	s.onLANMu.Lock()
	if s.onLAN || s.ctx.Err() != nil {
		s.onLANMu.Unlock()
		_ = tr.Close()
		return false
	}
	s.onLAN = true
	old := s.tr.swapCarrier(tr, s.primaryHandle, control)
	s.onLANMu.Unlock()

	s.signalLANReady()

	if old != nil {
		go func() {
			closeOld := time.NewTimer(keepOld)
			defer closeOld.Stop()
			select {
			case <-time.After(lanSwapGrace):
				// The watcher's read of the old primary stream ends and it
				// reads the stream its handle names now (RecvOnStream).
				old.unblockPrimaryReads()
				select {
				case <-closeOld.C:
				case <-old.connDone: // nil for a carrier that cannot say: the timer decides
				case <-s.ctx.Done():
				}
			case <-s.ctx.Done():
			}
			_ = old.Close()
		}()
	}
	return true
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
