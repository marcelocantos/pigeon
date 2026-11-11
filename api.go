// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"context"
	"crypto/tls"
	"errors"
	"fmt"
	"io"
	"log/slog"
	"net"
	"sync"
	"time"
	"unsafe"

	"github.com/marcelocantos/pigeon/crypto"
	"github.com/marcelocantos/pigeon/cwire"

	"github.com/quic-go/quic-go"
)

const (
	// listenPoolSize is how many listen connections the backend keeps
	// parked at the relay (see docs/DESIGN.md §3 L1). Each is an idle
	// QUIC connection awaiting a client; the pool bounds how many
	// clients can be mid-handshake concurrently. Activation is
	// sub-second, so a small pool serves typical connect rates without
	// making clients wait — when all slots are busy, the relay simply
	// blocks the next client until a worker frees up and re-parks.
	listenPoolSize = 4

	// listenRetryBackoff paces re-dials after a transient listen dial
	// failure (relay briefly unavailable) so a flapping relay doesn't
	// spin the pool.
	listenRetryBackoff = 500 * time.Millisecond
)

// RegisterArgs configures a backend's listener.
type RegisterArgs struct {
	// Identity is the backend's long-term keypair. The InstanceID this
	// backend advertises is derived from Identity.PublicKey().
	Identity crypto.Identity

	// Pairing resolves an incoming client's stable identifier to its
	// PairingRecord. Returning (nil, err) rejects the connection.
	Pairing func(clientID string) (*crypto.PairingRecord, error)

	// Discover, if set, makes this node answer route-enumeration requests
	// (Session.Enumerate) from accepted clients (🎯T44.3). It returns the
	// routes visible to the given client — the node's discovery policy.
	// clientID is the peer's stable identifier (as resolved by Pairing).
	// The list may differ per client (per-peer visibility) and is
	// independent of connectability: a route may be listed but a Connect
	// to it rejected, or unlisted but reachable by a client that knows it.
	// nil disables discovery (enumerate requests go unanswered).
	Discover func(clientID string) ([]RouteEntry, error)

	// Relay is the relay URL (e.g. "https://relay.example.com").
	Relay string

	// TLS overrides the default TLS configuration. nil ⇒ insecure-skip-verify
	// (development default; production should pin or trust a CA).
	TLS *tls.Config

	// Token is an optional bearer token presented to the relay.
	Token string

	// Datagrams declares the named datagram channels available on each
	// accepted Session, mapped to their pre-agreed varint channel IDs.
	// Both peers must declare the same map. Channel ID 0 is reserved.
	Datagrams map[string]uint64

	// Streams, if non-empty, is the allowlist of application stream
	// names this Session will AcceptStream. A peer OpenStream of an
	// undeclared name is reset immediately (no rendezvous window).
	// Reserved control names (discovery, LAN, go-away) are always
	// admitted. Empty means any name may rendezvous, subject to the
	// per-name buffer cap (DefaultMaxBufferedStreams) and timeout
	// (DefaultStreamRendezvous). See STABILITY.md.
	Streams []string

	// LAN, if set, makes each accepted Session advertise a direct-path
	// offer after activation (🎯T48). Clients that set ConnectArgs.PreferLAN
	// dial NewLANServer, verify via challenge/response, and the Session
	// transparently swaps its carrier from the relay to the LAN connection.
	// nil disables LAN advertisement (relay-only). LAN takes precedence
	// over STUN when both are set.
	LAN *LANServer

	// STUN is the STUN server address (host:port) used to gather
	// server-reflexive candidates after activation (🎯T43). Empty
	// disables STUN gathering. Ignored when LAN is set. The pigeon
	// relay may offer a STUN endpoint via NewStunServer / --stun.
	STUN string

	// StunConn, if set, is the PacketConn used for STUN binding and the
	// subsequent srflx QUIC path. nil binds an ephemeral UDP socket.
	// Tests inject a NAT-wrapped conn to simulate cone NAT.
	StunConn net.PacketConn

	// WebTransport forces WebTransport (HTTP/3) instead of raw QUIC
	// for the register/listen dials. The peer must use the same carrier
	// (ConnectArgs.WebTransport) against a WebTransportServer.
	WebTransport bool
}

// ConnectArgs configures a client-side connection to a paired backend.
type ConnectArgs struct {
	// InstanceID is the backend's stable identifier (carried in
	// PairingRecord.PeerInstanceID after pairing).
	InstanceID string

	// Route is an optional sub-address selecting a service under a
	// multi-service backend node (🎯T44.2). Empty selects the node's
	// default service. The relay never sees it — it rides the end-to-end
	// activation handshake. The accepted backend Session exposes it via
	// Session.Route(), so the node can dispatch each session to the right
	// service. Multiple Connect calls with the same Record but different
	// routes yield independent concurrent Sessions.
	Route string

	// Record is the PairingRecord persisted from the pairing ceremony.
	Record *crypto.PairingRecord

	// Identity is the client's long-term keypair.
	Identity crypto.Identity

	// Relay is the relay URL.
	Relay string

	// TLS overrides the default TLS configuration.
	TLS *tls.Config

	// Token is an optional bearer token presented to the relay.
	Token string

	// Datagrams declares the named datagram channels (see RegisterArgs.Datagrams).
	Datagrams map[string]uint64

	// Streams is this side's AcceptStream allowlist (see RegisterArgs.Streams).
	Streams []string

	// PreferLAN opts into automatic LAN upgrade (🎯T48). When the backend
	// advertises a LAN address over the encrypted control stream, the
	// client dials NewLANServer, verifies the challenge, and swaps the
	// Session carrier to the direct path. No-op if the backend did not
	// set RegisterArgs.LAN or the dial fails (session stays on the relay).
	PreferLAN bool

	// LANTLS is the TLS config for the direct LAN dial when PreferLAN is
	// true. nil ⇒ InsecureSkipVerify (typical for self-signed NewLANServer
	// certs in development).
	LANTLS *tls.Config

	// STUN is the STUN server address used by the client to create a NAT
	// mapping on the srflx socket before dialing advertised candidates
	// (🎯T43). Empty disables STUN. PreferLAN takes precedence.
	STUN string

	// StunConn is the PacketConn for the client's STUN/srflx path; see
	// RegisterArgs.StunConn.
	StunConn net.PacketConn

	// WebTransport forces WebTransport (HTTP/3) instead of raw QUIC
	// for the connect dial. Must match the backend's RegisterArgs.WebTransport.
	WebTransport bool
}

