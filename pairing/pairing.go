// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Package pairing performs the pigeon v2 device-pairing ceremony
// (docs/protocol-v2.md section 8).
//
// The responder (the device that shows the QR code) registers a
// relay-assigned instance P and mints a token: its static public key,
// a one-time psk, an expiry, P and the relay URL. The initiator (the
// device that scans it) dials connect:P and both run the
// Noise_IKpsk2 "pair" handshake in the C core. The psk and the static
// keys authenticate the pairing; the 6-digit code, which exists only
// after the handshake completes, lets the users check that the device in
// their hand is the one that paired. Each side stores a
// *crypto.PairingRecord only if its own user and the peer both accepted.
//
// Responder side (a backend that accepts new clients):
//
//	pairer, err := pairing.Register(ctx, &pairing.Args{
//	    Relay:    "https://relay.example.com",
//	    Identity: identity,
//	})
//	defer pairer.Close()
//	cer, err := pairer.Accept(ctx)
//	defer cer.Close()
//	// display cer.Token (QR code), then:
//	code, err := cer.Code(ctx)
//	// show code; on the user's yes:
//	rec, err := cer.Confirm(ctx)
//	// on the user's no: cer.Reject(ctx)
//
// Initiator side (one-shot, given the token text):
//
//	cer, err := pairing.Initiate(ctx, &pairing.InitiateArgs{
//	    Rendezvous: token,
//	    Identity:   identity,
//	})
//	defer cer.Close()
//	code, err := cer.Code(ctx)
//	rec, err := cer.Confirm(ctx)
//
// The token is a bearer secret: it is never sent to the relay, logged
// or stored after the ceremony, and it pairs at most once.
package pairing

import (
	"context"
	"crypto/tls"
	"errors"
	"fmt"
	"sync"
	"time"

	"github.com/marcelocantos/pigeon"
	"github.com/marcelocantos/pigeon/crypto"
	"github.com/marcelocantos/pigeon/cwire"
)

// DefaultTokenTTL is how long a token stays valid when Args.TokenTTL is
// zero.
const DefaultTokenTTL = 5 * time.Minute

// handshakeDeadline bounds the handshake, including the confirm record
// (section 14): on the responder from the first byte of message 1, on
// the initiator from the relay's admission challenge.
const handshakeDeadline = 10 * time.Second

// rejectLinger bounds how long Reject keeps the connection open so the
// peer, once its own user has decided, can read the reject verdict and
// report ErrRejected instead of a lost connection.
const rejectLinger = 10 * time.Second

// Errors a ceremony reports.
var (
	// ErrRejected: a verdict was reject; neither side stores a record.
	ErrRejected = cwire.ErrPairingRejected
	// ErrTokenExpired: the token expired (checked by the initiator before
	// any network I/O, and by the responder against its own clock).
	ErrTokenExpired = cwire.ErrTokenExpired
	// ErrTokenUsed: the token already paired once.
	ErrTokenUsed = cwire.ErrTokenUsed
	// ErrHandshake: the handshake failed (wrong token, wrong key,
	// tampering, timeout).
	ErrHandshake = cwire.ErrPairingHandshake
	// ErrNoCode: Confirm or Reject before the confirmation code exists.
	ErrNoCode = errors.New("pairing: no confirmation code yet")
	// ErrDecided: Confirm or Reject after a verdict was already sent.
	ErrDecided = errors.New("pairing: verdict already sent")
	// ErrClosed: the ceremony was closed.
	ErrClosed = errors.New("pairing: ceremony closed")
)

// Args configures the responder side of pairing.
type Args struct {
	Relay    string
	Identity crypto.Identity

	// TLS is the TLS configuration for the relay dials during the
	// ceremony, as pigeon.RegisterArgs.TLS: nil ⇒ the system roots and a
	// hostname check (🎯T72.2).
	TLS *tls.Config

	// Token is the relay registration token, as pigeon.RegisterArgs.Token.
	// Every ceremony's register and listen greetings carry it, so a relay
	// that requires one (BearerTokenAuth) admits the pairing; empty sends
	// none. Not part of the pairing token shown to the initiator.
	Token string

	// TokenTTL is how long each token stays valid; zero means
	// DefaultTokenTTL.
	TokenTTL time.Duration
}

