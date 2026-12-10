// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"bytes"
	"context"
	"crypto/subtle"
	"crypto/tls"
	"errors"
	"fmt"
	"io"
	"log/slog"
	"sync"
	"sync/atomic"
	"time"
	"unicode/utf8"
	"unsafe"

	"github.com/marcelocantos/pigeon/crypto"
	"github.com/marcelocantos/pigeon/cwire"
)

const (
	// listenPoolSize is how many listen connections the backend keeps
	// parked at the relay (see docs/DESIGN.md §3 L1). Each is an idle
	// QUIC connection awaiting a client; the pool bounds how many
	// clients can be mid-handshake concurrently. When all slots are
	// busy, the relay blocks the next client until a worker frees up
	// and re-parks.
	listenPoolSize = 4

	// listenRetryBackoff paces re-dials after a transient listen dial
	// failure (relay briefly unavailable) so a flapping relay doesn't
	// spin the pool.
	listenRetryBackoff = 500 * time.Millisecond

	// closeLinger bounds how long Session.Close waits before it closes
	// the connection, so that its close record is not lost: a QUIC stack
	// discards stream data its application has not read yet when the
	// connection closes, so closing at once could leave the relay
	// without the record, and the peer would see a lost session. The
	// side that closes first waits for the peer's answering close record
	// (or the end of the primary stream); the side that answers waits
	// for the relay to close the connection, which it does once the
	// first side has gone.
	closeLinger = time.Second

	// DefaultHandshakeDeadline bounds the session handshake, including
	// the confirm record (docs/protocol-v2.md section 14): on the
	// backend from the first byte of message 1, on the client from the
	// relay's admission challenge.
	DefaultHandshakeDeadline = 10 * time.Second

	// MaxRouteLen is the longest ConnectArgs.Route, in bytes.
	MaxRouteLen = cwire.MaxRoute

	// MaxStreamNameLen is the longest stream name, in bytes.
	MaxStreamNameLen = 64
)

// handshakeDeadlineNs is the handshake deadline in nanoseconds:
// DefaultHandshakeDeadline unless a test shortens it.
var handshakeDeadlineNs atomic.Int64

func init() { handshakeDeadlineNs.Store(int64(DefaultHandshakeDeadline)) }

func handshakeDeadline() time.Duration { return time.Duration(handshakeDeadlineNs.Load()) }

// Errors of the session layer. A verified close record ends a stream
// with io.EOF; every other ending is one of the errors below.
var (
	// ErrHandshake: the session handshake failed. The peer is told
	// nothing (section 14).
	ErrHandshake = cwire.ErrHandshake
	// ErrUnknownPeer (backend): no pairing record for the client.
	ErrUnknownPeer = cwire.ErrUnknownPeer
	// ErrStreamTruncated: the stream ended without a close record.
	ErrStreamTruncated = cwire.ErrStreamTruncated
	// ErrStreamReset: the stream was reset by the peer or the relay.
	ErrStreamReset = cwire.ErrStreamReset
	// ErrSessionAborted: a record failed authentication or broke the
	// protocol, and the session aborted (section 14).
	ErrSessionAborted = cwire.ErrSessionAborted
	// ErrStreamName: the name is not 1..64 bytes of UTF-8 without 0x00.
	ErrStreamName = cwire.ErrStreamName

	// How a session ended, as Session.Err reports it (section 13).

	// ErrPeerClosed: the peer ended the session with its verified close
	// record. This is the clean end.
	ErrPeerClosed = errors.New("pigeon: session closed by the peer")
	// ErrSessionLost: the connection ended without the peer's close
	// record. The peer may still be alive; reconnect to find out.
	ErrSessionLost = cwire.ErrSessionLost
	// ErrSessionClosed: this side called Session.Close first.
	ErrSessionClosed = errors.New("pigeon: session closed locally")

	// ErrAdmissionEnded (Listener.Accept, PairingListener.Accept): the
	// register control stream ended, so the relay can no longer ask this
	// backend to admit a connect and nothing would ever be matched to a
	// parked listen. The Listener is closed; register again.
	ErrAdmissionEnded = errors.New("pigeon: admission ended: the relay can no longer admit connects for this instance")
)

// RegisterArgs configures a backend's listener.
type RegisterArgs struct {
	// Identity is the backend's long-term static key. The instance ID
	// this backend serves is derived from Identity.PublicKey(), and the
	// session handshake proves it holds the private key.
	Identity crypto.Identity

	// Pairing returns the stored pairing record for a connecting client.
	// peerInstanceID is InstanceID of the client's static key, which the
	// handshake has authenticated; it is never read from the wire.
	// Return (nil, err) to refuse the client. The record must be a
	// responder record for that client (its PeerStaticPublic is checked
	// against the authenticated key).
	Pairing func(peerInstanceID string) (*crypto.PairingRecord, error)

	// Discover, if set, makes this node answer route-enumeration requests
	// (Session.Enumerate) from accepted clients (🎯T44.3). It returns the
	// routes visible to the given client — the node's discovery policy.
	// clientID is the peer's instance ID. nil disables discovery.
	Discover func(clientID string) ([]RouteEntry, error)

	// Relay is the relay URL (e.g. "https://relay.example.com").
	Relay string

	// TLS is the TLS configuration for the relay connection. nil ⇒ the
	// system roots and a hostname check against the relay URL's host
	// (🎯T72.2), checked before the greeting (and any bearer token) is
	// sent. For a private or self-signed relay set RootCAs; skipping
	// verification takes an explicit InsecureSkipVerify.
	TLS *tls.Config

	// Token is an optional bearer token presented to the relay.
	Token string

	// Datagrams declares the named datagram channels available on each
	// accepted Session, mapped to their pre-agreed channel IDs. Both
	// peers must declare the same map. Channel ID 0 is reserved; at most
	// 16 channels, names 1..63 bytes.
	Datagrams map[string]uint64

	// Streams, if non-empty, is the allowlist of application stream
	// names this Session will AcceptStream. A peer OpenStream of an
	// undeclared name is reset immediately (no rendezvous window).
	// Library streams (discovery, LAN, go-away) are handled internally.
	// Empty means any name may rendezvous, subject to the per-name
	// buffer cap (DefaultMaxBufferedStreams) and timeout
	// (DefaultStreamRendezvous). See STABILITY.md.
	Streams []string

	// LAN, if set, makes each accepted Session advertise a direct-path
	// offer after the handshake (🎯T48). Clients that set
	// ConnectArgs.PreferLAN dial NewLANServer, verify via
	// challenge/response, and the Session swaps its carrier from the
	// relay to the LAN connection. nil disables LAN advertisement.
	LAN *LANServer

	// WebTransport forces WebTransport (HTTP/3) instead of raw QUIC
	// for the register/listen dials. The peer must use the same carrier
	// (ConnectArgs.WebTransport) against a WebTransportServer.
	WebTransport bool
}

