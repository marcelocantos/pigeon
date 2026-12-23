// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"context"
	"crypto/subtle"
	"crypto/tls"
	"fmt"
	"io"
	"net/http"
	"time"

	"github.com/marcelocantos/pigeon/crypto"
	"github.com/marcelocantos/pigeon/internal/quicdial"
	"github.com/quic-go/quic-go"
	"github.com/quic-go/webtransport-go"
)

// datagrammer provides unreliable datagram send/receive on the
// underlying QUIC connection or WebTransport session.
type datagrammer interface {
	SendDatagram([]byte) error
	ReceiveDatagram(context.Context) ([]byte, error)
}

// streamOpener can open additional bidirectional streams on the
// underlying QUIC connection or WebTransport session.
type streamOpener interface {
	OpenStream() (io.ReadWriteCloser, error)
}

// streamOpenerContext is a streamOpener that can wait for stream credit:
// OpenStreamContext blocks until the peer allows another stream, ctx is
// done or the connection ends, where OpenStream fails at once when the
// peer has granted none (🎯T97.12).
type streamOpenerContext interface {
	OpenStreamContext(ctx context.Context) (io.ReadWriteCloser, error)
}

// streamAcceptor can accept incoming bidirectional streams.
type streamAcceptor interface {
	AcceptStream(context.Context) (io.ReadWriteCloser, error)
}

// deadliner can set read/write deadlines on a stream. The executor's
// pong-timeout / cutover-drain machinery uses this to bound waits.
type deadliner interface {
	SetReadDeadline(time.Time) error
	SetWriteDeadline(time.Time) error
}

// transport is a lightweight wrapper around a QUIC-backed relay
// session (raw QUIC or WebTransport) used by the Session API.
type transport struct {
	primary    io.ReadWriteCloser
	opener     streamOpener
	acceptor   streamAcceptor
	dg         datagrammer
	closer     io.Closer
	instanceID string

	// abort closes the connection with application error 0x1, the v2
	// abort (docs/protocol-v2.md section 14). nil falls back to closer.
	abort func() error

	// connDone, when set, is closed once the connection has ended, by
	// either side. nil means unknown (Session.Close then does not wait
	// for it).
	connDone <-chan struct{}

	// listenCapability is the relay-issued capability from a register
	// ack for a relay-assigned ID (empty requested ID); listens on that
	// ID present it. nil otherwise. See relayauth.go.
	listenCapability []byte

	// admitChallenge is the relay's admission challenge R from a
	// connect (admission.go), which handshake message 1 must carry. nil
	// for other roles.
	admitChallenge []byte
}

func (t *transport) OpenStream() (io.ReadWriteCloser, error) {
	return t.opener.OpenStream()
}

// OpenStreamContext opens a stream, waiting for the peer's stream credit
// until ctx is done when the carrier can; a carrier that cannot opens at
// once or fails, as OpenStream does.
func (t *transport) OpenStreamContext(ctx context.Context) (io.ReadWriteCloser, error) {
	if o, ok := t.opener.(streamOpenerContext); ok {
		return o.OpenStreamContext(ctx)
	}
	return t.opener.OpenStream()
}

func (t *transport) AcceptStream(ctx context.Context) (io.ReadWriteCloser, error) {
	return t.acceptor.AcceptStream(ctx)
}

func (t *transport) SendDatagram(data []byte) error {
	return t.dg.SendDatagram(data)
}

func (t *transport) ReceiveDatagram(ctx context.Context) ([]byte, error) {
	return t.dg.ReceiveDatagram(ctx)
}

// abortConn closes the connection with the v2 abort code (application
// error 0x1, empty reason; section 14), or plainly when the carrier has
// no abort.
func (t *transport) abortConn() error {
	if t.abort != nil {
		t.unblockPrimaryReads()
		return t.abort()
	}
	return t.Close()
}

// unblockPrimaryReads ends a read blocked on the primary stream (the
// session's close watcher). Closing a WebTransport session does not
// reliably end a pending stream read (webtransport-go waits in
// handleSessionGoneError), so a past read deadline does it.
func (t *transport) unblockPrimaryReads() {
	if d, ok := t.primary.(deadliner); ok {
		_ = d.SetReadDeadline(time.Unix(0, 1))
	}
}

