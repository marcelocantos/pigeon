// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"context"
	"crypto/rand"
	"crypto/tls"
	"encoding/binary"
	"encoding/hex"
	"errors"
	"fmt"
	"io"
	"log/slog"
	"net"
	"net/http"
	"strings"
	"sync"
	"time"

	"github.com/marcelocantos/pigeon/cwire"
	"github.com/quic-go/quic-go"
	"github.com/quic-go/quic-go/http3"
	"github.com/quic-go/webtransport-go"
)

// maxMessageSize aliases the generated wire constant for relay message frames.
const maxMessageSize = MaxMessageSize

// wtSession wraps a WebTransport session to implement relaySession.
type wtSession struct {
	session *webtransport.Session
	stream  *webtransport.Stream
	writeMu sync.Mutex // serialises writes to the stream
}

type wtStreamWrapper struct {
	stream  *webtransport.Stream
	writeMu sync.Mutex
}

func (w *wtStreamWrapper) ReadMessage() ([]byte, error) { return readMessage(w.stream) }
func (w *wtStreamWrapper) WriteMessage(data []byte) error {
	w.writeMu.Lock()
	defer w.writeMu.Unlock()
	return writeMessage(w.stream, data)
}
func (w *wtStreamWrapper) Close() error {
	// Set a past read deadline to unblock any pending ReadMessage call
	// (including handleSessionGoneError waits inside the WT library).
	// This avoids hanging indefinitely when the session close signal
	// is delayed through the QUIC stack.
	_ = w.stream.SetReadDeadline(time.Unix(0, 1))
	return w.stream.Close()
}

func (w *wtStreamWrapper) CloseWrite() error {
	// Write-side STREAM FIN only. Do not SetReadDeadline: that would
	// abort the return path and break RPC-shaped CloseWrite.
	return w.stream.Close()
}

func (w *wtStreamWrapper) Reset() error {
	_ = w.stream.SetReadDeadline(time.Unix(0, 1))
	w.stream.CancelWrite(0)
	w.stream.CancelRead(0)
	return nil
}

// StopReading ends the read side only (STOP_SENDING to the sender).
func (w *wtStreamWrapper) StopReading() { w.stream.CancelRead(0) }

// WriteEnded is closed when the write side ends: closed or reset here, or
// the peer stopped reading (STOP_SENDING).
func (w *wtStreamWrapper) WriteEnded() <-chan struct{} { return w.stream.Context().Done() }

func (s *wtSession) ReadMessage() ([]byte, error) {
	return readMessage(s.stream)
}

func (s *wtSession) WriteMessage(data []byte) error {
	s.writeMu.Lock()
	defer s.writeMu.Unlock()
	return writeMessage(s.stream, data)
}

func (s *wtSession) CloseWrite() error { return s.stream.Close() }

// readFirstMessage reads one frame of at most max bytes within the
// given time (a connect's message 1, admission.go).
func (s *wtSession) readFirstMessage(max int, within time.Duration) ([]byte, error) {
	ctx, cancel := context.WithTimeout(context.Background(), within)
	defer cancel()
	return readGreeting(ctx, s.stream, max)
}

func (s *wtSession) SendDatagram(data []byte) error {
	return s.session.SendDatagram(data)
}

func (s *wtSession) ReceiveDatagram(ctx context.Context) ([]byte, error) {
	return s.session.ReceiveDatagram(ctx)
}

func (s *wtSession) AcceptStream(ctx context.Context) (readWriteCloserPair, error) {
	stream, err := s.session.AcceptStream(ctx)
	if err != nil {
		return nil, err
	}
	return &wtStreamWrapper{stream: stream}, nil
}

func (s *wtSession) OpenStream() (readWriteCloserPair, error) {
	stream, err := s.session.OpenStream()
	if err != nil {
		return nil, err
	}
	return &wtStreamWrapper{stream: stream}, nil
}

func (s *wtSession) Context() context.Context {
	return s.session.Context()
}

