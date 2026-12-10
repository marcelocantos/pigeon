// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

// Pairing pipes (protocol v2, docs/protocol-v2.md sections 4 and 8).
//
// A pairing ceremony runs on the bridged primary stream of a relay
// connection, before any session exists: message 1 is the first frame
// the responder reads, with no arrival marker. A PairingPipe is that
// stream and nothing more. It is a different type from a Session and
// has no plaintext mode of its own: the pairing package runs the Noise
// handshake and the primary-stream records over it in the C core.
//
// The responder registers a relay-assigned instance (ListenPairing) and
// parks one listen at a time on it (PairingListener.Accept). The
// initiator dials connect:<id> (DialPairing).

import (
	"bytes"
	"context"
	"crypto/tls"
	"errors"
	"fmt"
	"io"
	"sync"
	"time"
)

// abortErrorCode is the QUIC application error code of a v2 abort
// (section 14). A graceful close uses 0.
const abortErrorCode = 0x1

// ErrPairingPipeClosed is returned by a PairingPipe or PairingListener
// that has been closed.
var ErrPairingPipeClosed = errors.New("pigeon: pairing pipe closed")

// PairingListenArgs configures ListenPairing.
type PairingListenArgs struct {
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

	// WebTransport forces WebTransport (HTTP/3) instead of raw QUIC.
	WebTransport bool

	// Admit is the responder's admission check (docs/protocol-v2.md
	// section 5.5), required: before the relay matches an initiator to a
	// parked listen it sends the initiator's message 1 and the challenge
	// R it was made under, and only a true answer admits it. Package
	// pairing checks that the ceremony is open and message 1 decrypts
	// under the token with R as its payload (cwire.PairingAdmitCheck).
	// It must keep no state; it runs on the listener's control reader.
	Admit func(challenge, message1 []byte) bool
}

// PairingListener holds a relay-assigned instance for one pairing
// ceremony: the register control connection, and the listen capability
// that binds listens on the instance to it (section 5.1).
type PairingListener struct {
	relay      string
	cfg        Config
	cred       relayCredential
	control    *transport
	instanceID string

	ctx    context.Context
	cancel context.CancelFunc

	mu     sync.Mutex
	parked *transport // the listen currently waiting for message 1
	closed bool

	// admissionEnded is closed when the admission answerer returned while
	// the listener was open, with admissionErr set first (🎯T97.16).
	admissionEnded chan struct{}
	admissionErr   error
}

// ListenPairing registers with the relay with an empty requested
// instance ID and returns a listener for the relay-assigned ID P that
// the pairing token names.
func ListenPairing(ctx context.Context, args *PairingListenArgs) (*PairingListener, error) {
	if args == nil {
		return nil, errors.New("pigeon.ListenPairing: args is nil")
	}
	if args.Relay == "" {
		return nil, errors.New("pigeon.ListenPairing: Relay is required")
	}
	if args.Admit == nil {
		return nil, errors.New("pigeon.ListenPairing: Admit is required")
	}
	cfg := Config{TLS: args.TLS, Token: args.Token, WebTransport: args.WebTransport}
	control, err := dialRegister(ctx, args.Relay, cfg, nil)
	if err != nil {
		return nil, fmt.Errorf("relay register: %w", err)
	}
	if len(control.listenCapability) == 0 {
		_ = control.Close()
		return nil, errors.New("relay register: no listen capability for a relay-assigned ID")
	}
	cfg.InstanceID = control.instanceID
	lctx, cancel := context.WithCancel(context.Background())
	// The relay's admit requests arrive on the control stream (section
	// 5.5); answering them ends when the control connection does.
	l := &PairingListener{
		relay:          args.Relay,
		cfg:            cfg,
		cred:           relayCredential{listenCapability: control.listenCapability},
		control:        control,
		instanceID:     control.instanceID,
		ctx:            lctx,
		cancel:         cancel,
		admissionEnded: make(chan struct{}),
	}
	go func() {
		err := serveBackendAdmission(control.primary, args.Admit)
		if lctx.Err() == nil {
			// Not our own Close: the relay can admit nothing more, so Accept
			// reports it instead of parking for ever.
			l.admissionErr = err
			close(l.admissionEnded)
			_ = l.Close()
		}
	}()
	return l, nil
}

// admissionEndedErr is ErrAdmissionEnded once admission has ended, else nil.
func (l *PairingListener) admissionEndedErr() error {
	select {
	case <-l.admissionEnded:
		return fmt.Errorf("%w (%v)", ErrAdmissionEnded, l.admissionErr)
	default:
		return nil
	}
}

// InstanceID returns the relay-assigned instance ID P.
func (l *PairingListener) InstanceID() string { return l.instanceID }