// InitiateArgs configures the initiator side of pairing.
type InitiateArgs struct {
	// Rendezvous is the token text (base64url-nopad) from the QR code.
	Rendezvous string
	Identity   crypto.Identity

	// TLS is the TLS configuration for the relay dial, as
	// pigeon.ConnectArgs.TLS: nil ⇒ the system roots and a hostname check
	// (🎯T72.2).
	TLS *tls.Config
}

// Pairer is the long-lived responder. Each Accept starts one ceremony
// with a fresh relay-assigned instance and token.
type Pairer struct {
	args   *Args
	mu     sync.Mutex
	closed bool
	ctx    context.Context
	cancel context.CancelFunc
}

// Register creates a Pairer ready to accept new pairings.
func Register(ctx context.Context, args *Args) (*Pairer, error) {
	if args == nil {
		return nil, fmt.Errorf("pairing.Register: args is nil")
	}
	if args.Relay == "" {
		return nil, fmt.Errorf("pairing.Register: Relay is required")
	}
	if args.Identity == nil {
		return nil, fmt.Errorf("pairing.Register: Identity is required")
	}
	if args.TokenTTL < 0 {
		return nil, fmt.Errorf("pairing.Register: TokenTTL is negative")
	}
	pCtx, cancel := context.WithCancel(ctx)
	return &Pairer{args: args, ctx: pCtx, cancel: cancel}, nil
}

// InstanceID returns the backend's stable instance ID (its identity's).
func (p *Pairer) InstanceID() string { return p.args.Identity.InstanceID() }

// Close releases the Pairer and aborts every ceremony it started.
func (p *Pairer) Close() error {
	p.mu.Lock()
	defer p.mu.Unlock()
	if !p.closed {
		p.closed = true
		p.cancel()
	}
	return nil
}

// Accept starts one ceremony: it registers a relay-assigned instance P,
// mints the token and returns at once. Display Ceremony.Token (as a QR
// code or text); the ceremony then waits for an initiator in the
// background. Until the token expires, failed handshakes (a wrong or
// missing psk, tampering, a timeout) do not use it up, and the
// ceremony keeps listening on P.
func (p *Pairer) Accept(ctx context.Context) (*Ceremony, error) {
	ttl := p.args.TokenTTL
	if ttl == 0 {
		ttl = DefaultTokenTTL
	}
	// The token exists only once the relay has assigned P, so the
	// admission check (section 5.5) reaches it through the ceremony.
	cer := newCeremony(p.ctx, p.args.Identity)
	listener, err := pigeon.ListenPairing(ctx, &pigeon.PairingListenArgs{
		Relay: p.args.Relay,
		TLS:   p.args.TLS,
		Token: p.args.Token,
		Admit: cer.admit,
	})
	if err != nil {
		cer.cancel()
		return nil, fmt.Errorf("relay register: %w", err)
	}
	token, err := cwire.NewPairingToken(&cwire.NewPairingTokenArgs{
		ResponderStaticPublic: p.args.Identity.PublicKey(),
		RelayInstanceID:       listener.InstanceID(),
		RelayURL:              p.args.Relay,
		Expiry:                time.Now().Add(ttl),
	})
	if err != nil {
		cer.cancel()
		_ = listener.Close()
		return nil, fmt.Errorf("mint token: %w", err)
	}
	text, err := token.Text()
	if err != nil {
		token.Free()
		cer.cancel()
		_ = listener.Close()
		return nil, fmt.Errorf("encode token: %w", err)
	}

	// The ceremony is rooted at the Pairer so Pairer.Close aborts it too.
	cer.mu.Lock()
	cer.Token = text
	cer.listener = listener
	cer.token = token
	cer.mu.Unlock()
	// At expiry the responder discards the psk, aborts any handshake in
	// progress and stops parking listens on P (section 8.3).
	cer.expiry = time.AfterFunc(ttl, cer.expire)
	go runAcceptor(cer.ctx, cer)
	return cer, nil
}