// ConnectArgs configures a client-side connection to a paired backend.
type ConnectArgs struct {
	// Record is the pairing record stored after pairing with the backend
	// (role initiator). Connect dials connect:<Record.PeerInstanceID>.
	Record *crypto.PairingRecord

	// Identity is the client's long-term static key: the one the record
	// was made for (Record.LocalStaticPublic).
	Identity crypto.Identity

	// Route is an optional sub-address selecting a service under a
	// multi-service backend node (🎯T44.2): 0..128 bytes of UTF-8 with no
	// 0x00. Empty selects the node's default service. It travels only
	// inside the encrypted handshake, so the relay never sees it. The
	// accepted backend Session exposes it via Session.Route(). Multiple
	// Connect calls with one Record and different routes yield
	// independent concurrent Sessions.
	Route string

	// Relay is the relay URL. Empty ⇒ Record.RelayURL.
	Relay string

	// TLS is the TLS configuration for the relay connection. nil ⇒ the
	// system roots and a hostname check against the relay URL's host
	// (🎯T72.2), checked before the greeting (and any bearer token) is
	// sent. For a private or self-signed relay set RootCAs; skipping
	// verification takes an explicit InsecureSkipVerify.
	TLS *tls.Config

	// Token is an optional bearer token presented to the relay.
	Token string

	// Datagrams declares the named datagram channels (see RegisterArgs.Datagrams).
	Datagrams map[string]uint64

	// Streams is this side's AcceptStream allowlist (see RegisterArgs.Streams).
	Streams []string

	// PreferLAN opts into automatic LAN upgrade (🎯T48). When the backend
	// advertises a LAN address over the encrypted control stream, the
	// client dials it, checks the advertised certificate hash, answers
	// the challenge, and swaps the Session carrier to the direct path.
	// No-op if the backend did not set RegisterArgs.LAN or the dial fails
	// (the session stays on the relay).
	PreferLAN bool

	// LANTLS is the TLS config for the direct LAN dial. nil ⇒ the
	// server's self-signed certificate is accepted only if its SHA-256
	// matches the hash in the backend's (end-to-end encrypted) offer.
	LANTLS *tls.Config

	// WebTransport forces WebTransport (HTTP/3) instead of raw QUIC
	// for the connect dial. Must match the backend's RegisterArgs.WebTransport.
	WebTransport bool
}

// Listener is the backend-side acceptor for paired clients. Under the
// remote-Listen L1 model (docs/DESIGN.md §3), it holds one register
// control connection open for the instance's lifetime and keeps a pool
// of listen connections parked at the relay. The relay matches each
// arriving client to a parked listen and bridges the two QUIC
// connections end-to-end, so every accepted Session rides its own pipe.
type Listener struct {
	args       *RegisterArgs
	control    *transport
	instanceID string
	relay      string
	cfg        Config
	cred       relayCredential // answers the relay's listen challenge

	ctx    context.Context
	cancel context.CancelFunc

	mu     sync.Mutex
	parked map[*transport]struct{} // listen conns not yet owned by a Session

	accepted chan acceptResult

	// admissionEnded is closed when serveBackendAdmission returned while
	// the Listener was open, with admissionErr set first.
	admissionEnded chan struct{}
	admissionErr   error

	closeOnce sync.Once
}

type acceptResult struct {
	session *Session
	err     error
}

// Register publishes a backend on the relay and returns a Listener that
// yields one Session per accepted client. Each client runs the protocol
// v2 session handshake (docs/protocol-v2.md section 10): the backend
// finds its pairing record by the client's authenticated static key,
// and the Session exists only after the client's confirm record
// verifies. Pairing new devices is a separate ceremony on a pairing
// pipe (package pairing).
func Register(ctx context.Context, args *RegisterArgs) (*Listener, string, error) {
	if args == nil {
		return nil, "", fmt.Errorf("pigeon.Register: args is nil")
	}
	if args.Relay == "" {
		return nil, "", fmt.Errorf("pigeon.Register: Relay is required")
	}
	if args.Identity == nil || args.Pairing == nil {
		return nil, "", fmt.Errorf("pigeon.Register: Identity and Pairing are required")
	}
	if err := validateDatagrams(args.Datagrams); err != nil {
		return nil, "", fmt.Errorf("pigeon.Register: %w", err)
	}

	cfg := Config{
		TLS:          args.TLS, // nil ⇒ system roots (quicTLSConfig)
		Token:        args.Token,
		WebTransport: args.WebTransport,
		InstanceID:   args.Identity.InstanceID(),
	}
	// The backend's instance ID is derived from its static key; Identity
	// proves ownership of it to the relay.
	cred := relayCredential{identity: args.Identity}
	control, err := dialRegister(ctx, args.Relay, cfg, cred.identity)
	if err != nil {
		return nil, "", fmt.Errorf("relay register: %w", err)
	}
	cfg.InstanceID = control.instanceID

	lctx, cancel := context.WithCancel(ctx)
	l := &Listener{
		args:       args,
		control:    control,
		instanceID: control.instanceID,
		relay:      args.Relay,
		cfg:        cfg,
		cred:       cred,
		ctx:        lctx,
		cancel:     cancel,
		parked:     make(map[*transport]struct{}),
		accepted:   make(chan acceptResult, 8),

		admissionEnded: make(chan struct{}),
	}
	// The relay asks before it matches a client to a parked listen
	// (docs/protocol-v2.md section 5.5): answer on the control stream.
	go func() {
		err := serveBackendAdmission(control.primary, l.admit)
		if l.ctx.Err() == nil {
			// Not our own Close: the relay can admit nothing more, so a
			// parked listen would wait for ever. Say so on Accept and stop
			// re-parking listens (🎯T97.16).
			slog.Warn("listener: admission ended; closing", "err", err)
			l.admissionErr = err
			close(l.admissionEnded)
			_ = l.Close()
		}
	}()
	for range listenPoolSize {
		go l.acceptWorker()
	}
	return l, control.instanceID, nil
}