// Accept parks one listen on P and returns the pipe once its first byte
// arrives, which is the only sign that the relay has bridged an
// initiator onto it (section 14). The relay holds each parked listen
// until a client connects, so Accept can block indefinitely; cancel ctx
// or Close the listener to stop it.
func (l *PairingListener) Accept(ctx context.Context) (*PairingPipe, error) {
	if err := l.admissionEndedErr(); err != nil {
		return nil, err
	}
	l.mu.Lock()
	if l.closed {
		l.mu.Unlock()
		return nil, ErrPairingPipeClosed
	}
	l.mu.Unlock()

	tr, err := dialListen(ctx, l.relay, l.instanceID, l.cfg, l.cred)
	if err != nil {
		return nil, fmt.Errorf("relay listen: %w", err)
	}
	l.mu.Lock()
	if l.closed {
		l.mu.Unlock()
		_ = tr.Close()
		return nil, ErrPairingPipeClosed
	}
	l.parked = tr
	l.mu.Unlock()

	// Wait for the first byte of message 1. Cancellation closes the
	// transport, which unblocks the read.
	first := make([]byte, 1)
	readDone := make(chan error, 1)
	go func() {
		_, err := io.ReadFull(tr.primary, first)
		readDone <- err
	}()
	select {
	case err = <-readDone:
	case <-ctx.Done():
		_ = tr.Close()
		<-readDone
		err = ctx.Err()
	case <-l.ctx.Done():
		_ = tr.Close()
		<-readDone
		err = ErrPairingPipeClosed
		if ended := l.admissionEndedErr(); ended != nil {
			err = ended
		}
	}
	l.mu.Lock()
	l.parked = nil
	l.mu.Unlock()
	if err != nil {
		_ = tr.Close()
		return nil, fmt.Errorf("await initiator: %w", err)
	}
	return &PairingPipe{tr: tr, r: io.MultiReader(bytes.NewReader(first), tr.primary)}, nil
}

// Close stops parking listens on P and deregisters it. Pipes already
// returned by Accept are independent and stay open.
func (l *PairingListener) Close() error {
	l.mu.Lock()
	if l.closed {
		l.mu.Unlock()
		return nil
	}
	l.closed = true
	parked := l.parked
	l.parked = nil
	l.mu.Unlock()
	l.cancel()
	if parked != nil {
		_ = parked.Close()
	}
	return l.control.Close()
}

// PairingDialArgs configures DialPairing.
type PairingDialArgs struct {
	// Relay is the relay URL from the pairing token.
	Relay string

	// InstanceID is the relay-assigned instance ID P from the token.
	InstanceID string

	// TLS is the TLS configuration for the relay connection. nil ⇒ the
	// system roots and a hostname check against the relay URL's host
	// (🎯T72.2), checked before the greeting (and any bearer token) is
	// sent. For a private or self-signed relay set RootCAs; skipping
	// verification takes an explicit InsecureSkipVerify.
	TLS *tls.Config

	// Token is an optional bearer token presented to the relay.
	Token string

	// WebTransport forces WebTransport (HTTP/3) instead of raw QUIC.
	WebTransport bool
}

// DialPairing dials connect:<InstanceID> and returns the pipe once the
// relay has sent its admission challenge (AdmitChallenge), which message
// 1 must carry. The relay bridges the pipe to a parked listen only once
// the responder admits message 1 (docs/protocol-v2.md section 5.5).
func DialPairing(ctx context.Context, args *PairingDialArgs) (*PairingPipe, error) {
	if args == nil {
		return nil, errors.New("pigeon.DialPairing: args is nil")
	}
	if args.Relay == "" || args.InstanceID == "" {
		return nil, errors.New("pigeon.DialPairing: Relay and InstanceID are required")
	}
	cfg := Config{TLS: args.TLS, Token: args.Token, WebTransport: args.WebTransport}
	tr, err := dialInitiator(ctx, args.Relay, args.InstanceID, cfg)
	if err != nil {
		return nil, fmt.Errorf("relay connect: %w", err)
	}
	return &PairingPipe{tr: tr, r: tr.primary}, nil
}

// PairingPipe is the bridged primary stream of a pairing connection: a
// framed byte pipe (4-byte big-endian length prefix, section 4). Only
// the pairing ceremony uses it; it never carries application data.
type PairingPipe struct {
	tr *transport
	r  io.Reader

	writeMu   sync.Mutex
	closeOnce sync.Once
}

// AdmitChallenge is the relay's admission challenge R on an initiator's
// pipe (docs/protocol-v2.md section 5.5): message 1's payload. nil on a
// responder's pipe.
func (p *PairingPipe) AdmitChallenge() []byte {
	return append([]byte(nil), p.tr.admitChallenge...)
}

// ReadFrame reads one frame. A length over MaxMessageSize (1 MiB) is
// refused before anything is allocated (section 4). A clean end of the
// peer's direction is io.EOF.
func (p *PairingPipe) ReadFrame() ([]byte, error) {
	return readMessage(p.r)
}

// WriteFrame writes one frame.
func (p *PairingPipe) WriteFrame(data []byte) error {
	p.writeMu.Lock()
	defer p.writeMu.Unlock()
	return writeMessage(p.tr.primary, data)
}

// CloseWrite ends this side's direction of the primary stream (FIN).
func (p *PairingPipe) CloseWrite() error {
	return closeWrite(p.tr.primary)
}

// SetDeadline bounds every read and write until it is changed; the zero
// time clears it. The pairing package uses it for the handshake
// deadline (section 14).
func (p *PairingPipe) SetDeadline(t time.Time) error {
	d, ok := p.tr.primary.(deadliner)
	if !ok {
		return errors.New("pigeon: pairing pipe stream has no deadlines")
	}
	if err := d.SetReadDeadline(t); err != nil {
		return err
	}
	return d.SetWriteDeadline(t)
}

// Close closes the connection gracefully (application error 0x0).
func (p *PairingPipe) Close() error {
	var err error
	p.closeOnce.Do(func() { err = p.tr.Close() })
	return err
}

// Abort closes the connection with application error 0x1 and an empty
// reason: the v2 abort, which tells the peer nothing (section 14).
func (p *PairingPipe) Abort() error {
	var err error
	p.closeOnce.Do(func() {
		if p.tr.abort != nil {
			err = p.tr.abort()
			return
		}
		err = p.tr.Close()
	})
	return err
}
