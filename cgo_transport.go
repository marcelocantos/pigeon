// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

// #include <stdlib.h>
import "C"

import (
	"context"
	"errors"
	"io"
	"sync"
	"sync/atomic"
	"unsafe"

	"github.com/marcelocantos/pigeon/cwire"
)

// sessionTransport is the transport a session's C core runs on: a
// cwire.GoTransport over the session's current carrier (the relay
// connection, then a direct LAN connection after an upgrade).
//
// The record layer's counters live in the C session, so they are per
// session, not per carrier (docs/protocol-v2.md section 11.5): a carrier
// swap changes where new streams and datagrams go, never their numbers
// or keys. Each carrier gets an accept pump and a datagram pump feeding
// one queue, so the C core's accept and datagram receive see both
// carriers during a swap. The primary stream's handle moves to the new
// carrier's control stream, which then carries the session's close
// record.
//
// Stream handles are C-malloc'd 1-byte stubs keyed into handles; the
// C core treats them as opaque. ReleaseStream frees one once the session
// has freed the stream that used it.
type sessionTransport struct {
	ctx context.Context // the session's: ends the pumps and blocked receives

	mu      sync.Mutex
	openCtx context.Context // see SetOpenContext
	carrier *transport
	handles map[unsafe.Pointer]io.ReadWriteCloser

	accepted  chan io.ReadWriteCloser
	datagrams chan stampedDatagram
	pumps     sync.WaitGroup

	// arrivals counts datagrams the pumps have received; each queued
	// datagram carries its number. readMark is arrivals as of the last
	// stream frame the core read: before key confirmation that frame is
	// the confirm record, so DiscardDatagrams drops exactly the datagrams
	// that arrived before it (docs/protocol-v2.md section 7) and keeps the
	// ones the initiator sent after it, which may arrive while the core is
	// still verifying.
	arrivals atomic.Uint64
	readMark atomic.Uint64
}

// stampedDatagram is a received datagram and its arrival number.
type stampedDatagram struct {
	data []byte
	seq  uint64
}

// sessionDatagramQueue bounds datagrams received but not yet read by the
// C core; beyond it they are dropped (datagram semantics).
const sessionDatagramQueue = 256

func newSessionTransport(ctx context.Context, carrier *transport) *sessionTransport {
	t := &sessionTransport{
		ctx:       ctx,
		carrier:   carrier,
		handles:   make(map[unsafe.Pointer]io.ReadWriteCloser),
		accepted:  make(chan io.ReadWriteCloser),
		datagrams: make(chan stampedDatagram, sessionDatagramQueue),
	}
	t.startPumps(carrier)
	return t
}

var _ cwire.GoTransport = (*sessionTransport)(nil)
var _ cwire.StreamReleaser = (*sessionTransport)(nil)
var _ cwire.ReadStopper = (*sessionTransport)(nil)
var _ cwire.OpenContexter = (*sessionTransport)(nil)
var _ cwire.Aborter = (*sessionTransport)(nil)
var _ cwire.DatagramDiscarder = (*sessionTransport)(nil)

// DiscardDatagrams drops the datagrams that arrived before the stream
// frame the core read last. The C core calls it once on the responder when
// the confirm record verifies, and that frame is the confirm record:
// datagrams received before key confirmation are dropped, not delivered
// afterwards (docs/protocol-v2.md section 7). Ones that arrived after the
// confirm record was read stay queued, in order.
func (t *sessionTransport) DiscardDatagrams() {
	mark := t.readMark.Load()
	var keep []stampedDatagram
	for drained := false; !drained; {
		select {
		case d := <-t.datagrams:
			if d.seq > mark {
				keep = append(keep, d)
			}
		default:
			drained = true
		}
	}
	for _, d := range keep {
		select {
		case t.datagrams <- d:
		default: // queue full again: drop (datagram semantics)
		}
	}
}

// Abort closes the current carrier with the v2 abort code when the C core
// aborts the session or its handshake (docs/protocol-v2.md section 14).
// Any other code closes it plainly.
func (t *sessionTransport) Abort(appErrorCode uint64) {
	c := t.current()
	if c == nil {
		return
	}
	if appErrorCode == abortErrorCode {
		_ = c.abortConn()
	} else {
		_ = c.Close()
	}
}

func (t *sessionTransport) startPumps(c *transport) {
	t.pumps.Add(2)
	go func() {
		defer t.pumps.Done()
		for {
			rwc, err := c.AcceptStream(t.ctx)
			if err != nil {
				return
			}
			select {
			case t.accepted <- rwc:
			case <-t.ctx.Done():
				_ = resetStream(rwc)
				return
			}
		}
	}()
	go func() {
		defer t.pumps.Done()
		for {
			data, err := c.ReceiveDatagram(t.ctx)
			if err != nil {
				return
			}
			select {
			case t.datagrams <- stampedDatagram{data: data, seq: t.arrivals.Add(1)}:
			default: // queue full: drop
			}
		}
	}()
}

func (t *sessionTransport) current() *transport {
	t.mu.Lock()
	defer t.mu.Unlock()
	return t.carrier
}

func (t *sessionTransport) register(rwc io.ReadWriteCloser) unsafe.Pointer {
	p := C.malloc(1)
	t.mu.Lock()
	t.handles[p] = rwc
	t.mu.Unlock()
	return p
}

