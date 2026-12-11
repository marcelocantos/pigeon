// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build csdke2e && pigeon_tamper

package csdke2e

import (
	"context"
	"errors"
	"fmt"
	"io"
	"os"
	"time"

	"github.com/marcelocantos/pigeon"
	"github.com/marcelocantos/pigeon/cwire"
)

// --- Go ------------------------------------------------------------------

type goPeer struct {
	sess *pigeon.Session
}

func goKind(err error) string {
	switch {
	case err == nil:
		return ""
	case errors.Is(err, io.EOF):
		return kEOF
	case errors.Is(err, pigeon.ErrStreamTruncated):
		return kTruncated
	case errors.Is(err, pigeon.ErrStreamReset):
		return kReset
	case errors.Is(err, cwire.ErrAuthentication):
		return kAuth
	case errors.Is(err, cwire.ErrProtocol):
		return kProtocol
	case errors.Is(err, pigeon.ErrSessionAborted):
		return kAborted
	case errors.Is(err, pigeon.ErrSessionLost):
		return kLost
	case errors.Is(err, context.DeadlineExceeded):
		return kTimeout
	case errors.Is(err, pigeon.ErrPeerClosed):
		return kPeerClosed
	case errors.Is(err, pigeon.ErrSessionClosed):
		return kLocalClosed
	}
	return "other:" + err.Error()
}

func (p *goPeer) open(name string) (pstream, string) {
	ctx, cancel := context.WithTimeout(context.Background(), 5*time.Second)
	defer cancel()
	st, err := p.sess.OpenStream(ctx, name)
	if err != nil {
		return nil, goKind(err)
	}
	return &goStream{st}, ""
}

func (p *goPeer) accept(name string, within time.Duration) (pstream, string) {
	ctx, cancel := context.WithTimeout(context.Background(), within)
	defer cancel()
	st, err := p.sess.AcceptStream(ctx, name)
	if err != nil {
		return nil, goKind(err)
	}
	return &goStream{st}, ""
}

func (p *goPeer) dgSend(ch string, payload []byte) string {
	return goKind(p.sess.Datagram(ch).Send(payload))
}

func (p *goPeer) dgRecv(ch string, within time.Duration) ([]byte, string) {
	ctx, cancel := context.WithTimeout(context.Background(), within)
	defer cancel()
	part, err := p.sess.Datagram(ch).Recv(ctx)
	if err != nil {
		if kind := goKind(err); kind != "" {
			return nil, kind
		}
	}
	return part.Payload, ""
}

func (p *goPeer) finish(initiator bool, within time.Duration) string {
	if initiator {
		// Session.Close sends the close record and waits (bounded) for
		// the peer's; the session's Err then says how it ended.
		_ = p.sess.Close()
	}
	select {
	case <-p.sess.Done():
	case <-time.After(within):
		return kStillOpen
	}
	err := p.sess.Err()
	if !initiator {
		_ = p.sess.Close()
	}
	return goKind(err)
}

func (p *goPeer) free() { _ = p.sess.Close() }

type goStream struct{ st *pigeon.Stream }

func (s *goStream) send(b []byte) string { return goKind(s.st.Send(b)) }
func (s *goStream) closeWrite() string   { return goKind(s.st.CloseWrite()) }
func (s *goStream) recv(within time.Duration) ([]byte, string) {
	ctx, cancel := context.WithTimeout(context.Background(), within)
	defer cancel()
	b, err := s.st.Recv(ctx)
	if err != nil {
		return nil, goKind(err)
	}
	return b, ""
}

// --- C -------------------------------------------------------------------

type cPeerImpl struct {
	s    *sessionHandle
	dgs  map[string]*datagramHandle
	conn *connectionHandle // client side only
	lis  *listenerHandle   // responder side only
	buf  []byte
	// end is the session's end as the primary stream says it (the peer's
	// close record, or how the stream ended), once it has been read. A C
	// session reads its primary stream only when asked (awaitClose), and
	// the record is read once.
	end *int
}

// awaitClose reads the primary stream for the peer's close record, once,
// and remembers what it found.
func (p *cPeerImpl) awaitClose() int {
	if p.end == nil {
		rc := p.s.awaitCloseRC()
		p.end = &rc
	}
	return *p.end
}

func newCPeer(s *sessionHandle, conn *connectionHandle, lis *listenerHandle) (*cPeerImpl, error) {
	p := &cPeerImpl{s: s, conn: conn, lis: lis, dgs: map[string]*datagramHandle{}, buf: make([]byte, 64<<10)}
	for _, ch := range wlChannels {
		d, err := s.datagram(ch)
		if err != nil {
			return nil, err
		}
		p.dgs[ch] = d
	}
	return p, nil
}

// cKind maps a PIGEON_ERR_* code from a stream or datagram call.
func cKind(rc int) string {
	switch rc {
	case errEOF:
		return kEOF
	case cErrTruncated:
		return kTruncated
	case cErrReset:
		return kReset
	case cErrAuth:
		return kAuth
	case cErrProtocol:
		return kProtocol
	case cErrAborted:
		return kAborted
	case cErrSessionLost:
		return kLost
	case cErrTimeout:
		return kTimeout
	}
	return fmt.Sprintf("other:rc%d", rc)
}