// Initiate decodes the token, rejects it if it has expired (before any
// network I/O), dials the relay, and runs the handshake in the
// background.
func Initiate(ctx context.Context, args *InitiateArgs) (*Ceremony, error) {
	if args == nil {
		return nil, fmt.Errorf("pairing.Initiate: args is nil")
	}
	if args.Rendezvous == "" {
		return nil, fmt.Errorf("pairing.Initiate: Rendezvous token is required")
	}
	if args.Identity == nil {
		return nil, fmt.Errorf("pairing.Initiate: Identity is required")
	}
	token, err := cwire.DecodePairingToken(args.Rendezvous)
	if err != nil {
		return nil, fmt.Errorf("pairing.Initiate: %w", err)
	}
	if token.Expired(time.Now()) {
		token.Free()
		return nil, fmt.Errorf("pairing.Initiate: %w", ErrTokenExpired)
	}
	pipe, err := pigeon.DialPairing(ctx, &pigeon.PairingDialArgs{
		Relay:      token.RelayURL(),
		InstanceID: token.RelayInstanceID(),
		TLS:        args.TLS,
	})
	if err != nil {
		token.Free()
		return nil, fmt.Errorf("relay connect: %w", err)
	}
	// Root the ceremony at the caller's ctx; Close cancels it.
	cer := newCeremony(ctx, args.Identity)
	cer.pipe = pipe
	cer.token = token
	go runInitiator(cer.ctx, cer)
	return cer, nil
}

// Ceremony is one in-flight pairing.
//
// Always defer Close. Close before a verdict aborts the ceremony (the
// peer sees the connection end and stores nothing); after Confirm or
// Reject it is cleanup. Idempotent.
type Ceremony struct {
	// Token is the token text to display (responder only; empty on the
	// initiator).
	Token string

	identity crypto.Identity
	ctx      context.Context
	cancel   context.CancelFunc
	runDone  chan struct{} // closed when the handshake goroutine exits

	codeReady chan struct{}
	codeOnce  sync.Once
	code      string
	codeErr   error

	mu        sync.Mutex
	closed    bool
	expired   bool
	listener  *pigeon.PairingListener // responder: until the handshake completes
	expiry    *time.Timer             // responder
	token     *cwire.PairingToken     // until the handshake completes
	pipe      *pigeon.PairingPipe     // the attempt in progress, then the paired pipe
	pairing   *cwire.Pairing          // set once the handshake completed
	finishing bool                    // Confirm or Reject is running
	decided   bool                    // a verdict was sent
}

func newCeremony(parent context.Context, identity crypto.Identity) *Ceremony {
	ctx, cancel := context.WithCancel(parent)
	return &Ceremony{
		identity:  identity,
		ctx:       ctx,
		cancel:    cancel,
		runDone:   make(chan struct{}),
		codeReady: make(chan struct{}),
	}
}

// Code blocks until the 6-digit confirmation code exists (the handshake
// has completed), then returns it, or returns why the handshake failed.
func (c *Ceremony) Code(ctx context.Context) (string, error) {
	select {
	case <-c.codeReady:
		return c.code, c.codeErr
	case <-ctx.Done():
		return "", ctx.Err()
	}
}

// Confirm records the user's "the codes match": it sends the accept
// verdict and waits for the peer's. It returns the record to store when
// the peer accepted too, and ErrRejected when it did not. Confirm before
// the code exists returns ErrNoCode.
func (c *Ceremony) Confirm(ctx context.Context) (*crypto.PairingRecord, error) {
	return c.finish(ctx, true)
}

// Reject records the user's "the codes differ" (or "cancel"): it sends
// the reject verdict and ends the ceremony. Nothing is stored on either
// side. It returns once the peer has read the reject (after its own user
// decided) or after a short linger. Reject before the code exists
// returns ErrNoCode; use Close.
func (c *Ceremony) Reject(ctx context.Context) error {
	_, err := c.finish(ctx, false)
	if errors.Is(err, ErrRejected) {
		return nil
	}
	return err
}