// Listener is the backend-side acceptor for paired clients. Under the
// remote-Listen L1 model (docs/DESIGN.md §3), it holds one register
// control connection open for the instance's lifetime and keeps a pool
// of listen connections parked at the relay. The relay matches each
// arriving client to a parked listen and bridges the two QUIC
// connections end-to-end, so every accepted Session rides its own pipe —
// there is no shared connection or per-client tag demux.
type Listener struct {
	args       *RegisterArgs
	control    *transport
	instanceID string
	relay      string
	cfg        Config

	ctx    context.Context
	cancel context.CancelFunc

	mu     sync.Mutex
	parked map[*transport]struct{} // listen conns not yet owned by a Session

	accepted chan acceptResult

	closeOnce sync.Once
}

type acceptResult struct {
	session *Session
	err     error
}

// Register publishes a backend on the relay and returns a Listener that
// yields one Session per accepted client. Two modes, distinguished by
// whether args.Pairing is supplied:
//
//   - **Activation mode** (args.Pairing != nil): each accepted client
//     runs the auth_request / auth_ok handshake against args.Pairing
//     to resolve its PairingRecord, and the returned Session carries
//     an AEAD channel derived from that record. This is the normal
//     post-pairing operating mode.
//   - **Pairing mode** (args.Pairing == nil): activation is skipped.
//     Each accepted client is handed back as a raw Session with no
//     AEAD channel — pairing.go uses this mode to run the pairing
//     ceremony, which has its own crypto and emits a fresh
//     PairingRecord on completion. Per docs/DESIGN.md §3 L2, this is
//     the no-PairingRecord entry condition that pairing-mode selects.
func Register(ctx context.Context, args *RegisterArgs) (*Listener, string, error) {
	if args == nil {
		return nil, "", fmt.Errorf("pigeon.Register: args is nil")
	}
	if args.Relay == "" {
		return nil, "", fmt.Errorf("pigeon.Register: Relay is required")
	}
	pairingMode := args.Pairing == nil
	if !pairingMode && args.Identity == nil {
		return nil, "", fmt.Errorf("pigeon.Register: Identity is required in activation mode (Pairing supplied)")
	}
	if err := validateDatagrams(args.Datagrams); err != nil {
		return nil, "", fmt.Errorf("pigeon.Register: %w", err)
	}

	tlsCfg := args.TLS
	if tlsCfg == nil {
		tlsCfg = &tls.Config{InsecureSkipVerify: true}
	}
	cfg := Config{
		TLS:          tlsCfg,
		Token:        args.Token,
		WebTransport: args.WebTransport,
	}
	// In activation mode, the backend's stable instance ID identifies
	// the long-lived listener. In pairing mode, each ceremony wants a
	// fresh random ID that goes into the QR token — let the relay
	// assign one.
	if !pairingMode {
		cfg.InstanceID = args.Identity.InstanceID()
	}
	control, err := dialRegister(ctx, args.Relay, cfg)
	if err != nil {
		return nil, "", fmt.Errorf("relay register: %w", err)
	}
	// Subsequent listen dials reuse the assigned ID, not the requested
	// one (which is empty in pairing mode).
	cfg.InstanceID = control.instanceID

	lctx, cancel := context.WithCancel(ctx)
	l := &Listener{
		args:       args,
		control:    control,
		instanceID: control.instanceID,
		relay:      args.Relay,
		cfg:        cfg,
		ctx:        lctx,
		cancel:     cancel,
		parked:     make(map[*transport]struct{}),
		accepted:   make(chan acceptResult, 8),
	}
	for range listenPoolSize {
		go l.acceptWorker()
	}
	return l, control.instanceID, nil
}

// ID returns the stable instance ID this Listener advertises.
func (l *Listener) ID() string { return l.instanceID }

// Accept blocks until the next paired client connects.
func (l *Listener) Accept(ctx context.Context) (*Session, error) {
	select {
	case r, ok := <-l.accepted:
		if !ok {
			return nil, io.ErrClosedPipe
		}
		return r.session, r.err
	case <-ctx.Done():
		return nil, ctx.Err()
	case <-l.ctx.Done():
		return nil, io.ErrClosedPipe
	}
}