func (t *sessionTransport) lookup(p unsafe.Pointer) io.ReadWriteCloser {
	t.mu.Lock()
	defer t.mu.Unlock()
	return t.handles[p]
}

// adopt registers an already-open stream (the primary stream).
func (t *sessionTransport) adopt(rwc io.ReadWriteCloser) unsafe.Pointer { return t.register(rwc) }

// swapCarrier makes next the carrier for new streams and datagrams and
// moves the primary stream's handle onto control, next's verified
// control stream. It returns the previous carrier, which the caller
// closes when the peer no longer depends on it (Session.swapTransport).
func (t *sessionTransport) swapCarrier(next *transport, primary unsafe.Pointer, control io.ReadWriteCloser) *transport {
	t.mu.Lock()
	old := t.carrier
	t.carrier = next
	if primary != nil {
		if _, ok := t.handles[primary]; ok {
			t.handles[primary] = control
		}
	}
	t.mu.Unlock()
	t.startPumps(next)
	return old
}

// waitPumps waits for every carrier's pumps; call after the context is
// cancelled and the carriers are closed.
func (t *sessionTransport) waitPumps() { t.pumps.Wait() }

// SetOpenContext sets the context the next OpenStream waits on for the
// peer's stream credit (nil: fail at once when there is none). The caller
// serialises opens (cwire.Session.OpenStreamContext).
func (t *sessionTransport) SetOpenContext(ctx context.Context) {
	t.mu.Lock()
	t.openCtx = ctx
	t.mu.Unlock()
}

func (t *sessionTransport) OpenStream() (unsafe.Pointer, error) {
	c := t.current()
	if c == nil {
		return nil, io.ErrClosedPipe
	}
	t.mu.Lock()
	octx := t.openCtx
	t.mu.Unlock()
	var rwc io.ReadWriteCloser
	var err error
	if octx != nil {
		// Waits for credit until the caller's context or the session ends.
		wctx, cancel := context.WithCancel(octx)
		stop := context.AfterFunc(t.ctx, cancel)
		rwc, err = c.OpenStreamContext(wctx)
		stop()
		cancel()
	} else {
		rwc, err = c.OpenStream()
	}
	if err != nil {
		return nil, err
	}
	return t.register(rwc), nil
}

func (t *sessionTransport) AcceptStream() (unsafe.Pointer, error) {
	select {
	case rwc := <-t.accepted:
		return t.register(rwc), nil
	case <-t.ctx.Done():
		return nil, t.ctx.Err()
	}
}

func (t *sessionTransport) SendOnStream(handle unsafe.Pointer, msg []byte) error {
	rwc := t.lookup(handle)
	if rwc == nil {
		return io.ErrClosedPipe
	}
	return writeMessage(rwc, msg)
}

func (t *sessionTransport) RecvOnStream(handle unsafe.Pointer) ([]byte, error) {
	rwc := t.lookup(handle)
	if rwc == nil {
		return nil, io.ErrClosedPipe
	}
	msg, err := readMessage(rwc)
	t.readMark.Store(t.arrivals.Load())
	// A LAN upgrade moves the primary stream's handle to the new
	// carrier's control stream and then closes the old carrier, which
	// ends a read blocked on it (the session's close watcher). The
	// stream the handle names now is the one to read.
	for err != nil {
		next := t.lookup(handle)
		if next == nil || next == rwc {
			break
		}
		rwc = next
		msg, err = readMessage(rwc)
	}
	if errors.Is(err, io.ErrUnexpectedEOF) {
		// The stream ended inside a frame: a truncation, like a FIN
		// without a close record (section 11.7), not a reset.
		return nil, io.EOF
	}
	return msg, err
}

func (t *sessionTransport) CloseStream(handle unsafe.Pointer) error {
	rwc := t.lookup(handle)
	if rwc == nil {
		return nil
	}
	return closeWrite(rwc)
}

func (t *sessionTransport) ResetStream(handle unsafe.Pointer) error {
	rwc := t.lookup(handle)
	if rwc == nil {
		return nil
	}
	return resetStream(rwc)
}

func (t *sessionTransport) SendDatagram(payload []byte) error {
	c := t.current()
	if c == nil {
		return io.ErrClosedPipe
	}
	return c.SendDatagram(payload)
}

func (t *sessionTransport) RecvDatagram() ([]byte, error) {
	select {
	case d := <-t.datagrams:
		return d.data, nil
	case <-t.ctx.Done():
		return nil, t.ctx.Err()
	}
}

// StopReading stops reading the stream behind handle (STOP_SENDING) and
// ends a Read blocked on it. The handle stays valid until ReleaseStream.
func (t *sessionTransport) StopReading(handle unsafe.Pointer) {
	if rwc := t.lookup(handle); rwc != nil {
		cancelRead(rwc)
	}
}

// ReleaseStream gives the stream behind handle up. It cancels the
// stream's read side first, as the ngtcp2 transport's release does: an
// incoming QUIC stream's slot returns to the peer only once its
// application has read it to the end or stopped reading it, so a stream
// the application finished with but did not read to its end would hold
// one of the peer's allowance of streams for the life of the session.
func (t *sessionTransport) ReleaseStream(handle unsafe.Pointer) {
	if handle == nil {
		return
	}
	t.mu.Lock()
	rwc, ok := t.handles[handle]
	delete(t.handles, handle)
	t.mu.Unlock()
	if ok {
		cancelRead(rwc)
		C.free(handle)
	}
}