func (s *wtSession) Close() error {
	return s.session.CloseWithError(0, "")
}

// bearerToken extracts a relay credential from a WebTransport upgrade
// request: the "Bearer " Authorization header, or failing that the
// ?token= query parameter. Returns "" when neither is present.
//
// The query form is deprecated: a URL is logged by proxies, load
// balancers and browsers' histories, so a token in it leaks. It still
// works for clients that have nothing else, and says so (once, never
// with the token) in the relay's log.
func bearerToken(r *http.Request) string {
	const prefix = "Bearer "
	if h := r.Header.Get("Authorization"); strings.HasPrefix(h, prefix) {
		return h[len(prefix):]
	}
	token := r.URL.Query().Get("token")
	if token != "" {
		queryTokenWarning.Do(func() {
			slog.Warn("pigeon: a relay token was sent in the URL (?token=), which proxies and logs keep; send it in the Authorization header (Bearer) instead. The query form is deprecated")
		})
	}
	return token
}

// queryTokenWarning says the deprecation once a process, so a client
// that cannot change cannot fill the relay's log.
var queryTokenWarning sync.Once

// generateID generates a random 128-bit instance ID as a hex string.
func generateID() string {
	b := make([]byte, 16)
	if _, err := rand.Read(b); err != nil {
		panic("crypto/rand failed: " + err.Error())
	}
	return hex.EncodeToString(b)
}

// writeMessage writes a length-prefixed binary message to a stream.
// Format: [4-byte big-endian length][payload]
func writeMessage(stream io.Writer, data []byte) error {
	if len(data) > maxMessageSize {
		return fmt.Errorf("message too large: %d > %d", len(data), maxMessageSize)
	}
	var hdr [4]byte
	binary.BigEndian.PutUint32(hdr[:], uint32(len(data)))
	if _, err := stream.Write(hdr[:]); err != nil {
		return err
	}
	_, err := stream.Write(data)
	return err
}

// readMessage reads a length-prefixed binary message from a stream.
func readMessage(stream io.Reader) ([]byte, error) {
	var hdr [4]byte
	if _, err := io.ReadFull(stream, hdr[:]); err != nil {
		return nil, err
	}
	length := binary.BigEndian.Uint32(hdr[:])
	if length > maxMessageSize {
		// Section 4: refused before anything is allocated. A session's C core
		// aborts on this error (cwire.ErrFrameTooLarge).
		return nil, fmt.Errorf("message too large: %d > %d: %w", length, maxMessageSize, cwire.ErrFrameTooLarge)
	}
	buf := make([]byte, length)
	if _, err := io.ReadFull(stream, buf); err != nil {
		return nil, err
	}
	return buf, nil
}

// WebTransportServer provides a WebTransport relay on GET /pigeon. The
// greeting on the primary stream selects register, listen, or connect.
// Traffic is bridged bidirectionally, including datagrams.
type WebTransportServer struct {
	wtServer *webtransport.Server
	hub      *hub
	auth     Auth
	addr     string
	conn     net.PacketConn

	mu sync.Mutex
	ln *quic.EarlyListener
	tr *quic.Transport
}

// NewWebTransportServer creates a WebTransport relay server listening on addr.
// The provided TLS config is used for the QUIC/HTTP3 connection (it may use
// static certificates or a dynamic GetCertificate callback such as certmagic).
// The zero Auth means "accept all" (open relay); see BearerTokenAuth and
// MutualTLSAuth for the bundled defaults.
func NewWebTransportServer(addr string, tlsConfig *tls.Config, auth Auth) (*WebTransportServer, error) {
	return NewWebTransportServerWithHub(addr, tlsConfig, auth, newHub())
}