func (t *transport) Close() error {
	if t.primary != nil {
		t.unblockPrimaryReads()
		_ = t.primary.Close()
	}
	if t.closer != nil {
		return t.closer.Close()
	}
	return nil
}

// relayQUICConfig is the QUIC configuration used for every relay dial
// (register, listen, connect). Datagrams enabled; keep-alive well under
// the idle timeout so parked listen connections survive while waiting
// for a client.
var relayQUICConfig = &quic.Config{
	EnableDatagrams:      true,
	MaxIdleTimeout:       60 * time.Second,
	KeepAlivePeriod:      10 * time.Second,
	HandshakeIdleTimeout: 30 * time.Second,
}

// dialRegister opens the backend's control connection. The relay holds
// it open for the instance's lifetime; it carries the relay's admit
// requests and the backend's verdicts (admission.go), never client
// traffic. The relay assigns (or echoes) the instance ID,
// returned in transport.instanceID. Each accepted client rides its own
// listen connection (dialListen), not this one. See docs/DESIGN.md §3 L1.
//
// A non-empty c.InstanceID must be derived from identity, which answers
// the relay's ownership challenge (relayauth.go). With an empty
// c.InstanceID the relay assigns an ID and a listen capability, returned
// in transport.listenCapability; identity may be nil.
func dialRegister(ctx context.Context, relayURL string, c Config, identity crypto.Identity) (*transport, error) {
	WakeRelay(ctx, relayURL, c)
	if c.WebTransport {
		return dialRegisterWebTransport(ctx, relayURL, c, identity)
	}
	conn, stream, err := dialRelayQUIC(ctx, relayURL, c)
	if err != nil {
		return nil, fmt.Errorf("register: %w", err)
	}
	cs := conn.ConnectionState().TLS
	id, capability, err := registerHandshake(stream, c, identity, &cs)
	if err != nil {
		conn.CloseWithError(0, "register handshake")
		return nil, err
	}
	tr := quicTransport(conn, stream, id)
	tr.listenCapability = capability
	return tr, nil
}

// registerHandshake runs the register greeting, the ownership proof (for
// a requested ID) and the ack on the primary stream. cs is the relay
// connection's TLS state, whose exporter the proof is bound to. Returns
// the assigned instance ID and, for a relay-assigned ID, the listen
// capability.
func registerHandshake(stream io.ReadWriter, c Config, identity crypto.Identity, cs *tls.ConnectionState) (string, []byte, error) {
	if err := writeMessage(stream, EncodeRelayGreetingRegister(c.Token, c.InstanceID)); err != nil {
		return "", nil, fmt.Errorf("register: handshake: %w", err)
	}
	if c.InstanceID != "" {
		binding, err := relayAuthBinding(cs)
		if err != nil {
			return "", nil, fmt.Errorf("register: %w", err)
		}
		cred := relayCredential{identity: identity}
		if err := answerRelayChallenge(stream, relayAuthRoleRegister, c.InstanceID, cred, binding); err != nil {
			return "", nil, fmt.Errorf("register: %w", err)
		}
	}
	ack, err := readMessage(stream)
	if err != nil {
		return "", nil, fmt.Errorf("register: read ID: %w", err)
	}
	id, capability, err := splitRegisterAck(ack, c.InstanceID)
	if err != nil {
		return "", nil, fmt.Errorf("register: %w", err)
	}
	return id, capability, nil
}

// listenHandshake runs the listen greeting, the ownership proof and the
// ack on the primary stream. cs is the relay connection's TLS state,
// whose exporter the proof is bound to.
func listenHandshake(stream io.ReadWriter, instanceID string, c Config, cred relayCredential, cs *tls.ConnectionState) error {
	binding, err := relayAuthBinding(cs)
	if err != nil {
		return fmt.Errorf("listen: %w", err)
	}
	if err := writeMessage(stream, EncodeRelayGreetingListen(c.Token, instanceID)); err != nil {
		return fmt.Errorf("listen: handshake: %w", err)
	}
	if err := answerRelayChallenge(stream, relayAuthRoleListen, instanceID, cred, binding); err != nil {
		return fmt.Errorf("listen: %w", err)
	}
	ack, err := readMessage(stream)
	if err != nil {
		return fmt.Errorf("listen: read ack: %w", err)
	}
	return checkListenAck(ack, instanceID)
}