func (c *Ceremony) finish(ctx context.Context, accept bool) (*crypto.PairingRecord, error) {
	c.mu.Lock()
	switch {
	case c.closed:
		c.mu.Unlock()
		return nil, ErrClosed
	case c.pairing == nil:
		c.mu.Unlock()
		return nil, ErrNoCode
	case c.decided || c.finishing:
		c.mu.Unlock()
		return nil, ErrDecided
	}
	c.finishing = true
	p, pipe := c.pairing, c.pipe
	c.mu.Unlock()

	// The verdict wait is the users' time, not the handshake's, so an
	// accept has no deadline: ctx (or Close) aborts it. A reject lingers
	// only long enough for the peer to read it.
	if !accept {
		if err := pipe.SetDeadline(time.Now().Add(rejectLinger)); err != nil {
			c.mu.Lock()
			c.finishing = false
			c.mu.Unlock()
			return nil, err
		}
	}
	var rec *crypto.PairingRecord
	var err error
	done := make(chan struct{})
	go func() {
		defer close(done)
		rec, err = p.Finish(accept, c.identity.PublicKey())
	}()
	select {
	case <-done:
	case <-ctx.Done():
		_ = pipe.Abort()
		<-done
		rec, err = nil, ctx.Err()
	case <-c.ctx.Done():
		_ = pipe.Abort()
		<-done
		rec, err = nil, ErrClosed
	}

	c.mu.Lock()
	c.finishing = false
	c.decided = true
	c.pairing = nil
	c.mu.Unlock()
	p.Free()
	switch {
	case err == nil:
		_ = pipe.Close()
		return rec, nil
	case errors.Is(err, ErrRejected):
		_ = pipe.Close() // a decided ceremony, not an abort
	default:
		_ = pipe.Abort()
	}
	return nil, err
}

// Close releases the ceremony. Before a verdict it aborts: the
// connection closes with the abort code and neither side stores a
// record. Safe to call any time; idempotent.
func (c *Ceremony) Close() error {
	c.mu.Lock()
	if c.closed {
		c.mu.Unlock()
		return nil
	}
	c.closed = true
	listener, pipe := c.listener, c.pipe
	finishing := c.finishing
	if c.expiry != nil {
		c.expiry.Stop()
	}
	c.mu.Unlock()

	// Cancel first so a parked listen or a handshake read unwinds.
	c.cancel()
	if listener != nil {
		_ = listener.Close()
	}
	if pipe != nil && !finishing {
		_ = pipe.Abort()
	}
	<-c.runDone

	// A running Confirm or Reject frees the pairing itself once its
	// aborted Finish returns.
	c.mu.Lock()
	var p *cwire.Pairing
	if !c.finishing {
		p = c.pairing
		c.pairing = nil
	}
	token := c.token
	c.token = nil
	c.mu.Unlock()
	if p != nil {
		p.Free()
	}
	token.Free()
	c.signalCode("", ErrClosed)
	return nil
}

// admit is the responder's admission check (docs/protocol-v2.md section
// 5.5): the ceremony is open (a token, unexpired and unused, and no
// handshake completed) and message 1 decrypts under the token with R as
// its payload. Stateless; it runs on the listener's control reader.
func (c *Ceremony) admit(challenge, message1 []byte) bool {
	c.mu.Lock()
	defer c.mu.Unlock()
	if c.closed || c.expired || c.token == nil || c.pairing != nil {
		return false
	}
	return cwire.PairingAdmitCheck(c.token, c.identity, challenge, message1) == nil
}

// expire runs at the token's expiry on the responder.
func (c *Ceremony) expire() {
	c.mu.Lock()
	if c.pairing != nil || c.closed {
		c.mu.Unlock() // the handshake completed in time; the verdicts may take longer
		return
	}
	c.expired = true
	listener, pipe := c.listener, c.pipe
	c.mu.Unlock()
	if listener != nil {
		_ = listener.Close()
	}
	if pipe != nil {
		_ = pipe.Abort()
	}
}

func (c *Ceremony) signalCode(code string, err error) {
	c.codeOnce.Do(func() {
		c.code = code
		c.codeErr = err
		close(c.codeReady)
	})
}