// NewWebTransportServerWithHub creates a WebTransport relay server that
// shares the provided hub with other server types (e.g. raw QUIC).
func NewWebTransportServerWithHub(addr string, tlsConfig *tls.Config, auth Auth, h *hub) (*WebTransportServer, error) {
	mux := http.NewServeMux()
	s := &WebTransportServer{
		hub:  h,
		auth: auth,
		addr: addr,
	}

	// Clone to avoid mutating the caller's config.
	serverTLS := tlsConfig.Clone()
	serverTLS.NextProtos = []string{http3.NextProtoH3}

	wtServer := &webtransport.Server{
		H3: &http3.Server{
			Addr:            addr,
			Handler:         mux,
			TLSConfig:       serverTLS,
			EnableDatagrams: true,
			// webtransport-go (v0.14+) refuses a QUIC connection without
			// datagrams, stream resets with partial delivery and stream
			// credit release.
			QUICConfig: &quic.Config{
				EnableDatagrams:                  true,
				EnableStreamResetPartialDelivery: true,
				RequireStreamCreditRelease:       true,
				MaxIdleTimeout:                   60 * time.Second,
				KeepAlivePeriod:                  10 * time.Second,
				HandshakeIdleTimeout:             30 * time.Second,
			},
		},
		CheckOrigin: func(r *http.Request) bool { return true },
	}
	webtransport.ConfigureHTTP3Server(wtServer.H3)
	s.wtServer = wtServer

	mux.HandleFunc("/health", HandleHealth)
	mux.HandleFunc("/status", HandleStatus)

	mux.HandleFunc("/pigeon", func(w http.ResponseWriter, r *http.Request) {
		s.handlePigeon(w, r)
	})

	return s, nil
}

// handlePigeon is the single WebTransport entry point under T45's
// remote-Listen L1 model. The primary stream's greeting decides the
// role: register / listen / connect.
func (s *WebTransportServer) handlePigeon(w http.ResponseWriter, r *http.Request) {
	// Until its greeting is read the peer is unauthenticated: it holds a
	// handshaking slot and a slot of its source's, and has
	// GreetingTimeout to send at most MaxGreetingSize bytes. The source
	// slot lasts until the key proof (register, listen) or the backend's
	// admission verdict (connect).
	lim := s.hub.lim()
	releaseSource := s.hub.sources.take(sourceKeyHostPort(r.RemoteAddr), lim.MaxPerSource)
	if releaseSource == nil {
		slog.Warn("pigeon: refusing session", "err", errRelayBusy, "reason", "source ceiling")
		w.WriteHeader(http.StatusServiceUnavailable)
		return
	}
	defer releaseSource()
	if !s.hub.handshaking.take(lim.MaxHandshaking) {
		slog.Warn("pigeon: refusing session", "err", errRelayBusy)
		w.WriteHeader(http.StatusServiceUnavailable)
		return
	}
	session, err := s.wtServer.Upgrade(w, r)
	if err != nil {
		s.hub.handshaking.release()
		slog.Error("pigeon: upgrade failed", "err", err)
		return
	}
	ctx, cancel := context.WithTimeout(session.Context(), lim.GreetingTimeout)
	stream, err := session.AcceptStream(ctx)
	var handshake []byte
	if err == nil {
		handshake, err = readGreeting(ctx, stream, lim.MaxGreetingSize)
	}
	cancel()
	s.hub.handshaking.release()
	if err != nil {
		slog.Warn("pigeon: read greeting failed", "err", err)
		session.CloseWithError(0, "failed to read greeting")
		return
	}
	dec, err := DecodeRelayGreeting(handshake)
	if err != nil {
		slog.Error("pigeon: bad handshake", "err", err)
		session.CloseWithError(0, "bad handshake")
		return
	}
	// Browser WebTransport clients can't set a greeting token but can
	// set the Authorization header; fall back to it so BearerTokenAuth
	// (which reads req.Token) works for both. See RegisterRequest.Token.
	token := dec.Token
	if token == "" {
		token = bearerToken(r)
	}
	sess := &wtSession{session: session, stream: stream}
	switch dec.Variant {
	case RelayGreetingRegister:
		s.handleRegister(r, sess, token, dec.InstanceId, releaseSource)
	case RelayGreetingListen:
		s.handleListen(r, sess, token, dec.InstanceId, releaseSource)
	case RelayGreetingConnect:
		s.handleConnect(r, sess, dec.InstanceId, releaseSource)
	default:
		slog.Error("pigeon: unknown greeting variant", "variant", dec.Variant)
		session.CloseWithError(0, "unknown greeting")
	}
}