// Close releases the Listener: it tears down the register control
// connection and every idle listen connection still parked at the relay.
// Already-accepted Sessions are independently owned and are not affected
// — close them via Session.Close.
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
// connection, parks it at the relay, runs the L2 handshake once a client
// is bridged onto it, hands the resulting Session to Accept, then loops
// to re-park a fresh listen. listenPoolSize of these run concurrently.
func (l *Listener) acceptWorker() {
	for l.ctx.Err() == nil {
		tr, err := dialListen(l.ctx, l.relay, l.instanceID, l.cfg)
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
		if err != nil {
			l.untrackListen(tr)
			_ = tr.Close()
			if l.ctx.Err() != nil {
				return
			}
			slog.Warn("listener: activation", "err", err)
			select {
			case l.accepted <- acceptResult{err: err}:
			case <-l.ctx.Done():
				return
			}
			continue
		}
		l.untrackListen(tr) // Session owns tr from here.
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

// activate runs the L2 handshake on a freshly-bridged listen connection
// and builds the resulting Session. In activation mode (l.args.Pairing
// != nil) it drives the auth_request / auth_ok exchange in libpigeon via
// cwire against args.Pairing's lookup, deriving an AEAD channel from the
// matched record. In pairing mode (l.args.Pairing == nil) the handshake
// is skipped and the bridged primary is wrapped as a no-AEAD Session for
// the pairing ceremony to use directly. See docs/DESIGN.md §3 L2.
func (l *Listener) activate(tr *transport) (*Session, error) {
	if l.args.Pairing == nil {
		// Pairing mode has no activation handshake to block on, so wait
		// for the client's arrival marker on the bridged primary before
		// producing a Session — otherwise a worker would hand back a
		// Session for a listen the relay hasn't matched to any client
		// yet. (Activation mode gets this gating for free: its first
		// primary read is the client's auth_request.) See Connect.
		if _, err := readMessage(tr.primary); err != nil {
			return nil, fmt.Errorf("await client: %w", err)
		}
		sess := newSession(l.ctx, tr, nil, "", l.args.Datagrams, true)
		sess.applyStreamPolicy(l.args.Streams)
		sess.ownsTransport = true
		sess.bindPrimary(tr.primary)
		go sess.acceptLoop()
		go sess.datagramLoop()
		return sess, nil
	}

	// Each accepted client has its own end-to-end QUIC connection, so —
	// exactly like the client side in Connect — activation runs over a
	// per-connection cwire adapter/ref that loops back to tr.primary
	// through writeMessage/readMessage.
	adapter := newGoTransportAdapter(l.ctx, tr)
	ref := cwire.NewGoTransportRef(adapter)
	cwirePrimary := adapter.adoptPrimary(tr.primary)

	var rec *crypto.PairingRecord
	result, err := cwire.RunBackendActivation(&cwire.RunBackendActivationArgs{
		Ref:    ref,
		Stream: cwirePrimary,
		// Translate the public Pairing func ([id] → *crypto.PairingRecord, error)
		// to the cwire resolver shape ([id] → *cwire.PairingRecord, bool) and
		// capture the matched *crypto.PairingRecord for Go-side channel
		// derivation below.
		ResolveFn: func(deviceID string) (*cwire.PairingRecord, bool) {
			r, err := l.args.Pairing(deviceID)
			if err != nil || r == nil {
				return nil, false
			}
			rec = r
			return pairingRecordToCwire(r), true
		},
	})
	if err != nil {
		removeStream(cwirePrimary)
		ref.Close()
		return nil, fmt.Errorf("activation: %w", err)
	}
	if !result.Accepted {
		removeStream(cwirePrimary)
		ref.Close()
		return nil, fmt.Errorf("activation rejected device %q", result.DeviceID)
	}
	if rec == nil {
		removeStream(cwirePrimary)
		ref.Close()
		return nil, errors.New("activation succeeded but no record captured")
	}
	mat, err := cwire.DeriveSessionMaterial(pairingRecordToCwire(rec), true, result.Nonce)
	if err != nil {
		removeStream(cwirePrimary)
		ref.Close()
		return nil, fmt.Errorf("derive session material: %w", err)
	}

	sess := newSession(l.ctx, tr, mat, result.DeviceID, l.args.Datagrams, true)
	sess.applyStreamPolicy(l.args.Streams)
	sess.route = result.Route
	sess.discover = l.args.Discover
	sess.ownsTransport = true
	sess.cwireRef = ref
	sess.cwirePrimary = cwirePrimary
	sess.bindPrimary(tr.primary)
	if l.args.LAN != nil {
		sess.lanServer = l.args.LAN
		sess.lanReady = make(chan struct{})
	} else if l.args.STUN != "" {
		sess.stunServer = l.args.STUN
		sess.stunConn = l.args.StunConn
		sess.stunGatherHost = true
		sess.srflxReady = make(chan struct{})
	}
	go sess.acceptLoop()
	go sess.datagramLoop()
	if sess.lanServer != nil {
		go sess.offerLAN()
	} else if sess.stunServer != "" {
		go sess.offerSTUN()
	}
	return sess, nil
}

// Connect dials the backend identified by args.InstanceID and returns a
// Session ready for OpenStream / Datagram. Two modes, distinguished by
// whether args.Record is supplied:
//
//   - **Activation mode** (args.Record != nil): the client identifies
//     itself to the backend via the auth_request / auth_ok exchange
//     and the resulting Session carries an AEAD channel derived from
//     the supplied PairingRecord.
//   - **Pairing mode** (args.Record == nil, args.Identity == nil):
//     activation is skipped and the Session is returned with no AEAD
//     channel — the pairing ceremony uses this mode to obtain a raw
//     bidirectional bytes pipe to the acceptor and runs its own
//     crypto over it. Per docs/DESIGN.md §3 L2.
func Connect(ctx context.Context, args *ConnectArgs) (*Session, error) {
	if args == nil {
		return nil, fmt.Errorf("pigeon.Connect: args is nil")
	}
	if args.InstanceID == "" {
		return nil, fmt.Errorf("pigeon.Connect: InstanceID is required")
	}
	if args.Relay == "" {
		return nil, fmt.Errorf("pigeon.Connect: Relay is required")
	}
	pairingMode := args.Record == nil
	if !pairingMode && args.Identity == nil {
		return nil, fmt.Errorf("pigeon.Connect: Identity is required in activation mode (Record supplied)")
	}
	if err := validateDatagrams(args.Datagrams); err != nil {
		return nil, fmt.Errorf("pigeon.Connect: %w", err)
	}

	tlsCfg := args.TLS
	if tlsCfg == nil {
		tlsCfg = &tls.Config{InsecureSkipVerify: true}
	}
	cfg := Config{TLS: tlsCfg, Token: args.Token, WebTransport: args.WebTransport}
	tr, err := dialInitiator(ctx, args.Relay, args.InstanceID, cfg)
	if err != nil {
		return nil, fmt.Errorf("relay connect: %w", err)
	}

	// The dial's "ok" ack means the relay has bridged this connection
	// end-to-end onto a backend listen, so tr.primary is now a clean
	// pipe straight to the backend — no relay-level framing. Activation
	// (or, in pairing mode, the ceremony) is the first thing on it.
	if pairingMode {
		// Pairing mode has no activation handshake; send an empty arrival
		// marker so the backend's accept worker knows a client is bridged
		// onto its listen and produces the Session (see Listener.activate).
		if err := writeMessage(tr.primary, nil); err != nil {
			_ = tr.Close()
			return nil, fmt.Errorf("relay connect: ready: %w", err)
		}
	}
	var (
		mat          *cwire.SessionMaterial
		cwireRef     *cwire.GoTransportRef
		cwirePrimary unsafe.Pointer
	)
	if !pairingMode {
		// Activation runs in libpigeon via cwire — it speaks the auth_request /
		// auth_ok wire exchange over the adapter, which loops back to tr.primary
		// through writeMessage/readMessage.
		adapter := newGoTransportAdapter(ctx, tr)
		cwireRef = cwire.NewGoTransportRef(adapter)
		cwirePrimary = adapter.adoptPrimary(tr.primary)
		sessionNonce, actErr := cwire.RunClientActivation(cwireRef, cwirePrimary, args.Identity.InstanceID(), args.Route)
		if actErr != nil {
			removeStream(cwirePrimary)
			cwireRef.Close()
			_ = tr.Close()
			return nil, fmt.Errorf("client activation: %w", actErr)
		}
		mat, err = cwire.DeriveSessionMaterial(pairingRecordToCwire(args.Record), false, sessionNonce)
		if err != nil {
			removeStream(cwirePrimary)
			cwireRef.Close()
			_ = tr.Close()
			return nil, fmt.Errorf("derive session material: %w", err)
		}
	}

	sess := newSession(ctx, tr, mat, args.InstanceID, args.Datagrams, false)
	sess.applyStreamPolicy(args.Streams)
	sess.route = args.Route
	sess.ownsTransport = true
	sess.cwireRef = cwireRef
	sess.cwirePrimary = cwirePrimary
	sess.bindPrimary(tr.primary)
	if args.PreferLAN && !pairingMode && args.Identity != nil {
		sess.preferLAN = true
		sess.lanTLS = args.LANTLS
		sess.localID = args.Identity.InstanceID()
		sess.lanReady = make(chan struct{})
	} else if args.STUN != "" && !pairingMode && args.Identity != nil {
		sess.stunServer = args.STUN
		sess.stunConn = args.StunConn
		sess.localID = args.Identity.InstanceID()
		sess.srflxReady = make(chan struct{})
	}
	go sess.acceptLoop()
	go sess.datagramLoop()
	return sess, nil
}

// validateDatagrams checks the Datagrams map: no duplicate channel IDs,
// channel ID 0 reserved.
func validateDatagrams(m map[string]uint64) error {
	seen := make(map[uint64]string, len(m))
	for name, id := range m {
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

// Session is an end-to-end encrypted session between two paired peers,
// scoped to a single client. It carries one or more named, reliable
// stream channels (OpenStream) and pre-agreed datagram channels (Datagram).
//
// Each Session owns its own end-to-end QUIC connection to the peer
// (bridged opaquely by the relay), so both sides run a symmetric
// sub-stream accept loop and datagram pump over that connection — there
// is no relay-assigned client tag or shared-connection demux.
type Session struct {
	ctx    context.Context
	cancel context.CancelFunc

	transportMu sync.RWMutex
	transport   *transport
	onLAN       bool
	onSrflx     bool

	// material is the post-activation ECDH key material (nil in pairing
	// mode). Stream and datagram AEAD channels are forked from it so
	// each path has an independent (key, counter) — 🎯T53.
	material  *cwire.SessionMaterial
	dgChannel *cwire.Channel // ModeDatagrams; nil in pairing mode

	streamChMu  sync.Mutex
	streamChans map[string]*cwire.Channel // ModeStrict per stream name

	peerID        string
	localID       string // this side's InstanceID (client, for LAN verify)
	route         string
	isBackend     bool
	ownsTransport bool

	primary io.ReadWriteCloser

	// cwireRef pins the goTransportAdapter against the cgo handle table
	// for the lifetime of the session. Owned per-connection on both
	// sides (activation mode); nil on pairing-mode sessions.
	cwireRef *cwire.GoTransportRef

	// cwirePrimary is the opaque stream handle adopted by the adapter
	// during activation. Released when the session closes.
	cwirePrimary unsafe.Pointer

	// Stream rendezvous: pendingOpens map name → waiter; bufferedStreams
	// holds streams that arrived before a local AcceptStream caller.
	// Unmatched names expire after rendezvousWindow and are reset (🎯T63.1).
	streamMu           sync.Mutex
	pendingOpens       map[string][]*streamWaiter
	bufferedStreams    map[string][]io.ReadWriteCloser
	allowedStreams     map[string]struct{} // nil = any application name
	rendezvousWindow   time.Duration
	maxBufferedPerName int
	draining           bool
	deliverAfterPop    func() // test hook: runs after waiter pop, before send

	// Datagrams are pre-declared by name → channel-id at construction.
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

	// STUN-reflexive upgrade (🎯T43).
	stunServer     string
	stunConn       net.PacketConn
	stunGatherHost bool
	directPath     *directPath
	stunTr         *quic.Transport
	stunOwnsConn   bool
	srflxReady     chan struct{}
	srflxReadyOnce sync.Once

	// maxDgPayload is the max QUIC datagram size used when deciding to
	// split Send into parts (🎯T59). Tests may shrink it.
	maxDgPayload int

	closeOnce sync.Once
}

func newSession(ctx context.Context, tr *transport, mat *cwire.SessionMaterial, peerID string, dgConfig map[string]uint64, isBackend bool) *Session {
	sCtx, cancel := context.WithCancel(ctx)
	s := &Session{
		ctx:                sCtx,
		cancel:             cancel,
		transport:          tr,
		material:           mat,
		streamChans:        make(map[string]*cwire.Channel),
		peerID:             peerID,
		isBackend:          isBackend,
		pendingOpens:       make(map[string][]*streamWaiter),
		bufferedStreams:    make(map[string][]io.ReadWriteCloser),
		rendezvousWindow:   DefaultStreamRendezvous,
		maxBufferedPerName: DefaultMaxBufferedStreams,
		dgConfig:           make(map[string]uint64, len(dgConfig)),
		datagrams:          make(map[uint64]*Datagram, len(dgConfig)),
		maxDgPayload:       MaxDatagramPayload,
	}
	if mat != nil {
		dg, err := mat.DatagramChannel()
		if err != nil {
			// Programmer/crypto error at construction; panic is worse
			// than a dead session — leave dgChannel nil and log on use.
			slog.Error("session: derive datagram channel", "err", err)
		} else {
			s.dgChannel = dg
		}
	}
	for name, id := range dgConfig {
		s.dgConfig[name] = id
		s.datagrams[id] = &Datagram{
			name:    name,
			id:      id,
			session: s,
			rx:      make(chan DatagramPart, 64),
		}
	}
	return s
}

// streamChannel returns the ModeStrict AEAD for a named stream, creating
// it lazily from session material. nil in pairing mode (no AEAD).
func (s *Session) streamChannel(name string) *cwire.Channel {
	if s.material == nil {
		return nil
	}
	s.streamChMu.Lock()
	defer s.streamChMu.Unlock()
	if ch, ok := s.streamChans[name]; ok {
		return ch
	}
	ch, err := s.material.StreamChannel(name)
	if err != nil {
		slog.Error("session: derive stream channel", "name", name, "err", err)
		return nil
	}
	s.streamChans[name] = ch
	return ch
}

func (s *Session) bindPrimary(stream io.ReadWriteCloser) {
	s.primary = stream
}

// PeerID returns the InstanceID of the remote peer.
func (s *Session) PeerID() string { return s.peerID }

// Route returns the sub-address this session was established on (🎯T44.2).
// On the backend it is the route the client requested during activation; on
// the client it is ConnectArgs.Route. Empty for the default service and for
// pairing-mode sessions. A multi-service node dispatches on this.
func (s *Session) Route() string { return s.route }

// OpenStream opens a fresh, reliable, ordered, message-framed channel
// identified by `name`. Both peers must call OpenStream/AcceptStream with
// the same name; the matching call on the peer unblocks when the name
// binds. The stream is a new QUIC stream on this session's connection;
// the relay forwards it opaquely to the peer.
func (s *Session) OpenStream(ctx context.Context, name string) (*Stream, error) {
	if name == "" {
		return nil, errors.New("OpenStream: name must be non-empty")
	}
	if s.isDraining() && !reservedStreamName(name) {
		return nil, ErrSessionDraining
	}
	tr := s.currentTransport()
	if tr == nil {
		return nil, io.ErrClosedPipe
	}
	rwc, err := tr.OpenStream()
	if err != nil {
		return nil, fmt.Errorf("open quic stream: %w", err)
	}
	if err := writeMessage(rwc, EncodeStreamHeader(name)); err != nil {
		_ = rwc.Close()
		return nil, fmt.Errorf("write stream header: %w", err)
	}
	return &Stream{name: name, rwc: rwc, channel: s.streamChannel(name)}, nil
}

// AcceptStream blocks until the peer opens a stream with the given name.
// Streams that arrive before the local AcceptStream call are parked
// for DefaultStreamRendezvous (or the session's window) and delivered
// when the matching name is later requested. After the window they are
// reset. A cancelled AcceptStream closes a stream that races in
// (Fable F10).
func (s *Session) AcceptStream(ctx context.Context, name string) (*Stream, error) {
	if name == "" {
		return nil, errors.New("AcceptStream: name must be non-empty")
	}
	s.streamMu.Lock()
	if buf := s.bufferedStreams[name]; len(buf) > 0 {
		rwc := buf[0]
		s.bufferedStreams[name] = buf[1:]
		if len(s.bufferedStreams[name]) == 0 {
			delete(s.bufferedStreams, name)
		}
		s.streamMu.Unlock()
		return &Stream{name: name, rwc: rwc, channel: s.streamChannel(name)}, nil
	}
	w := &streamWaiter{ch: make(chan io.ReadWriteCloser, 1)}
	s.pendingOpens[name] = append(s.pendingOpens[name], w)
	s.streamMu.Unlock()

	select {
	case rwc := <-w.ch:
		return &Stream{name: name, rwc: rwc, channel: s.streamChannel(name)}, nil
	case <-ctx.Done():
		s.removePending(name, w)
		s.abandonWaiter(w)
		return nil, ctx.Err()
	case <-s.ctx.Done():
		s.removePending(name, w)
		s.abandonWaiter(w)
		return nil, io.ErrClosedPipe
	}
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

// abandonWaiter marks the waiter cancelled and resets an rwc that
// deliverIncomingStream already (or is about to) place on ch.
func (s *Session) abandonWaiter(w *streamWaiter) {
	w.done.Store(true)
	select {
	case rwc := <-w.ch:
		_ = resetStream(rwc)
	default:
	}
}

// deliverIncomingStream is called by acceptLoop when a new peer-opened
// stream's name handshake has been read.
func (s *Session) deliverIncomingStream(name string, rwc io.ReadWriteCloser) {
	s.streamMu.Lock()
	if (s.draining || (s.allowedStreams != nil && !nameAllowed(s.allowedStreams, name))) && !reservedStreamName(name) {
		s.streamMu.Unlock()
		_ = resetStream(rwc)
		return
	}
	if q := s.pendingOpens[name]; len(q) > 0 {
		w := q[0]
		s.pendingOpens[name] = q[1:]
		s.streamMu.Unlock()
		if s.deliverAfterPop != nil {
			s.deliverAfterPop()
		}
		w.ch <- rwc
		if w.done.Load() {
			select {
			case leaked := <-w.ch:
				_ = resetStream(leaked)
			default:
			}
		}
		return
	}
	if len(s.bufferedStreams[name]) >= s.bufferedCap() {
		s.streamMu.Unlock()
		_ = resetStream(rwc)
		return
	}
	s.bufferedStreams[name] = append(s.bufferedStreams[name], rwc)
	s.streamMu.Unlock()
	time.AfterFunc(s.rendezvousTimeout(), func() {
		s.expireBuffered(name, rwc)
	})
}

// acceptLoop reads each sub-stream the peer opens on this session's
// connection, reads its name header, and delivers it by name. Runs on
// both sides — each session owns its own connection, so there is no
// shared-connection demux. The primary stream is consumed by activation
// (or used directly in pairing mode) and is never delivered here.
func (s *Session) acceptLoop() {
	// Pin the carrier this loop serves. On LAN upgrade a new loop is
	// started for the new carrier; this one exits when its transport
	// closes (or the session context is cancelled).
	tr := s.currentTransport()
	if tr == nil {
		return
	}
	for {
		rwc, err := tr.AcceptStream(s.ctx)
		if err != nil {
			if s.ctx.Err() == nil {
				slog.Debug("session: accept stream", "err", err)
			}
			return
		}
		header, err := readMessage(rwc)
		if err != nil {
			slog.Warn("session: read sub-stream header", "err", err)
			_ = rwc.Close()
			continue
		}
		name, err := DecodeStreamHeader(header)
		if err != nil {
			slog.Warn("session: parse sub-stream header", "err", err)
			_ = rwc.Close()
			continue
		}
		if name == discoveryStreamName && s.discover != nil {
			// 🎯T44.3: answer route enumeration internally instead of
			// surfacing the reserved stream to the application.
			go s.handleEnumerate(&Stream{name: name, rwc: rwc, channel: s.streamChannel(name)})
			continue
		}
		if name == lanControlStreamName {
			// 🎯T48: LAN offer control stream. Only the PreferLAN client
			// handles it; backend never receives this (it opens the offer).
			if s.preferLAN {
				go s.handleLANOffer(rwc)
			} else {
				_ = rwc.Close()
			}
			continue
		}
		if name == candidatesControlStreamName {
			// 🎯T43: candidates advertisement. Only a STUN-configured
			// client handles it; backend opens the offer.
			if s.stunServer != "" && !s.isBackend {
				go s.handleSTUNOffer(rwc)
			} else {
				_ = rwc.Close()
			}
			continue
		}
		if name == goAwayStreamName {
			s.enterDrain()
			_ = closeWrite(rwc)
			continue
		}
		s.deliverIncomingStream(name, rwc)
	}
}

// datagramLoop pumps incoming datagrams into the right Datagram by
// channel-id. Runs on both sides; each datagram is the AEAD ciphertext
// the peer sent, with no relay framing.
func (s *Session) datagramLoop() {
	// Pin the carrier this loop serves (see acceptLoop).
	tr := s.currentTransport()
	if tr == nil {
		return
	}
	for {
		data, err := tr.ReceiveDatagram(s.ctx)
		if err != nil {
			if s.ctx.Err() == nil {
				slog.Debug("session: receive datagram", "err", err)
			}
			return
		}
		s.deliverIncomingDatagram(data)
	}
}

// Primary returns the primary stream wrapped as a *Stream. Meaningful
// in pairing-mode where the activation handshake is skipped and the
// primary is otherwise unused — pairing.go and the cross-language
// crypto-peer / pigeon-bridge fixtures use this to talk on the
// primary without opening a sub-stream (the modern client side might
// not support multi-stream QUIC, e.g. Swift NWConnection).
//
// In activation-mode the primary is consumed by activation on Session
// construction; reading from it after activation will block. Primary()
// is safe to call regardless, but only useful in pairing-mode.
func (s *Session) Primary() *Stream {
	return &Stream{name: "", rwc: s.primary, channel: s.streamChannel("")}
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

// deliverIncomingDatagram deframes one QUIC datagram (🎯T59), decrypts
// its AEAD body, and immediately delivers a DatagramPart to the matching
// channel — no reassembly. Lost parts simply never arrive.
//
// Why not the executor's chan-datagram surface (T39.4 deferred):
// docs/session-protocol.md §Boundaries puts datagram I/O *through*
// the machine's event loop, which would mean threading every inbound
// datagram through HandleEvent(SessionProtocolEventRelayDatagram) and
// dispatching CmdDeliverRecvDatagram via per-channel waiters
// (executor.chanDgWaiters/chanDgBuffers). That migration is non-
// trivial: the executor today is instantiated by Conn with a full
// path-management/relay-reader/lan-reader scaffold that doesn't
// apply to relay-only Session, and Session's per-name Datagram(name)
// returns a *Datagram with a buffered rx channel — a different shape
// from the executor's blocking recvDatagram(ctx) waiter. Standing up
// a Session-shaped executor is its own work item; until then the rx
// channel form below preserves correct demux behaviour without
// pretending the machine drives it.
func (s *Session) deliverIncomingDatagram(payload []byte) {
	if s.dgChannel == nil {
		// Pairing-mode session: datagrams aren't expected. Drop
		// rather than NPE-ing on Decrypt.
		slog.Debug("session: datagram on pairing-mode session, dropping", "peer", s.peerID, "len", len(payload))
		return
	}
	msgID, index, total, ct, ok := decodePartWire(payload)
	if !ok || len(ct) == 0 {
		return
	}
	plain, err := s.dgChannel.Decrypt(ct)
	if err != nil {
		slog.Debug("session: datagram decrypt", "peer", s.peerID, "err", err)
		return
	}
	id, body, err := DecodeDatagramPlaintext(plain)
	if err != nil {
		slog.Debug("session: datagram channel id parse", "err", err)
		return
	}
	dg, ok := s.datagrams[id]
	if !ok {
		slog.Debug("session: datagram for unknown channel id", "id", id)
		return
	}
	cp := make([]byte, len(body))
	copy(cp, body)
	part := DatagramPart{MsgID: msgID, Index: index, Total: total, Payload: cp}
	select {
	case dg.rx <- part:
	case <-s.ctx.Done():
	default:
		slog.Warn("session: datagram queue full, dropping", "channel", dg.name)
	}
}

// Close tears down the Session and its underlying QUIC connection.
func (s *Session) Close() error {
	s.closeOnce.Do(func() {
		s.cancel()
		s.rejectParkedStreams()
		if s.primary != nil {
			_ = s.primary.Close()
		}
		if s.cwirePrimary != nil {
			removeStream(s.cwirePrimary)
			s.cwirePrimary = nil
		}
		if s.cwireRef != nil {
			s.cwireRef.Close()
			s.cwireRef = nil
		}
		s.transportMu.Lock()
		tr := s.transport
		owns := s.ownsTransport
		s.transport = nil
		s.transportMu.Unlock()
		if owns && tr != nil {
			_ = tr.Close()
		}
		s.closeStunResources()
		// Unblock any LANReady / SrflxReady waiters if upgrade never completed.
		s.signalLANReady()
		s.signalSrflxReady()
	})
	return nil
}

// Stream is a reliable, ordered, message-framed channel encrypted with
// the Session's AEAD channel.
type Stream struct {
	name    string
	rwc     io.ReadWriteCloser
	channel *cwire.Channel

	sendMu sync.Mutex
}

// Send writes one message on the stream. In activation-mode sessions
// (s.channel != nil) the message is AEAD-encrypted before going on the
// wire; in pairing-mode sessions (s.channel == nil) the message is sent
// as plaintext — pairing's ceremony does its own crypto and the Session
// is just a bytes pipe. See docs/DESIGN.md §3 L2 for why pairing-mode
// has no AEAD context.
func (s *Stream) Send(msg []byte) error {
	payload := msg
	if s.channel != nil {
		ct, err := s.channel.Encrypt(msg)
		if err != nil {
			return fmt.Errorf("stream: encrypt: %w", err)
		}
		payload = ct
	}
	s.sendMu.Lock()
	defer s.sendMu.Unlock()
	return writeMessage(s.rwc, payload)
}

// Recv reads the next message from the stream. Pairing-mode mirror of
// Send: bytes are returned plaintext when s.channel is nil.
func (s *Stream) Recv(ctx context.Context) ([]byte, error) {
	type result struct {
		data []byte
		err  error
	}
	ch := make(chan result, 1)
	go func() {
		raw, err := readMessage(s.rwc)
		if err != nil {
			ch <- result{err: err}
			return
		}
		if s.channel == nil {
			ch <- result{data: raw}
			return
		}
		plain, err := s.channel.Decrypt(raw)
		ch <- result{data: plain, err: err}
	}()
	select {
	case r := <-ch:
		return r.data, r.err
	case <-ctx.Done():
		return nil, ctx.Err()
	}
}

// Name returns the channel name supplied to OpenStream.
func (s *Stream) Name() string { return s.name }

// CloseWrite half-closes the write side (QUIC STREAM FIN). The peer's
// Recv returns after queued messages, typically with io.EOF. This is
// the RPC-shaped "I am done sending" signal.
func (s *Stream) CloseWrite() error { return closeWrite(s.rwc) }

// Reset aborts the stream (QUIC RESET_STREAM + STOP_SENDING). The
// peer's Recv returns an error without waiting for a clean FIN.
func (s *Stream) Reset() error { return resetStream(s.rwc) }

// Close is write-side FIN — the same as CloseWrite. Use Reset to abort.
func (s *Stream) Close() error { return s.CloseWrite() }

// UnderlyingPairingRWC returns the raw bidirectional byte pipe behind a
// pairing-mode stream (one where the Session has no AEAD channel yet,
// because the pairing ceremony itself is what derives the channel). The
// pairing package uses this to hand the stream to libpigeon's
// pigeon_pair_acceptor / pigeon_pair_initiator via a single-stream
// cwire.GoTransport adapter.
//
// Returns nil if the stream is in activation-mode (s.channel != nil), so
// callers can't accidentally bypass AEAD on a live session.
func (s *Stream) UnderlyingPairingRWC() io.ReadWriteCloser {
	if s.channel != nil {
		return nil
	}
	return s.rwc
}

// Datagram is an unreliable, unordered message channel keyed by a
// pre-agreed varint channel ID.
type Datagram struct {
	name    string
	id      uint64
	session *Session
	rx      chan DatagramPart
}

// Send transmits a logical message on this channel. Small payloads go
// as one whole part (0x00). Larger payloads are split into independently
// AEAD'd parts (0x40 + metadata) so each can be delivered as it arrives
// (🎯T59). The relay forwards each QUIC datagram opaquely.
func (d *Datagram) Send(payload []byte) error {
	if d.session.dgChannel == nil {
		return errors.New("datagram: no AEAD channel (pairing-mode session)")
	}
	tr := d.session.currentTransport()
	if tr == nil {
		return io.ErrClosedPipe
	}
	maxP := d.session.maxDgPayload
	if maxP <= 0 {
		maxP = MaxDatagramPayload
	}

	// Whole-message budget: 1-byte prefix + AEAD(cid||payload).
	// Use a conservative 10-byte varint allowance for channel-id sizing.
	wholeBudget := maxAppChunk(maxP, 1, 10)
	if len(payload) <= wholeBudget {
		plain := EncodeDatagramPlaintext(d.id, payload)
		ct, err := d.session.dgChannel.Encrypt(plain)
		if err != nil {
			return fmt.Errorf("datagram: encrypt: %w", err)
		}
		return tr.SendDatagram(encodePartWire(0, 0, 1, ct))
	}

	// Multi-part: each part has 1+8 outer overhead.
	chunkBudget := maxAppChunk(maxP, 1+FragHeaderSize, 10)
	if chunkBudget < 1 {
		return ErrDatagramTooLarge
	}
	total := (len(payload) + chunkBudget - 1) / chunkBudget
	if total > 65535 {
		return ErrDatagramTooLarge
	}
	if total < 2 {
		total = 2
	}
	msgID := nextFragMsgID.Add(1)
	for i := 0; i < total; i++ {
		start := i * chunkBudget
		end := start + chunkBudget
		if end > len(payload) {
			end = len(payload)
		}
		// Last empty slice only if payload empty multi-path — skip.
		chunk := payload[start:end]
		plain := EncodeDatagramPlaintext(d.id, chunk)
		ct, err := d.session.dgChannel.Encrypt(plain)
		if err != nil {
			return fmt.Errorf("datagram: encrypt part %d: %w", i, err)
		}
		wire := encodePartWire(msgID, uint16(i), uint16(total), ct)
		if err := tr.SendDatagram(wire); err != nil {
			return err
		}
	}
	return nil
}

// Recv blocks until the next part arrives on this channel. Each call
// returns one DatagramPart as soon as its QUIC datagram is received —
// multi-part messages are not reassembled by the library (🎯T59).
func (d *Datagram) Recv(ctx context.Context) (DatagramPart, error) {
	select {
	case part, ok := <-d.rx:
		if !ok {
			return DatagramPart{}, io.ErrClosedPipe
		}
		return part, nil
	case <-ctx.Done():
		return DatagramPart{}, ctx.Err()
	case <-d.session.ctx.Done():
		return DatagramPart{}, io.ErrClosedPipe
	}
}

// Name returns the channel name supplied to Args.Datagrams.
func (d *Datagram) Name() string { return d.name }

// Wire helpers are protogen-generated in wire_gen.go from
// protocol/wireformats.yaml — EncodeStreamHeader, DecodeStreamHeader,
// EncodeDatagramPlaintext, DecodeDatagramPlaintext,
// EncodeRelayGreetingConnect/Register/Listen, DecodeRelayGreeting. Do
// not add hand-rolled equivalents here — extend the YAML instead.
