// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"context"
	"crypto/tls"
	"fmt"
	"log/slog"
	"net"
	"sync"
	"time"

	"github.com/quic-go/quic-go"
)

// pigeonALPN is the ALPN protocol identifier for raw QUIC pigeon connections.
const pigeonALPN = "pigeon"

// quicSession wraps a raw QUIC connection to implement relaySession.
type quicSession struct {
	conn    *quic.Conn
	stream  *quic.Stream
	writeMu sync.Mutex // serialises writes to the stream
}

// quicStreamWrapper wraps a quic.Stream as a readWriteCloserPair.
type quicStreamWrapper struct {
	stream  *quic.Stream
	writeMu sync.Mutex
}

func (w *quicStreamWrapper) ReadMessage() ([]byte, error) { return readMessage(w.stream) }
func (w *quicStreamWrapper) WriteMessage(data []byte) error {
	w.writeMu.Lock()
	defer w.writeMu.Unlock()
	return writeMessage(w.stream, data)
}
func (w *quicStreamWrapper) Close() error { return w.stream.Close() }

func (w *quicStreamWrapper) CloseWrite() error { return w.stream.Close() }

func (w *quicStreamWrapper) Reset() error {
	w.stream.CancelWrite(0)
	w.stream.CancelRead(0)
	return nil
}

// StopReading ends the read side only (STOP_SENDING to the sender).
func (w *quicStreamWrapper) StopReading() { w.stream.CancelRead(0) }

// WriteEnded is closed when the write side ends: closed or reset here, or
// the peer stopped reading (STOP_SENDING).
func (w *quicStreamWrapper) WriteEnded() <-chan struct{} { return w.stream.Context().Done() }

func (s *quicSession) ReadMessage() ([]byte, error) {
	return readMessage(s.stream)
}

func (s *quicSession) WriteMessage(data []byte) error {
	s.writeMu.Lock()
	defer s.writeMu.Unlock()
	return writeMessage(s.stream, data)
}

func (s *quicSession) CloseWrite() error { return s.stream.Close() }

// readFirstMessage reads one frame of at most max bytes within the
// given time (a connect's message 1, admission.go).
func (s *quicSession) readFirstMessage(max int, within time.Duration) ([]byte, error) {
	ctx, cancel := context.WithTimeout(context.Background(), within)
	defer cancel()
	return readGreeting(ctx, s.stream, max)
}

func (s *quicSession) SendDatagram(data []byte) error {
	return s.conn.SendDatagram(data)
}

func (s *quicSession) ReceiveDatagram(ctx context.Context) ([]byte, error) {
	return s.conn.ReceiveDatagram(ctx)
}

func (s *quicSession) AcceptStream(ctx context.Context) (readWriteCloserPair, error) {
	stream, err := s.conn.AcceptStream(ctx)
	if err != nil {
		return nil, err
	}
	return &quicStreamWrapper{stream: stream}, nil
}

func (s *quicSession) OpenStream() (readWriteCloserPair, error) {
	stream, err := s.conn.OpenStream()
	if err != nil {
		return nil, err
	}
	return &quicStreamWrapper{stream: stream}, nil
}

func (s *quicSession) Context() context.Context {
	return s.conn.Context()
}

func (s *quicSession) Close() error {
	return s.conn.CloseWithError(0, "")
}

// QUICServer provides a raw QUIC relay for native clients. It shares a
// hub with the WebTransport server so that a raw QUIC backend can talk
// to a WebTransport browser client and vice versa.
type QUICServer struct {
	hub       *hub
	auth      Auth
	addr      string
	listener  *quic.Listener
	conn      net.PacketConn
	tlsConfig *tls.Config
	// Tunnel, when set before Serve, names the real peer behind each
	// connection that arrives through the TCP tunnel, so the per-source
	// limit counts that peer and not the relay's own address.
	Tunnel *TunnelSources
}

// NewQUICServer creates a raw QUIC relay server. The hub is shared with
// a WebTransport server so instances are visible to both protocols. The
// zero Auth means "accept all" (open relay); see BearerTokenAuth and
// MutualTLSAuth for the bundled defaults.
func NewQUICServer(addr string, tlsConfig *tls.Config, auth Auth, h *hub) *QUICServer {
	return &QUICServer{
		hub:  h,
		auth: auth,
		addr: addr,
	}
}