// handshakeDone hands the completed handshake to the ceremony and
// releases what only the handshake needed: the token (its psk is gone)
// and, on the responder, the relay instance P.
func (c *Ceremony) handshakeDone(pipe *pigeon.PairingPipe, p *cwire.Pairing) error {
	code, err := p.Code()
	if err != nil {
		return err
	}
	if err := pipe.SetDeadline(time.Time{}); err != nil {
		return err
	}
	c.mu.Lock()
	if c.closed {
		c.mu.Unlock()
		return ErrClosed
	}
	c.pipe = pipe
	c.pairing = p
	token, listener := c.token, c.listener
	c.token, c.listener = nil, nil
	if c.expiry != nil {
		c.expiry.Stop()
	}
	c.mu.Unlock()
	token.Free()
	if listener != nil {
		_ = listener.Close()
	}
	c.signalCode(code, nil)
	return nil
}

// failure maps a handshake failure to what Code reports.
func (c *Ceremony) failure(err error) error {
	c.mu.Lock()
	closed, expired := c.closed, c.expired
	c.mu.Unlock()
	switch {
	case closed:
		return ErrClosed
	case expired:
		return ErrTokenExpired
	}
	return err
}

// runAcceptor is the responder's handshake loop: park a listen on P,
// run one handshake attempt on the initiator that arrives, and repeat
// after a failed attempt until one completes or the ceremony ends. The
// handshake itself (message 1, message 2, the confirm record) runs in the
// C core.
func runAcceptor(ctx context.Context, cer *Ceremony) {
	defer close(cer.runDone)
	for {
		pipe, err := cer.listener.Accept(ctx)
		if err != nil {
			cer.signalCode("", cer.failure(fmt.Errorf("accept initiator: %w", err)))
			return
		}
		cer.mu.Lock()
		if cer.closed || cer.expired {
			cer.mu.Unlock()
			_ = pipe.Abort()
			cer.signalCode("", cer.failure(ErrClosed))
			return
		}
		cer.pipe = pipe
		token := cer.token
		cer.mu.Unlock()

		p, err := attemptResponder(pipe, token, cer.identity)
		if err == nil {
			if err = cer.handshakeDone(pipe, p); err == nil {
				return
			}
			p.Free()
		}
		_ = pipe.Abort()
		cer.mu.Lock()
		cer.pipe = nil
		cer.mu.Unlock()
		// A used or expired token, or the end of the ceremony, is final;
		// any other failure leaves the psk unconsumed for the next try.
		if errors.Is(err, ErrTokenUsed) || errors.Is(err, ErrTokenExpired) || ctx.Err() != nil {
			cer.signalCode("", cer.failure(err))
			return
		}
	}
}

// attemptResponder runs one responder handshake under the deadline.
func attemptResponder(pipe *pigeon.PairingPipe, token *cwire.PairingToken, identity crypto.Identity) (*cwire.Pairing, error) {
	if err := pipe.SetDeadline(time.Now().Add(handshakeDeadline)); err != nil {
		return nil, err
	}
	p, err := cwire.NewPairingResponder(&cwire.PairingArgs{Pipe: pipe, Token: token, Identity: identity})
	if err != nil {
		return nil, err
	}
	if err := p.Handshake(); err != nil {
		p.Free()
		return nil, err
	}
	return p, nil
}

// runInitiator runs the initiator's handshake on the dialled pipe.
func runInitiator(ctx context.Context, cer *Ceremony) {
	defer close(cer.runDone)
	cer.mu.Lock()
	pipe, token := cer.pipe, cer.token
	cer.mu.Unlock()

	err := pipe.SetDeadline(time.Now().Add(handshakeDeadline))
	var p *cwire.Pairing
	if err == nil {
		p, err = cwire.NewPairingInitiator(&cwire.PairingArgs{
			Pipe: pipe, Token: token, Identity: cer.identity, Challenge: pipe.AdmitChallenge(),
		})
	}
	if err == nil {
		if err = p.Handshake(); err != nil {
			p.Free()
		}
	}
	if err == nil {
		if err = cer.handshakeDone(pipe, p); err != nil {
			p.Free()
		}
	}
	if err != nil {
		_ = pipe.Abort()
		if ctx.Err() != nil {
			err = ErrClosed
		}
		cer.signalCode("", cer.failure(err))
	}
}