// admit is the backend's admission check (docs/protocol-v2.md section
// 5.5): message 1 decrypts under this backend's key, carries the
// relay's challenge, and comes from a client with a responder record.
// Stateless; the handshake on the matched listen runs it again in full.
func (l *Listener) admit(challenge, message1 []byte) bool {
	err := cwire.SessionAdmitCheck(&cwire.SessionAdmitArgs{
		Identity: l.args.Identity,
		Lookup:   l.lookupRecord,
	}, challenge, message1)
	if err != nil {
		slog.Debug("listener: connect not admitted", "err", err)
		return false
	}
	return true
}

// ID returns the stable instance ID this Listener advertises.
func (l *Listener) ID() string { return l.instanceID }

// Accept blocks until the next paired client has completed the session
// handshake. A client whose handshake failed is reported as an error
// (wrapping ErrHandshake or ErrUnknownPeer); keep calling Accept.
func (l *Listener) Accept(ctx context.Context) (*Session, error) {
	if err := l.admissionEndedErr(); err != nil {
		return nil, err
	}
	select {
	case r, ok := <-l.accepted:
		if !ok {
			return nil, io.ErrClosedPipe
		}
		return r.session, r.err
	case <-ctx.Done():
		return nil, ctx.Err()
	case <-l.ctx.Done():
		if err := l.admissionEndedErr(); err != nil {
			return nil, err
		}
		return nil, io.ErrClosedPipe
	}
}

// admissionEndedErr is ErrAdmissionEnded once admission has ended, else nil.
func (l *Listener) admissionEndedErr() error {
	select {
	case <-l.admissionEnded:
		return fmt.Errorf("%w (%v)", ErrAdmissionEnded, l.admissionErr)
	default:
		return nil
	}
}

// Close releases the Listener: it tears down the register control
// connection and every idle listen connection still parked at the relay.
func (l *Listener) Close() error {
	l.closeOnce.Do(func() {
		l.cancel()
		_ = l.control.Close()
		l.mu.Lock()
		for tr := range l.parked {
			_ = tr.Close()
		}
		l.parked = nil
		l.mu.Unlock()
	})
	return nil
}

// acceptWorker maintains one slot in the listen pool: it dials a listen
// connection, parks it at the relay, runs the session handshake once a
// client is bridged onto it, hands the resulting Session to Accept, then
// loops to re-park a fresh listen. listenPoolSize of these run
// concurrently. A failed handshake (deadline, tampering, unknown client)
// frees the slot at once.
func (l *Listener) acceptWorker() {
	for l.ctx.Err() == nil {
		tr, err := dialListen(l.ctx, l.relay, l.instanceID, l.cfg, l.cred)
		if err != nil {
			if l.ctx.Err() != nil {
				return
			}
			slog.Debug("listener: dial listen", "err", err)
			select {
			case <-time.After(listenRetryBackoff):
			case <-l.ctx.Done():
				return
			}
			continue
		}
		l.trackListen(tr)
		sess, err := l.activate(tr)
		l.untrackListen(tr) // the Session owns tr from here, or it is closed
		if err != nil {
			if l.ctx.Err() != nil {
				return
			}
			slog.Debug("listener: session handshake", "err", err)
			select {
			case l.accepted <- acceptResult{err: err}:
			case <-l.ctx.Done():
				return
			}
			continue
		}
		select {
		case l.accepted <- acceptResult{session: sess}:
		case <-l.ctx.Done():
			_ = sess.Close()
			return
		}
	}
}

func (l *Listener) trackListen(tr *transport) {
	l.mu.Lock()
	if l.parked != nil {
		l.parked[tr] = struct{}{}
	}
	l.mu.Unlock()
}

func (l *Listener) untrackListen(tr *transport) {
	l.mu.Lock()
	delete(l.parked, tr)
	l.mu.Unlock()
}

// ParkedListenCount reports how many listen dials have reached the relay
// and are awaiting (or queued for) a client match. E2E harnesses poll this
// before Connect so a client dial cannot race an empty listen pool.
func (l *Listener) ParkedListenCount() int {
	l.mu.Lock()
	defer l.mu.Unlock()
	return len(l.parked)
}

// lookupRecord is the backend's record lookup for the C core: by the
// client's authenticated static key, through args.Pairing.
func (l *Listener) lookupRecord(peerStatic []byte) (*crypto.PairingRecord, bool) {
	peerID := crypto.InstanceIDFromPublicKey(peerStatic)
	rec, err := l.args.Pairing(peerID)
	if err != nil || rec == nil {
		return nil, false
	}
	if rec.Role != crypto.RoleResponder ||
		subtle.ConstantTimeCompare(rec.PeerStaticPublic, peerStatic) != 1 ||
		subtle.ConstantTimeCompare(rec.LocalStaticPublic, l.args.Identity.PublicKey()) != 1 {
		return nil, false
	}
	return rec, true
}