// checkListenAck refuses a listen ack that is not the ID the listen asked
// for: the relay echoes it, and only it.
func checkListenAck(ack []byte, instanceID string) error {
	if subtle.ConstantTimeCompare(ack, []byte(instanceID)) != 1 {
		return fmt.Errorf("listen: ack names a different instance ID than the one requested")
	}
	return nil
}

// dialListen parks a fresh QUIC connection as an available slot for the
// instance. The relay matches the next arriving client to it and bridges
// the two connections end-to-end; the returned transport then carries
// that one client's session. The backend keeps several of these
// outstanding (see Listener's listen pool) so clients never wait. cred
// answers the relay's ownership challenge: the identity for a key-derived
// ID, or the register ack's listen capability for a relay-assigned one.
func dialListen(ctx context.Context, relayURL, instanceID string, c Config, cred relayCredential) (*transport, error) {
	if c.WebTransport {
		return dialListenWebTransport(ctx, relayURL, instanceID, c, cred)
	}
	conn, stream, err := dialRelayQUIC(ctx, relayURL, c)
	if err != nil {
		return nil, fmt.Errorf("listen: %w", err)
	}
	cs := conn.ConnectionState().TLS
	if err := listenHandshake(stream, instanceID, c, cred, &cs); err != nil {
		conn.CloseWithError(0, "listen handshake")
		return nil, err
	}
	return quicTransport(conn, stream, instanceID), nil
}

// dialInitiator connects to a registered peer through the relay and
// reads the relay's admission challenge (docs/protocol-v2.md section
// 5.5), returned in transport.admitChallenge. The bridge is not live
// yet: the caller sends handshake message 1 carrying the challenge, and
// the relay bridges only once the backend admits it. A refused connect
// shows as the connection closing before message 2.
func dialInitiator(ctx context.Context, relayURL, instanceID string, c Config) (*transport, error) {
	WakeRelay(ctx, relayURL, c)
	if c.WebTransport {
		return dialInitiatorWebTransport(ctx, relayURL, instanceID, c)
	}
	conn, stream, err := dialRelayQUIC(ctx, relayURL, c)
	if err != nil {
		return nil, fmt.Errorf("connect to %s: %w", instanceID, err)
	}
	challenge, err := connectHandshake(stream, instanceID)
	if err != nil {
		conn.CloseWithError(0, "connect handshake")
		return nil, err
	}
	tr := quicTransport(conn, stream, instanceID)
	tr.admitChallenge = challenge
	return tr, nil
}

// connectHandshake writes connect:<id> and reads the relay's admission
// challenge, which must be exactly admitChallengeLen bytes.
func connectHandshake(stream io.ReadWriter, instanceID string) ([]byte, error) {
	if err := writeMessage(stream, EncodeRelayGreetingConnect(instanceID)); err != nil {
		return nil, fmt.Errorf("connect: handshake: %w", err)
	}
	challenge, err := readMessage(stream)
	if err != nil {
		return nil, fmt.Errorf("connect: read admission challenge: %w", err)
	}
	if len(challenge) != admitChallengeLen {
		return nil, fmt.Errorf("connect: admission challenge is %d bytes, want %d", len(challenge), admitChallengeLen)
	}
	return challenge, nil
}

// dialRelayQUIC dials the relay over raw QUIC and opens the primary
// stream that carries the greeting. Shared by all three roles.
func dialRelayQUIC(ctx context.Context, relayURL string, c Config) (*quic.Conn, *quic.Stream, error) {
	addr, err := quicAddr(relayURL, c)
	if err != nil {
		return nil, nil, err
	}
	conn, err := quicdial.DialAddr(ctx, addr, quicTLSConfig(c), relayQUICConfig, false)
	if err != nil {
		return nil, nil, fmt.Errorf("quic dial: %w", err)
	}
	stream, err := conn.OpenStream()
	if err != nil {
		conn.CloseWithError(0, "open stream")
		return nil, nil, fmt.Errorf("open stream: %w", err)
	}
	return conn, stream, nil
}

func quicTransport(conn *quic.Conn, stream *quic.Stream, instanceID string) *transport {
	return &transport{
		primary:    stream,
		opener:     quicOpener{conn},
		acceptor:   quicAcceptor{conn},
		dg:         conn,
		closer:     quicCloser{conn},
		instanceID: instanceID,
		abort:      func() error { return conn.CloseWithError(abortErrorCode, "") },
		connDone:   conn.Context().Done(),
	}
}