func (p *cPeerImpl) open(name string) (pstream, string) {
	p.s.setDeadline(5 * time.Second)
	st, err := p.s.openStream(name)
	if err != nil {
		return nil, "other:" + err.Error()
	}
	return &cStream{p: p, st: st}, ""
}

// slow reports a C call that took long, when TAMPER_DEBUG is set.
func slow(what string, start time.Time) {
	if d := time.Since(start); d > 400*time.Millisecond && os.Getenv("TAMPER_DEBUG") != "" {
		fmt.Fprintf(os.Stderr, "tamper debug: %s took %v\n", what, d)
	}
}

func (p *cPeerImpl) accept(name string, within time.Duration) (pstream, string) {
	defer slow("accept "+name, time.Now())
	end := time.Now().Add(within)
	for {
		left := time.Until(end)
		if left <= 0 {
			return nil, kTimeout
		}
		slice := left
		if slice > 500*time.Millisecond {
			slice = 500 * time.Millisecond
		}
		p.s.setDeadline(slice)
		t0 := time.Now()
		st, rc := p.s.acceptStreamRC(name)
		if os.Getenv("TAMPER_DEBUG") != "" {
			fmt.Fprintf(os.Stderr, "tamper debug: acceptStreamRC(%s) slice=%v rc=%d took %v\n", name, slice, rc, time.Since(t0))
		}
		if rc == 0 {
			return &cStream{p: p, st: st}, ""
		}
		if !p.s.alive() || p.s.aborted() {
			if p.s.aborted() {
				return nil, kAborted
			}
			// The connection ended while this accept waited. A C session
			// reads its primary stream only when asked, so the accept alone
			// cannot tell the peer's clean close (its record is in the
			// transport) from a lost connection: ask, as the end of the
			// session would, so a clean end is named as one. Without this a
			// stream that never arrived (a reset discarded its open frame)
			// ended "lost" whenever the relay closed the connection a moment
			// before the accept's own deadline.
			p.s.setDeadline(2 * time.Second)
			if p.awaitClose() == 0 {
				return nil, kPeerClosed
			}
			return nil, kLost
		}
	}
}

func (p *cPeerImpl) dgSend(ch string, payload []byte) string {
	if err := p.dgs[ch].Send(payload); err != nil {
		return "other:" + err.Error()
	}
	return ""
}

func (p *cPeerImpl) dgRecv(ch string, within time.Duration) ([]byte, string) {
	defer slow("dgRecv", time.Now())
	p.s.setDeadline(within)
	n := p.dgs[ch].recvInto(p.buf)
	if n >= 0 {
		return append([]byte(nil), p.buf[:n]...), ""
	}
	return nil, cKind(n)
}

// dgAccount is the receiver's ledger of datagrams (see dgAccounter).
func (p *cPeerImpl) dgAccount() (arrived, queued, dropped uint64) { return p.s.dgramAccount() }

func (p *cPeerImpl) finish(initiator bool, within time.Duration) string {
	defer slow("finish", time.Now())
	p.s.setDeadline(within)
	if initiator {
		if rc := p.s.closeRC(); rc != 0 {
			return cSessionKind(rc, p.s)
		}
		rc := p.awaitClose()
		if rc == 0 {
			return kPeerClosed
		}
		return cSessionKind(rc, p.s)
	}
	rc := p.awaitClose()
	if rc == 0 {
		_ = p.s.closeRC()
		return kPeerClosed
	}
	return cSessionKind(rc, p.s)
}

func cSessionKind(rc int, s *sessionHandle) string {
	switch rc {
	case cErrSessionLost:
		return kLost
	case cErrTimeout:
		return kStillOpen
	case cErrAuth:
		return kAuth
	case cErrProtocol:
		return kProtocol
	case cErrAborted:
		return kAborted
	}
	if s.aborted() {
		return kAborted
	}
	if rc == -1 && !s.alive() {
		return kLost // PIGEON_ERR on a connection that ended
	}
	return cKind(rc)
}

func (p *cPeerImpl) free() {
	if p.conn != nil {
		p.conn.Close()
	}
	if p.lis != nil {
		p.s.Close()
		p.lis.Close()
	}
}

type cStream struct {
	p  *cPeerImpl
	st *streamHandle
}

func (s *cStream) send(b []byte) string {
	if err := s.st.Send(b); err != nil {
		return "other:" + err.Error()
	}
	return ""
}

func (s *cStream) closeWrite() string {
	if err := s.st.CloseWrite(); err != nil {
		return "other:" + err.Error()
	}
	return ""
}

func (s *cStream) recv(within time.Duration) ([]byte, string) {
	defer slow("stream recv", time.Now())
	s.p.s.setDeadline(within)
	n := s.st.recvInto(s.p.buf)
	if n >= 0 {
		return append([]byte(nil), s.p.buf[:n]...), ""
	}
	return nil, cKind(n)
}