func (s *WebTransportServer) handleRegister(r *http.Request, sess *wtSession, token, requestedID string, releaseSource func()) {
	if s.auth.VerifyRegister != nil {
		req := &RegisterRequest{
			Token:       token,
			InstanceID:  requestedID,
			TLS:         r.TLS,
			HTTPRequest: r,
		}
		if err := s.auth.VerifyRegister(r.Context(), req); err != nil {
			slog.Warn("wt register: unauthorized", "err", err)
			_ = sess.Close()
			return
		}
	}
	inst, ack, err := registerOnHub(s.hub, sess, requestedID)
	releaseSource()
	if err != nil {
		slog.Warn("wt register: refused", "err", err)
		_ = sess.Close()
		return
	}
	defer s.hub.unregister(inst)
	if err := sess.WriteMessage(ack); err != nil {
		slog.Error("register: write ID failed", "err", err)
		_ = sess.Close()
		return
	}
	slog.Info("instance registered", "id", inst.id, "transport", "webtransport")
	s.hub.serveAdmission(inst)
	<-sess.Context().Done()
	slog.Info("instance disconnected", "id", inst.id)
}

func (s *WebTransportServer) handleListen(r *http.Request, sess *wtSession, token, instanceID string, releaseSource func()) {
	if !validInstanceID(instanceID) {
		slog.Warn("wt listen: invalid instance ID", "len", len(instanceID))
		_ = sess.Close()
		return
	}
	if s.auth.VerifyRegister != nil {
		req := &RegisterRequest{
			Token:       token,
			InstanceID:  instanceID,
			TLS:         r.TLS,
			HTTPRequest: r,
		}
		if err := s.auth.VerifyRegister(r.Context(), req); err != nil {
			slog.Warn("wt listen: unauthorized", "err", err)
			_ = sess.Close()
			return
		}
	}
	inst, err := listenOnHub(s.hub, sess, instanceID)
	releaseSource()
	if err != nil {
		slog.Warn("wt listen: refused", "err", err)
		_ = sess.Close()
		return
	}
	if err := sess.WriteMessage([]byte(instanceID)); err != nil {
		slog.Error("wt listen: write ack failed", "err", err)
		_ = sess.Close()
		return
	}
	if err := s.hub.parkListen(r.Context(), inst, sess); err != nil {
		slog.Info("wt listen: park ended", "id", instanceID, "err", err)
		_ = sess.Close()
	}
}

func (s *WebTransportServer) handleConnect(r *http.Request, sess *wtSession, instanceID string, releaseSource func()) {
	if !validInstanceID(instanceID) {
		slog.Warn("wt connect: invalid instance ID", "len", len(instanceID))
		_ = sess.Close()
		return
	}
	if s.auth.VerifyConnect != nil {
		req := &ConnectRequest{
			InstanceID:  instanceID,
			TLS:         r.TLS,
			HTTPRequest: r,
		}
		if err := s.auth.VerifyConnect(r.Context(), req); err != nil {
			slog.Warn("wt connect: unauthorized", "err", err)
			_ = sess.Close()
			return
		}
	}
	inst := s.hub.get(instanceID)
	if inst == nil {
		// The same refusal as a failed admission (section 5.5).
		slog.Warn("wt connect: instance not found", "id", instanceID)
		_ = sess.session.CloseWithError(1, errConnectRefused.Error())
		return
	}
	// Admission (section 5.5): no listen is touched until the backend
	// has vouched for message 1.
	message1, err := s.hub.admitConnect(r.Context(), inst, sess)
	releaseSource()
	if err != nil {
		slog.Info("wt connect: not admitted", "id", instanceID, "err", err)
		_ = sess.session.CloseWithError(1, errConnectRefused.Error())
		return
	}
	if !s.hub.bridges.take(s.hub.lim().MaxBridges) {
		slog.Warn("wt connect: refused", "id", instanceID, "err", errRelayBusy)
		_ = sess.Close()
		return
	}
	defer s.hub.bridges.release()
	listen, err := s.hub.matchListen(r.Context(), inst)
	if err != nil {
		slog.Warn("wt connect: no listener", "id", instanceID, "err", err)
		_ = sess.Close()
		return
	}
	slog.Info("client connected", "instance", instanceID, "transport", "webtransport")
	client, backend := s.hub.tapped(&prefixedSession{relaySession: sess, first: message1}, listen)
	bridge(inst, client, backend)
}