// activate runs the session handshake on a freshly parked listen
// connection and builds the resulting Session. The relay does not signal
// a match, so it waits without a deadline for the first byte of message
// 1; from then the whole handshake, confirm record included, must finish
// within the handshake deadline (section 14). On any failure the
// connection is aborted (application error 0x1).
func (l *Listener) activate(tr *transport) (*Session, error) {
	primary, err := awaitFirstByte(l.ctx, tr)
	if err != nil {
		_ = tr.Close()
		return nil, fmt.Errorf("await client: %w", err)
	}
	if err := setStreamDeadline(primary, time.Now().Add(handshakeDeadline())); err != nil {
		_ = tr.Close()
		return nil, err
	}
	sctx, cancel := context.WithCancel(l.ctx)
	st := newSessionTransport(sctx, tr)
	ref := cwire.NewGoTransportRef(st)
	primaryH := st.adopt(primary)
	stop := context.AfterFunc(l.ctx, func() { _ = tr.Close() })
	core, err := cwire.Accept(&cwire.AcceptArgs{
		Ref:       ref,
		Primary:   primaryH,
		Identity:  l.args.Identity,
		Lookup:    l.lookupRecord,
		Datagrams: datagramList(l.args.Datagrams),
	})
	stop()
	if err == nil {
		err = setStreamDeadline(primary, time.Time{})
		if err != nil {
			core.Close()
		}
	}
	if err != nil {
		cancel()
		_ = tr.abortConn()
		st.waitPumps()
		st.ReleaseStream(primaryH)
		ref.Close()
		return nil, fmt.Errorf("session handshake: %w", err)
	}

	sess := newSession(sctx, cancel, st, core, true)
	sess.applyStreamPolicy(l.args.Streams)
	sess.discover = l.args.Discover
	sess.primaryHandle = primaryH
	sess.dgConfig = cloneDatagrams(l.args.Datagrams)
	if l.args.LAN != nil {
		sess.lanServer = l.args.LAN
		sess.lanReady = make(chan struct{})
	}
	sess.start()
	if sess.lanServer != nil {
		go sess.offerLAN()
	}
	return sess, nil
}

// awaitFirstByte reads the first byte the bridged client sends on the
// primary stream (message 1 starts with its length prefix) and returns
// the primary stream with that byte put back. Cancelling ctx closes the
// transport, which ends the wait.
func awaitFirstByte(ctx context.Context, tr *transport) (io.ReadWriteCloser, error) {
	first := make([]byte, 1)
	stop := context.AfterFunc(ctx, func() { _ = tr.Close() })
	_, err := io.ReadFull(tr.primary, first)
	stop()
	if err != nil {
		return nil, err
	}
	return &prefixedStream{r: io.MultiReader(bytes.NewReader(first), tr.primary), stream: tr.primary}, nil
}

// prefixedStream is a stream whose first bytes were already read; reads
// replay them before the stream's own. Writes, close, reset and
// deadlines go to the stream.
type prefixedStream struct {
	r      io.Reader
	stream io.ReadWriteCloser
}

func (p *prefixedStream) Read(b []byte) (int, error)  { return p.r.Read(b) }
func (p *prefixedStream) Write(b []byte) (int, error) { return p.stream.Write(b) }
func (p *prefixedStream) Close() error                { return p.stream.Close() }
func (p *prefixedStream) CloseWrite() error           { return closeWrite(p.stream) }
func (p *prefixedStream) Reset() error                { return resetStream(p.stream) }

func (p *prefixedStream) SetReadDeadline(t time.Time) error {
	if d, ok := p.stream.(deadliner); ok {
		return d.SetReadDeadline(t)
	}
	return errors.New("pigeon: stream has no deadlines")
}

func (p *prefixedStream) SetWriteDeadline(t time.Time) error {
	if d, ok := p.stream.(deadliner); ok {
		return d.SetWriteDeadline(t)
	}
	return errors.New("pigeon: stream has no deadlines")
}

// setStreamDeadline bounds every read and write on rwc until t; the zero
// time clears it.
func setStreamDeadline(rwc io.ReadWriteCloser, t time.Time) error {
	d, ok := rwc.(deadliner)
	if !ok {
		return errors.New("pigeon: primary stream has no deadlines")
	}
	if err := d.SetReadDeadline(t); err != nil {
		return err
	}
	return d.SetWriteDeadline(t)
}

// Connect dials the backend named by args.Record and runs the protocol
// v2 session handshake as the initiator (docs/protocol-v2.md section
// 10). It returns once message 2 has decrypted and the confirm record is
// sent; the Session is then ready for OpenStream and Datagram.
func Connect(ctx context.Context, args *ConnectArgs) (*Session, error) {
	if args == nil {
		return nil, fmt.Errorf("pigeon.Connect: args is nil")
	}
	if args.Record == nil || args.Identity == nil {
		return nil, fmt.Errorf("pigeon.Connect: Record and Identity are required")
	}
	rec := args.Record
	if rec.Role != crypto.RoleInitiator {
		return nil, fmt.Errorf("pigeon.Connect: Record is not an initiator record")
	}
	if subtle.ConstantTimeCompare(rec.LocalStaticPublic, args.Identity.PublicKey()) != 1 {
		return nil, fmt.Errorf("pigeon.Connect: Record was made for another identity")
	}
	if rec.PeerInstanceID != crypto.InstanceIDFromPublicKey(rec.PeerStaticPublic) {
		return nil, fmt.Errorf("pigeon.Connect: %w", crypto.ErrInvalidPairingRecord)
	}
	if err := validateRoute(args.Route); err != nil {
		return nil, fmt.Errorf("pigeon.Connect: %w", err)
	}
	if err := validateDatagrams(args.Datagrams); err != nil {
		return nil, fmt.Errorf("pigeon.Connect: %w", err)
	}
	relay := args.Relay
	if relay == "" {
		relay = rec.RelayURL
	}
	if relay == "" {
		return nil, fmt.Errorf("pigeon.Connect: Relay is required (the record has none)")
	}

	cfg := Config{TLS: args.TLS, Token: args.Token, WebTransport: args.WebTransport}
	tr, err := dialInitiator(ctx, relay, rec.PeerInstanceID, cfg)
	if err != nil {
		return nil, fmt.Errorf("relay connect: %w", err)
	}

	// The relay has sent its admission challenge; message 1 carries it,
	// and the relay bridges this connection onto a backend listen only
	// once the backend admits message 1 (section 5.5).
	if err := setStreamDeadline(tr.primary, time.Now().Add(handshakeDeadline())); err != nil {
		_ = tr.Close()
		return nil, err
	}
	sctx, cancel := context.WithCancel(ctx)
	st := newSessionTransport(sctx, tr)
	ref := cwire.NewGoTransportRef(st)
	primaryH := st.adopt(tr.primary)
	stop := context.AfterFunc(ctx, func() { _ = tr.abortConn() })
	core, err := cwire.Connect(&cwire.ConnectArgs{
		Ref:       ref,
		Primary:   primaryH,
		Identity:  args.Identity,
		Record:    rec,
		Route:     args.Route,
		Challenge: tr.admitChallenge,
		Datagrams: datagramList(args.Datagrams),
	})
	stop()
	if err == nil {
		err = setStreamDeadline(tr.primary, time.Time{})
		if err != nil {
			core.Close()
		}
	}
	if err != nil {
		cancel()
		_ = tr.abortConn()
		st.waitPumps()
		st.ReleaseStream(primaryH)
		ref.Close()
		return nil, fmt.Errorf("session handshake: %w", err)
	}

	sess := newSession(sctx, cancel, st, core, false)
	sess.applyStreamPolicy(args.Streams)
	sess.primaryHandle = primaryH
	sess.dgConfig = cloneDatagrams(args.Datagrams)
	if args.PreferLAN {
		sess.preferLAN = true
		sess.lanTLS = args.LANTLS
		sess.localID = args.Identity.InstanceID()
		sess.lanReady = make(chan struct{})
	}
	sess.start()
	return sess, nil
}