func dialRegisterWebTransport(ctx context.Context, relayURL string, c Config, identity crypto.Identity) (*transport, error) {
	session, stream, err := dialRelayWebTransport(ctx, relayURL, c)
	if err != nil {
		return nil, fmt.Errorf("register: %w", err)
	}
	cs := session.SessionState().ConnectionState.TLS
	id, capability, err := registerHandshake(stream, c, identity, &cs)
	if err != nil {
		session.CloseWithError(0, "register handshake")
		return nil, err
	}
	tr := wtTransport(session, stream, id)
	tr.listenCapability = capability
	return tr, nil
}

func dialListenWebTransport(ctx context.Context, relayURL, instanceID string, c Config, cred relayCredential) (*transport, error) {
	session, stream, err := dialRelayWebTransport(ctx, relayURL, c)
	if err != nil {
		return nil, fmt.Errorf("listen: %w", err)
	}
	cs := session.SessionState().ConnectionState.TLS
	if err := listenHandshake(stream, instanceID, c, cred, &cs); err != nil {
		session.CloseWithError(0, "listen handshake")
		return nil, err
	}
	return wtTransport(session, stream, instanceID), nil
}

func dialInitiatorWebTransport(ctx context.Context, relayURL, instanceID string, c Config) (*transport, error) {
	session, stream, err := dialRelayWebTransport(ctx, relayURL, c)
	if err != nil {
		return nil, fmt.Errorf("connect to %s: %w", instanceID, err)
	}
	challenge, err := connectHandshake(stream, instanceID)
	if err != nil {
		session.CloseWithError(0, "connect handshake")
		return nil, err
	}
	tr := wtTransport(session, stream, instanceID)
	tr.admitChallenge = challenge
	return tr, nil
}

// dialAddrEarly is the WebTransport dialer's QUIC dial: the 0-RTT dial
// it would use by default, with the loopback bind of package quicdial.
func dialAddrEarly(ctx context.Context, addr string, tlsConf *tls.Config, conf *quic.Config) (*quic.Conn, error) {
	return quicdial.DialAddr(ctx, addr, tlsConf, conf, true)
}

// dialRelayWebTransport opens a WebTransport session to the relay's
// single /pigeon endpoint and opens the primary stream that carries the
// greeting. The token rides both the greeting (consumed by
// BearerTokenAuth) and the Authorization header (for browser clients
// that can only set the latter).
func dialRelayWebTransport(ctx context.Context, relayURL string, c Config) (*webtransport.Session, *webtransport.Stream, error) {
	tlsConfig := c.TLS
	if tlsConfig == nil {
		tlsConfig = &tls.Config{}
	}
	d := webtransport.Transport{TLSClientConfig: tlsConfig, DialAddr: dialAddrEarly}
	hdr := http.Header{}
	if c.Token != "" {
		hdr.Set("Authorization", "Bearer "+c.Token)
	}
	_, session, err := d.Dial(ctx, relayURL+"/pigeon", hdr)
	if err != nil {
		return nil, nil, err
	}
	stream, err := session.OpenStream()
	if err != nil {
		session.CloseWithError(0, "open stream")
		return nil, nil, fmt.Errorf("open stream: %w", err)
	}
	return session, stream, nil
}

func wtTransport(session *webtransport.Session, stream *webtransport.Stream, instanceID string) *transport {
	return &transport{
		primary:    stream,
		opener:     wtOpener{session},
		acceptor:   wtAcceptor{session},
		dg:         &wtDatagrammer{session: session},
		closer:     wtCloser{session},
		instanceID: instanceID,
		abort:      func() error { return session.CloseWithError(abortErrorCode, "") },
		connDone:   session.Context().Done(),
	}
}

// wtDatagrammer adapts a webtransport.Session to the datagrammer interface.
type wtDatagrammer struct {
	session *webtransport.Session
}

func (w *wtDatagrammer) SendDatagram(data []byte) error {
	return w.session.SendDatagram(data)
}

func (w *wtDatagrammer) ReceiveDatagram(ctx context.Context) ([]byte, error) {
	return w.session.ReceiveDatagram(ctx)
}