// ServeWithTLS starts the QUIC server on the provided PacketConn with
// the given TLS config.
func (s *QUICServer) ServeWithTLS(conn net.PacketConn, tlsConfig *tls.Config) error {
	s.conn = conn

	serverTLS := tlsConfig.Clone()
	serverTLS.NextProtos = []string{pigeonALPN}

	// Every new source address is validated with a Retry before the
	// relay does any handshake work or keeps any state for it, so a
	// spoofed source can neither load the relay nor make it amplify
	// traffic at someone else (🎯T97.7).
	tr := &quic.Transport{Conn: conn, VerifySourceAddress: validateEverySource}
	ln, err := tr.Listen(serverTLS, &quic.Config{
		EnableDatagrams:      true,
		MaxIdleTimeout:       60 * time.Second,
		KeepAlivePeriod:      10 * time.Second,
		HandshakeIdleTimeout: 30 * time.Second,
	})
	if err != nil {
		return fmt.Errorf("quic listen: %w", err)
	}
	s.listener = ln

	return s.acceptLoop()
}

// ListenAndServe starts the QUIC server on the configured address.
func (s *QUICServer) ListenAndServe(tlsConfig *tls.Config) error {
	addr := s.addr
	if addr == "" {
		addr = ":4433"
	}
	udpAddr, err := net.ResolveUDPAddr("udp", addr)
	if err != nil {
		return err
	}
	conn, err := net.ListenUDP("udp", udpAddr)
	if err != nil {
		return err
	}
	return s.ServeWithTLS(conn, tlsConfig)
}

func (s *QUICServer) acceptLoop() error {
	for {
		conn, err := s.listener.Accept(context.Background())
		if err != nil {
			return fmt.Errorf("quic accept: %w", err)
		}
		go s.handleConnection(conn)
	}
}

func (s *QUICServer) handleConnection(conn *quic.Conn) {
	// Until its greeting is read the peer is unauthenticated: it holds a
	// handshaking slot and a slot of its source's, and has
	// GreetingTimeout to send at most MaxGreetingSize bytes. The source
	// slot lasts until the key proof (register, listen) or the backend's
	// admission verdict (connect).
	lim := s.hub.lim()
	releaseSource := s.hub.sources.take(sourceKey(s.Tunnel.resolve(conn.RemoteAddr())), lim.MaxPerSource)
	if releaseSource == nil {
		slog.Warn("quic: refusing connection", "err", errRelayBusy, "reason", "source ceiling")
		conn.CloseWithError(1, "relay at capacity")
		return
	}
	defer releaseSource()
	if !s.hub.handshaking.take(lim.MaxHandshaking) {
		slog.Warn("quic: refusing connection", "err", errRelayBusy)
		conn.CloseWithError(1, "relay at capacity")
		return
	}
	ctx, cancel := context.WithTimeout(conn.Context(), lim.GreetingTimeout)
	stream, err := conn.AcceptStream(ctx)
	var handshake []byte
	if err == nil {
		handshake, err = readGreeting(ctx, stream, lim.MaxGreetingSize)
	}
	cancel()
	s.hub.handshaking.release()
	if err != nil {
		slog.Warn("quic: read greeting failed", "err", err)
		conn.CloseWithError(1, "failed to read greeting")
		return
	}
	dec, err := DecodeRelayGreeting(handshake)
	if err != nil {
		slog.Error("quic: bad handshake", "err", err)
		conn.CloseWithError(1, "bad handshake")
		return
	}
	sess := &quicSession{conn: conn, stream: stream}
	switch dec.Variant {
	case RelayGreetingRegister:
		s.handleRegister(conn, sess, dec.Token, dec.InstanceId, releaseSource)
	case RelayGreetingListen:
		s.handleListen(conn, sess, dec.Token, dec.InstanceId, releaseSource)
	case RelayGreetingConnect:
		s.handleConnect(conn, sess, dec.InstanceId, releaseSource)
	default:
		slog.Error("quic: unknown greeting variant", "variant", dec.Variant)
		conn.CloseWithError(1, "unknown greeting")
	}
}

func (s *QUICServer) handleRegister(conn *quic.Conn, sess *quicSession, token, requestedID string, releaseSource func()) {
	if s.auth.VerifyRegister != nil {
		tlsState := conn.ConnectionState().TLS
		req := &RegisterRequest{
			Token:      token,
			InstanceID: requestedID,
			TLS:        &tlsState,
			QUICConn:   conn,
		}
		if err := s.auth.VerifyRegister(conn.Context(), req); err != nil {
			slog.Warn("quic register: unauthorized", "err", err)
			conn.CloseWithError(1, "unauthorized")
			return
		}
	}
	inst, ack, err := registerOnHub(s.hub, sess, requestedID)
	releaseSource()
	if err != nil {
		slog.Warn("quic register: refused", "err", err)
		conn.CloseWithError(1, "register refused")
		return
	}
	defer s.hub.unregister(inst)
	if err := sess.WriteMessage(ack); err != nil {
		slog.Error("quic register: write ID failed", "err", err)
		conn.CloseWithError(1, "failed to write ID")
		return
	}
	slog.Info("instance registered", "id", inst.id, "transport", "quic")
	s.hub.serveAdmission(inst)
	<-conn.Context().Done()
	slog.Info("instance disconnected", "id", inst.id)
}