// SetLimits sets the relay's RelayLimits; zero fields take their
// defaults. The limits live on the hub, so a QUICServer sharing this
// server's hub obeys them too. Call it before Serve.
func (s *WebTransportServer) SetLimits(l RelayLimits) {
	s.hub.setLimits(l)
}

// Hub returns the shared hub for use by other server types.
func (s *WebTransportServer) Hub() *hub {
	return s.hub
}

// Serve starts the WebTransport server using the provided PacketConn.
// Every new source address is validated with a Retry before the relay
// does any handshake work or keeps any state for it (🎯T97.7); the
// listener is otherwise what webtransport.Server.Serve builds.
func (s *WebTransportServer) Serve(conn net.PacketConn) error {
	s.conn = conn
	h3 := s.wtServer.H3
	quicConf := h3.QUICConfig.Clone()
	quicConf.EnableDatagrams = true
	quicConf.EnableStreamResetPartialDelivery = true
	quicConf.RequireStreamCreditRelease = true
	tr := &quic.Transport{Conn: conn, VerifySourceAddress: validateEverySource}
	ln, err := tr.ListenEarly(h3.TLSConfig, quicConf)
	if err != nil {
		return err
	}
	s.mu.Lock()
	s.ln, s.tr = ln, tr
	s.mu.Unlock()
	defer ln.Close()
	for {
		qconn, err := ln.Accept(context.Background())
		if err != nil {
			return err
		}
		go func() {
			if err := s.wtServer.ServeQUICConn(qconn); err != nil && !errors.Is(err, http.ErrServerClosed) {
				slog.Debug("webtransport: serve connection", "err", err)
			}
		}()
	}
}

// ListenAndServe starts the WebTransport server.
func (s *WebTransportServer) ListenAndServe() error {
	addr := s.addr
	if addr == "" {
		addr = ":443"
	}
	udpAddr, err := net.ResolveUDPAddr("udp", addr)
	if err != nil {
		return err
	}
	conn, err := net.ListenUDP("udp", udpAddr)
	if err != nil {
		return err
	}
	return s.Serve(conn)
}

// Close shuts down the server. It closes the WebTransport server and the
// underlying PacketConn (if Serve was called), releasing read goroutines
// and OS sockets held by the QUIC stack.
func (s *WebTransportServer) Close() error {
	err := s.wtServer.Close()
	s.mu.Lock()
	ln, tr := s.ln, s.tr
	s.mu.Unlock()
	if ln != nil {
		_ = ln.Close()
	}
	if tr != nil {
		_ = tr.Close()
	}
	if s.conn != nil {
		if cerr := s.conn.Close(); cerr != nil && err == nil {
			err = cerr
		}
	}
	return err
}

// Addr returns the local address the server is listening on, or nil if
// Serve/ListenAndServe has not been called.
func (s *WebTransportServer) Addr() net.Addr {
	if s.conn != nil {
		return s.conn.LocalAddr()
	}
	return nil
}