// validateRoute checks a route: 0..128 bytes of UTF-8 with no 0x00.
func validateRoute(route string) error {
	if len(route) > MaxRouteLen || !utf8.ValidString(route) || bytes.IndexByte([]byte(route), 0) >= 0 {
		return fmt.Errorf("route must be 0..%d bytes of UTF-8 without 0x00", MaxRouteLen)
	}
	return nil
}

// validateDatagrams checks the Datagrams map: at most 16 channels, names
// of 1..63 bytes, no duplicate channel IDs, channel ID 0 reserved.
func validateDatagrams(m map[string]uint64) error {
	if len(m) > cwire.MaxDatagramChannels {
		return fmt.Errorf("at most %d datagram channels", cwire.MaxDatagramChannels)
	}
	seen := make(map[uint64]string, len(m))
	for name, id := range m {
		if name == "" || len(name) > cwire.MaxDatagramNameLen || bytes.IndexByte([]byte(name), 0) >= 0 {
			return fmt.Errorf("datagram channel name %q must be 1..%d bytes without 0x00", name, cwire.MaxDatagramNameLen)
		}
		if id == 0 {
			return fmt.Errorf("datagram channel %q: id 0 is reserved", name)
		}
		if other, dup := seen[id]; dup {
			return fmt.Errorf("datagram channel id %d used by both %q and %q", id, other, name)
		}
		seen[id] = name
	}
	return nil
}

func datagramList(m map[string]uint64) []cwire.DatagramChannel {
	out := make([]cwire.DatagramChannel, 0, len(m))
	for name, id := range m {
		out = append(out, cwire.DatagramChannel{Name: name, ID: id})
	}
	return out
}

func cloneDatagrams(m map[string]uint64) map[string]uint64 {
	out := make(map[string]uint64, len(m))
	for k, v := range m {
		out[k] = v
	}
	return out
}

// Session is an end-to-end encrypted session between two paired peers,
// scoped to a single client. It carries named, reliable stream channels
// (OpenStream) and pre-agreed datagram channels (Datagram).
//
// Every record — streams, datagrams, the go-away and other library
// signals, the session close — is sealed and opened by the C core's v2
// record layer (docs/protocol-v2.md sections 11-13). There is no
// unencrypted mode. Each Session owns its own end-to-end QUIC connection
// to the peer (bridged opaquely by the relay).
type Session struct {
	ctx    context.Context
	cancel context.CancelFunc

	core          *cwire.Session
	tr            *sessionTransport
	primaryHandle unsafe.Pointer

	peerID    string
	localID   string // this side's InstanceID (client, for LAN verify)
	route     string
	isBackend bool

	// Stream rendezvous: pendingOpens map name → waiter; bufferedStreams
	// holds streams that arrived before a local AcceptStream caller.
	// Unmatched names expire after rendezvousWindow and are reset (🎯T63.1).
	streamMu           sync.Mutex
	pendingOpens       map[string][]*streamWaiter
	bufferedStreams    map[string][]*cwire.Stream
	allowedStreams     map[string]struct{} // nil = any application name
	rendezvousWindow   time.Duration
	maxBufferedPerName int
	draining           bool
	deliverAfterPop    func() // test hook: runs after waiter pop, before send
	afterWaiter        func() // test hook: AcceptStream, after it registered its waiter, before it waits

	// Datagrams are pre-declared by name → channel ID at construction.
	dgConfig  map[string]uint64
	datagrams map[uint64]*Datagram

	// discover, on a backend session, answers Session.Enumerate requests on
	// the reserved discovery stream (🎯T44.3); nil = discovery disabled.
	discover func(clientID string) ([]RouteEntry, error)

	// LAN upgrade (🎯T48).
	lanServer    *LANServer
	preferLAN    bool
	lanTLS       *tls.Config
	lanReady     chan struct{} // closed on successful upgrade; nil if not configured
	lanReadyOnce sync.Once
	onLANMu      sync.Mutex
	onLAN        bool

	// How the session ended (Done / Err): set once, by the primary
	// watcher or by Close, whichever comes first.
	endMu    sync.Mutex
	endErr   error
	done     chan struct{} // closed when endErr is set
	watched  chan struct{} // closed when watchClose returns
	watchErr error         // AwaitClose's result; read after watched

	loops     sync.WaitGroup // acceptLoop, datagramLoop and watchClose
	closeOnce sync.Once
}

func newSession(ctx context.Context, cancel context.CancelFunc, tr *sessionTransport, core *cwire.Session, isBackend bool) *Session {
	return &Session{
		ctx:                ctx,
		cancel:             cancel,
		core:               core,
		tr:                 tr,
		peerID:             core.PeerInstanceID(),
		route:              core.Route(),
		isBackend:          isBackend,
		pendingOpens:       make(map[string][]*streamWaiter),
		bufferedStreams:    make(map[string][]*cwire.Stream),
		rendezvousWindow:   DefaultStreamRendezvous,
		maxBufferedPerName: DefaultMaxBufferedStreams,
		datagrams:          make(map[uint64]*Datagram),
		done:               make(chan struct{}),
		watched:            make(chan struct{}),
	}
}

// start declares the datagram channels and starts the receive loops.
func (s *Session) start() {
	for name, id := range s.dgConfig {
		s.datagrams[id] = &Datagram{
			name:    name,
			id:      id,
			session: s,
			rx:      make(chan DatagramPart, 64),
		}
	}
	s.core.DeliverLibraryStreams()
	s.loops.Add(3)
	go s.acceptLoop()
	go s.datagramLoop()
	go s.watchClose()
}