func (s *QUICServer) handleListen(conn *quic.Conn, sess *quicSession, token, instanceID string, releaseSource func()) {
	if !validInstanceID(instanceID) {
		slog.Warn("quic listen: invalid instance ID", "len", len(instanceID))
		conn.CloseWithError(1, "invalid instance ID")
		return
	}
	if s.auth.VerifyRegister != nil {
		tlsState := conn.ConnectionState().TLS
		req := &RegisterRequest{
			Token:      token,
			InstanceID: instanceID,
			TLS:        &tlsState,
			QUICConn:   conn,
		}
		if err := s.auth.VerifyRegister(conn.Context(), req); err != nil {
			slog.Warn("quic listen: unauthorized", "err", err)
			conn.CloseWithError(1, "unauthorized")
			return
		}
	}
	inst, err := listenOnHub(s.hub, sess, instanceID)
	releaseSource()
	if err != nil {
		slog.Warn("quic listen: refused", "err", err)
		conn.CloseWithError(1, "listen refused")
		return
	}
	if err := sess.WriteMessage([]byte(instanceID)); err != nil {
		slog.Error("quic listen: write ack failed", "err", err)
		conn.CloseWithError(1, "write ack failed")
		return
	}
	if err := s.hub.parkListen(conn.Context(), inst, sess); err != nil {
		slog.Info("quic listen: park ended", "id", instanceID, "err", err)
		conn.CloseWithError(0, "")
	}
}

func (s *QUICServer) handleConnect(conn *quic.Conn, sess *quicSession, instanceID string, releaseSource func()) {
	if !validInstanceID(instanceID) {
		slog.Warn("quic connect: invalid instance ID", "len", len(instanceID))
		conn.CloseWithError(1, "invalid instance ID")
		return
	}
	if s.auth.VerifyConnect != nil {
		tlsState := conn.ConnectionState().TLS
		req := &ConnectRequest{
			InstanceID: instanceID,
			TLS:        &tlsState,
			QUICConn:   conn,
		}
		if err := s.auth.VerifyConnect(conn.Context(), req); err != nil {
			slog.Warn("quic connect: unauthorized", "err", err)
			conn.CloseWithError(1, "unauthorized")
			return
		}
	}
	inst := s.hub.get(instanceID)
	if inst == nil {
		// The same refusal as a failed admission (section 5.5).
		slog.Warn("quic connect: instance not found", "id", instanceID)
		conn.CloseWithError(1, errConnectRefused.Error())
		return
	}
	// Admission (section 5.5): no listen is touched until the backend
	// has vouched for message 1.
	message1, err := s.hub.admitConnect(conn.Context(), inst, sess)
	releaseSource()
	if err != nil {
		slog.Info("quic connect: not admitted", "id", instanceID, "err", err)
		conn.CloseWithError(1, errConnectRefused.Error())
		return
	}
	if !s.hub.bridges.take(s.hub.lim().MaxBridges) {
		slog.Warn("quic connect: refused", "id", instanceID, "err", errRelayBusy)
		conn.CloseWithError(1, "relay at capacity")
		return
	}
	defer s.hub.bridges.release()
	listen, err := s.hub.matchListen(conn.Context(), inst)
	if err != nil {
		slog.Warn("quic connect: no listener", "id", instanceID, "err", err)
		conn.CloseWithError(1, "no listener")
		return
	}
	slog.Info("client connected", "instance", instanceID, "transport", "quic")
	client, backend := s.hub.tapped(&prefixedSession{relaySession: sess, first: message1}, listen)
	bridge(inst, client, backend)
}

// validateEverySource is quic.Transport.VerifySourceAddress for the
// relay's listeners: every connection attempt from an address not yet
// validated gets a Retry first (🎯T97.7).
func validateEverySource(net.Addr) bool { return true }

// Close shuts down the QUIC server. It closes the listener and the
// underlying PacketConn (if ServeWithTLS was called), releasing the
// quic-go transport's read goroutines and OS sockets.
func (s *QUICServer) Close() error {
	var err error
	if s.listener != nil {
		err = s.listener.Close()
	}
	if s.conn != nil {
		if cerr := s.conn.Close(); cerr != nil && err == nil {
			err = cerr
		}
	}
	return err
}

// Addr returns the local address the server is listening on, or nil if
// not yet started.
func (s *QUICServer) Addr() net.Addr {
	if s.conn != nil {
		return s.conn.LocalAddr()
	}
	return nil
}