// Done returns a channel that is closed when the session has ended: the
// peer's close record arrived, the connection was lost, the session
// aborted, or Close was called. Err then says which.
func (s *Session) Done() <-chan struct{} { return s.done }

// Err reports how the session ended: nil while it is live, then
// ErrPeerClosed (the peer's verified close record: a clean end),
// ErrSessionLost (the connection ended without one), an error wrapping
// ErrSessionAborted (a primary record failed to verify or broke the
// protocol), or ErrSessionClosed (this side closed first). The first
// cause wins and never changes.
func (s *Session) Err() error {
	s.endMu.Lock()
	defer s.endMu.Unlock()
	return s.endErr
}

// end records why the session ended, once.
func (s *Session) end(err error) {
	s.endMu.Lock()
	defer s.endMu.Unlock()
	if s.endErr != nil {
		return
	}
	s.endErr = err
	close(s.done)
}

// watchClose reads the primary stream for the peer's close record
// (section 13), the only record the primary stream may still carry. On
// the peer's close it answers with this side's close record, so a peer
// that waits for it (Session.Close) can close its connection knowing
// nothing it sent was lost; the connection itself stays up until Close.
func (s *Session) watchClose() {
	defer s.loops.Done()
	defer close(s.watched)
	err := s.core.AwaitClose()
	s.watchErr = err
	switch {
	case err == nil:
		s.end(ErrPeerClosed)
		_ = s.core.SendClose()
	case s.ctx.Err() != nil:
		s.end(ErrSessionClosed)
	case s.core.Aborted():
		// The core aborts before it closes the connection (section 14), so
		// a primary stream that ended because of the abort finds the flag
		// set: the session aborted, it was not lost.
		s.abortIfAborted(err)
	case errors.Is(err, cwire.ErrSessionLost):
		s.end(ErrSessionLost)
	default:
		s.abortIfAborted(err)
		s.end(fmt.Errorf("%w: %w", ErrSessionAborted, err))
	}
}

// PeerID returns the InstanceID of the remote peer, computed from its
// authenticated static key.
func (s *Session) PeerID() string { return s.peerID }

// Route returns the sub-address this session was established on (🎯T44.2):
// on the backend the route the client selected in the handshake, on the
// client ConnectArgs.Route. Empty for the default service.
func (s *Session) Route() string { return s.route }

// abortConn closes the connection with the v2 abort code after the core
// has aborted (a forged or malformed record; section 14).
func (s *Session) abortIfAborted(err error) {
	if err == nil || !s.core.Aborted() {
		return
	}
	if c := s.tr.current(); c != nil {
		_ = c.abortConn()
	}
	// The session is over: report it now, with the abort as its cause,
	// instead of leaving that to the primary watcher (which may see only
	// the connection's end), so a call waiting on the session returns the
	// abort. The first cause wins: a local Close that came first stays.
	s.end(fmt.Errorf("%w: %w", ErrSessionAborted, err))
}

// validStreamName reports whether name is an application stream name:
// 1..64 bytes of UTF-8 without 0x00 (section 11.5).
func validStreamName(name string) bool {
	return name != "" && len(name) <= MaxStreamNameLen && utf8.ValidString(name) &&
		bytes.IndexByte([]byte(name), 0) < 0
}

// OpenStream opens a fresh, reliable, ordered, message-framed stream
// named `name` (1..64 bytes of UTF-8 without 0x00). The peer receives it
// from AcceptStream with the same name. The name travels only inside the
// stream's sealed open record.
//
// A QUIC peer allows only so many streams open at once (100). When it has
// granted no credit, OpenStream waits for it (the peer finishing a stream
// returns a slot) until ctx is done, and then fails with ctx's error; it
// does not fail at once. A session that ends while it waits ends it too.
func (s *Session) OpenStream(ctx context.Context, name string) (*Stream, error) {
	if !validStreamName(name) {
		return nil, fmt.Errorf("OpenStream: %w", ErrStreamName)
	}
	if err := ctx.Err(); err != nil {
		return nil, err
	}
	if s.isDraining() {
		return nil, ErrSessionDraining
	}
	core, err := s.core.OpenStreamContext(ctx, name)
	if err != nil {
		s.abortIfAborted(err)
		if ctx.Err() != nil {
			return nil, fmt.Errorf("open stream: %w: %w", ctx.Err(), err)
		}
		return nil, fmt.Errorf("open stream: %w", err)
	}
	return s.wrapStream(core), nil
}

// openLibraryStream opens a stream with a reserved library name.
func (s *Session) openLibraryStream(name string) (*Stream, error) {
	core, err := s.core.OpenLibraryStream(name)
	if err != nil {
		s.abortIfAborted(err)
		return nil, fmt.Errorf("open stream: %w", err)
	}
	return s.wrapStream(core), nil
}

func (s *Session) wrapStream(core *cwire.Stream) *Stream {
	return &Stream{name: core.Name(), session: s, core: core, recvSem: make(chan struct{}, 1)}
}

// AcceptStream blocks until the peer opens a stream with the given name.
// Streams that arrive before the local AcceptStream call are parked
// for DefaultStreamRendezvous (or the session's window) and delivered
// when the matching name is later requested. After the window they are
// reset. A cancelled AcceptStream resets a stream that races in
// (Fable F10).
func (s *Session) AcceptStream(ctx context.Context, name string) (*Stream, error) {
	if !validStreamName(name) {
		return nil, fmt.Errorf("AcceptStream: %w", ErrStreamName)
	}
	// Once the session has ended AcceptStream hands out no stream, however
	// the end and an arriving stream interleave: it is decided here and
	// where a stream is taken, never left to a select between two ready
	// channels (🎯T97.14).
	if s.ended() {
		return nil, s.endedError()
	}
	s.streamMu.Lock()
	if buf := s.bufferedStreams[name]; len(buf) > 0 {
		core := buf[0]
		s.bufferedStreams[name] = buf[1:]
		if len(s.bufferedStreams[name]) == 0 {
			delete(s.bufferedStreams, name)
		}
		s.streamMu.Unlock()
		if s.ended() {
			_ = core.Reset()
			return nil, s.endedError()
		}
		return s.wrapStream(core), nil
	}
	w := &streamWaiter{ch: make(chan *cwire.Stream, 1)}
	s.pendingOpens[name] = append(s.pendingOpens[name], w)
	s.streamMu.Unlock()
	if s.afterWaiter != nil {
		s.afterWaiter()
	}

	select {
	case core := <-w.ch:
		if s.ended() {
			// A stream that arrived as the session ended is not delivered.
			_ = core.Reset()
			return nil, s.endedError()
		}
		return s.wrapStream(core), nil
	case <-ctx.Done():
		s.removePending(name, w)
		s.abandonWaiter(w)
		return nil, ctx.Err()
	case <-s.done:
		// The session ended (an abort, the peer's close, a lost
		// connection, a local Close): no stream will arrive.
		s.removePending(name, w)
		s.abandonWaiter(w)
		return nil, s.endedError()
	case <-s.ctx.Done():
		s.removePending(name, w)
		s.abandonWaiter(w)
		return nil, s.endedError()
	}
}

// ended reports whether the session has ended (Done is closed).
func (s *Session) ended() bool {
	select {
	case <-s.done:
		return true
	default:
		return false
	}
}

// endedError is what a call that was waiting for the session returns when
// the session has ended: the session's own end (Err), which wraps
// ErrSessionAborted when the session aborted and, whatever the cause,
// io.ErrClosedPipe, as these calls returned before the end was reported.
func (s *Session) endedError() error {
	if err := s.Err(); err != nil {
		return fmt.Errorf("%w: %w", io.ErrClosedPipe, err)
	}
	return io.ErrClosedPipe
}

func (s *Session) removePending(name string, w *streamWaiter) {
	s.streamMu.Lock()
	defer s.streamMu.Unlock()
	q := s.pendingOpens[name]
	for i, c := range q {
		if c == w {
			s.pendingOpens[name] = append(q[:i], q[i+1:]...)
			return
		}
	}
}

// abandonWaiter marks the waiter cancelled and resets a stream that
// deliverIncomingStream already (or is about to) place on ch.
func (s *Session) abandonWaiter(w *streamWaiter) {
	w.done.Store(true)
	select {
	case core := <-w.ch:
		_ = core.Reset()
	default:
	}
}

// deliverIncomingStream hands a peer-opened application stream to its
// AcceptStream waiter, or parks it for the rendezvous window, or resets
// it (not admitted, draining, or over the per-name cap).
func (s *Session) deliverIncomingStream(name string, core *cwire.Stream) {
	if s.ended() {
		_ = core.Reset()
		return
	}
	s.streamMu.Lock()
	if s.draining || (s.allowedStreams != nil && !nameAllowed(s.allowedStreams, name)) {
		s.streamMu.Unlock()
		_ = core.Reset()
		return
	}
	if q := s.pendingOpens[name]; len(q) > 0 {
		w := q[0]
		s.pendingOpens[name] = q[1:]
		s.streamMu.Unlock()
		if s.deliverAfterPop != nil {
			s.deliverAfterPop()
		}
		w.ch <- core
		if w.done.Load() {
			select {
			case leaked := <-w.ch:
				_ = leaked.Reset()
			default:
			}
		}
		return
	}
	if len(s.bufferedStreams[name]) >= s.bufferedCap() {
		s.streamMu.Unlock()
		_ = core.Reset()
		return
	}
	s.bufferedStreams[name] = append(s.bufferedStreams[name], core)
	s.streamMu.Unlock()
	time.AfterFunc(s.rendezvousTimeout(), func() {
		s.expireBuffered(name, core)
	})
}

// acceptLoop receives each stream the peer opens (the C core verifies
// its number and opens its sealed name) and dispatches it by name.
// Library streams (discovery, LAN offer, go-away) are handled here;
// application streams go to AcceptStream.
func (s *Session) acceptLoop() {
	defer s.loops.Done()
	for {
		core, err := s.core.AcceptNextStream()
		if err != nil {
			if s.ctx.Err() == nil {
				slog.Debug("session: accept stream", "err", err)
			}
			s.abortIfAborted(err)
			return
		}
		name := core.Name()
		switch {
		case name == discoveryStreamName && s.discover != nil:
			// 🎯T44.3: answer route enumeration internally.
			go s.handleEnumerate(s.wrapStream(core))
		case name == lanControlStreamName && s.preferLAN:
			// 🎯T48: only the PreferLAN client handles a LAN offer.
			go s.handleLANOffer(s.wrapStream(core))
		case name == goAwayStreamName:
			s.enterDrain()
			_ = core.Close()
			core.Free()
		case reservedStreamName(name) || !validStreamName(name):
			// A library signal this side has no handler for.
			_ = core.Reset()
		default:
			s.deliverIncomingStream(name, core)
		}
	}
}

// datagramLoop receives each datagram part (the C core checks its
// replay window, tag and plaintext) and delivers it to its channel. No
// reassembly: lost parts simply never arrive (🎯T59).
func (s *Session) datagramLoop() {
	defer s.loops.Done()
	for {
		payload, part, err := s.core.RecvDatagram()
		if err != nil {
			if s.ctx.Err() == nil {
				slog.Debug("session: receive datagram", "err", err)
			}
			return
		}
		dg, ok := s.datagrams[part.ChannelID]
		if !ok {
			continue // the core drops undeclared IDs; defensive
		}
		select {
		case dg.rx <- DatagramPart{MsgID: part.MsgID, Index: part.Index, Total: part.Total, Payload: payload}:
		case <-s.ctx.Done():
			return
		default:
			slog.Warn("session: datagram queue full, dropping", "channel", dg.name)
		}
	}
}

// Datagram returns the pre-configured datagram channel by name.
// Calling with an undeclared name is a programmer error.
func (s *Session) Datagram(name string) *Datagram {
	id, ok := s.dgConfig[name]
	if !ok {
		panic(fmt.Sprintf("pigeon: datagram channel %q not declared in Args.Datagrams", name))
	}
	return s.datagrams[id]
}

// SetMaxDatagramPayload sets the largest QUIC datagram the carrier
// takes (default MaxDatagramPayload); Datagram.Send splits larger
// payloads into parts sized from it.
func (s *Session) SetMaxDatagramPayload(n int) error { return s.core.SetMaxDatagramPayload(n) }

// Close ends the Session: it sends the session's close record (section
// 13), waits up to a second for the peer's close record (or the end of
// the primary stream) so its own is not lost in flight, closes the QUIC
// connection, waits for the receive loops and every call in progress,
// then wipes the session's keys. Err reports ErrSessionClosed afterwards
// unless the session had already ended.
func (s *Session) Close() error {
	s.closeOnce.Do(func() {
		s.rejectParkedStreams()
		// Answering: the peer's close record came first (watchClose has
		// answered it, or is about to).
		answering := errors.Is(s.Err(), ErrPeerClosed)
		s.end(ErrSessionClosed)
		// Best effort: tells the peer it was a clean close.
		if err := s.core.SendClose(); err == nil {
			var connDone <-chan struct{}
			if c := s.tr.current(); c != nil {
				connDone = c.connDone
			}
			if answering {
				select {
				case <-connDone: // nil: wait out the linger
				case <-time.After(closeLinger):
				}
			} else {
				select {
				case <-s.watched:
				case <-time.After(closeLinger):
				}
			}
		}
		s.cancel()
		if c := s.tr.current(); c != nil {
			_ = c.Close()
		}
		s.loops.Wait()
		s.tr.waitPumps()
		s.core.Close()
		// Unblock any LANReady waiters if upgrade never completed.
		s.signalLANReady()
	})
	return nil
}

// Stream is a reliable, ordered, message-framed channel. Each message is
// one record of the C core's v2 record layer.
type Stream struct {
	name    string
	session *Session
	core    *cwire.Stream

	// recvSem admits one Recv at a time; pending is the read in
	// progress, kept across a cancelled Recv so no message is lost and
	// no second reader starts (July audit F11).
	recvSem chan struct{}
	pending chan recvResult
}

type recvResult struct {
	data []byte
	err  error
}

// Send writes one message on the stream (at most
// cwire.MaxRecordPlaintext bytes).
func (s *Stream) Send(msg []byte) error {
	err := s.core.Send(msg)
	s.session.abortIfAborted(err)
	return err
}

// Recv reads the next message. It returns io.EOF after the peer's
// verified close record, ErrStreamTruncated if the stream ended without
// one, and ErrStreamReset for a reset. A Recv cancelled by ctx leaves
// its read in place: the next Recv returns that read's result, so a
// message is never lost and the stream never has two readers. Only one
// Recv runs at a time; others wait for it.
func (s *Stream) Recv(ctx context.Context) ([]byte, error) {
	select {
	case s.recvSem <- struct{}{}:
	case <-ctx.Done():
		return nil, ctx.Err()
	}
	defer func() { <-s.recvSem }()
	if s.pending == nil {
		ch := make(chan recvResult, 1)
		s.pending = ch
		go func() {
			data, err := s.core.Recv()
			ch <- recvResult{data: data, err: err}
		}()
	}
	select {
	case r := <-s.pending:
		s.pending = nil
		s.session.abortIfAborted(r.err)
		return r.data, r.err
	case <-ctx.Done():
		return nil, ctx.Err()
	}
}

// Name returns the channel name supplied to OpenStream.
func (s *Stream) Name() string { return s.name }

// CloseWrite ends this side's direction: a close record, then QUIC
// STREAM FIN. The peer's Recv returns io.EOF after queued messages. This
// is the RPC-shaped "I am done sending" signal. The stream stays open for
// reading, and its QUIC stream slot is not returned to the peer until
// Recv has read the peer's direction to its end (or Close finishes the
// stream), so a caller that will not read to the end uses Close.
func (s *Stream) CloseWrite() error { return s.core.CloseWrite() }

// Reset aborts the stream (QUIC RESET_STREAM + STOP_SENDING). The peer's
// Recv returns ErrStreamReset.
func (s *Stream) Reset() error { return s.core.Reset() }

// Close finishes the stream in both directions: this side's close record
// and FIN go out if they have not, the stream stops reading (a peer still
// sending is told to stop, and a Recv in progress returns ErrClosed), and
// its keys, transport handle and QUIC stream slot are released at once,
// whether or not the peer's direction was read to its end. A stream the
// application has finished with is closed with Close; CloseWrite is the
// half-close. Use Reset to abort. Safe to call more than once.
func (s *Stream) Close() error {
	err := s.core.Close()
	s.session.abortIfAborted(err)
	return err
}

// Datagram is an unreliable, unordered message channel keyed by a
// pre-agreed channel ID.
type Datagram struct {
	name    string
	id      uint64
	session *Session
	rx      chan DatagramPart
}

// Send transmits a logical message on this channel. A payload larger
// than one datagram is split into independently sealed parts (at most
// 65535) that the peer receives as they arrive (🎯T59). The channel ID
// and part header travel inside the ciphertext (section 12.3).
func (d *Datagram) Send(payload []byte) error {
	err := d.session.core.SendDatagram(d.name, payload)
	if errors.Is(err, cwire.ErrTooLarge) {
		return fmt.Errorf("%w: %w", ErrDatagramTooLarge, err)
	}
	return err
}

// Recv blocks until the next part arrives on this channel. Each call
// returns one DatagramPart as soon as its QUIC datagram is received —
// multi-part messages are not reassembled by the library (🎯T59).
func (d *Datagram) Recv(ctx context.Context) (DatagramPart, error) {
	// Once the session has ended Recv returns nothing but the end, whatever
	// is still queued (decided here, not by a select between ready
	// channels), and a Recv that is waiting returns when the session ends,
	// not only when this side closes it.
	if d.session.ended() {
		return DatagramPart{}, d.session.endedError()
	}
	select {
	case part, ok := <-d.rx:
		if !ok {
			return DatagramPart{}, io.ErrClosedPipe
		}
		if d.session.ended() {
			return DatagramPart{}, d.session.endedError()
		}
		return part, nil
	case <-ctx.Done():
		return DatagramPart{}, ctx.Err()
	case <-d.session.done:
		return DatagramPart{}, d.session.endedError()
	case <-d.session.ctx.Done():
		return DatagramPart{}, d.session.endedError()
	}
}

// Name returns the channel name supplied to Args.Datagrams.
func (d *Datagram) Name() string { return d.name }
