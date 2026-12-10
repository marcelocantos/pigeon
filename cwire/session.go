// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package cwire

// #include <stdlib.h>
// #include <string.h>
// #include "pigeon.h"
// #include "loopback.h"
// #include "record_internal.h"
// #include "session_internal.h"
//
// extern int cwire_test_session_pair(const pigeon_transport *initiator,
//                                    const pigeon_transport *responder,
//                                    const pigeon_dgchannel_def *datagrams,
//                                    size_t datagram_count,
//                                    pigeon_session **out_initiator,
//                                    pigeon_session **out_responder);
import "C"

import (
	"context"
	"errors"
	"fmt"
	"io"
	"runtime"
	"sync"
	"unsafe"
)

// Errors of the record layer (docs/protocol-v2.md sections 11-14). A
// verified close record is io.EOF; everything else is one of these.
var (
	// ErrStreamTruncated: the stream ended (FIN) without a close record.
	ErrStreamTruncated = errors.New("pigeon: stream truncated (ended without a close record)")
	// ErrStreamReset: the stream was reset, or its transport failed.
	ErrStreamReset = errors.New("pigeon: stream reset")
	// ErrAuthentication: a record failed authentication; the session aborted.
	ErrAuthentication = errors.New("pigeon: record authentication failed (session aborted)")
	// ErrProtocol: the peer broke the record protocol; the session aborted.
	ErrProtocol = errors.New("pigeon: record protocol error (session aborted)")
	// ErrSessionAborted: the session aborted earlier.
	ErrSessionAborted = errors.New("pigeon: session aborted")
	// ErrExhausted: a counter would reach 2^64-1; reconnect.
	ErrExhausted = errors.New("pigeon: record counter exhausted")
	// ErrStreamName: the stream name is not 1..64 bytes of UTF-8 without 0x00.
	ErrStreamName = errors.New("pigeon: invalid stream name")
	// ErrTooLarge: the message is over the record or datagram limit.
	ErrTooLarge = errors.New("pigeon: message too large")
	// ErrClosed: the session or stream was freed.
	ErrClosed = errors.New("pigeon: session closed")
	// ErrSessionLost: the primary stream ended without the peer's close
	// record (docs/protocol-v2.md section 13).
	ErrSessionLost = errors.New("pigeon: session lost (ended without a close record)")
)

// recordError maps a pigeon_* status code to a Go error. op names the
// call for the message.
func recordError(op string, rv C.int) error {
	var base error
	switch rv {
	case C.PIGEON_ERR_EOF:
		return io.EOF
	case C.PIGEON_ERR_TRUNCATED:
		base = ErrStreamTruncated
	case C.PIGEON_ERR_RESET:
		base = ErrStreamReset
	case C.PIGEON_ERR_AUTH:
		base = ErrAuthentication
	case C.PIGEON_ERR_PROTOCOL:
		base = ErrProtocol
	case C.PIGEON_ERR_ABORTED:
		base = ErrSessionAborted
	case C.PIGEON_ERR_EXHAUSTED:
		base = ErrExhausted
	case C.PIGEON_ERR_NAME:
		base = ErrStreamName
	case C.PIGEON_ERR_TOO_LARGE:
		base = ErrTooLarge
	case C.PIGEON_ERR_SESSION_LOST:
		base = ErrSessionLost
	default:
		return fmt.Errorf("cwire: %s failed (%d)", op, int(rv))
	}
	return fmt.Errorf("cwire: %s: %w", op, base)
}

// Loopback is a paired in-process transport endpoint. Two endpoints
// route streams and datagrams to each other via the C-side loopback
// (no I/O); used by tests to exercise Session/Stream/Datagram without
// ngtcp2 or a live relay.
type Loopback struct {
	c *C.pigeon_loopback_endpoint
}

// NewLoopbackPair allocates two paired loopback endpoints.
func NewLoopbackPair() (*Loopback, *Loopback) {
	a := C.pigeon_loopback_new()
	b := C.pigeon_loopback_new()
	C.pigeon_loopback_pair(a, b)
	la := &Loopback{c: a}
	lb := &Loopback{c: b}
	runtime.SetFinalizer(la, func(l *Loopback) { C.pigeon_loopback_free(l.c) })
	runtime.SetFinalizer(lb, func(l *Loopback) { C.pigeon_loopback_free(l.c) })
	return la, lb
}

// Close eagerly frees the endpoint. Safe to call multiple times.
func (l *Loopback) Close() {
	if l == nil || l.c == nil {
		return
	}
	C.pigeon_loopback_free(l.c)
	l.c = nil
	runtime.SetFinalizer(l, nil)
}

// Session wraps a v2 pigeon_session. It exists only after a completed
// handshake (Connect, Accept, or the in-memory test pairs); no
// constructor takes key material, and there is no unencrypted mode.
//
// A Session is safe for concurrent use. Every call holds a read lock on
// its lifetime; Close takes the write lock, so Close waits for calls in
// progress. Before Close, end the transport (close the QUIC connection)
// so that calls blocked in it return.
type Session struct {
	life sync.RWMutex
	c    *C.pigeon_session

	// ref and transport: the Go transport the session runs on, when it
	// owns one (Connect, Accept). Streams' handles are released through
	// transport (when it implements StreamReleaser) after they are freed.
	ref       *GoTransportRef
	transport GoTransport
	primary   unsafe.Pointer

	// lb is the loopback endpoint this session rides, when the session
	// owns it (NewLoopbackSessionPair); freed after the session.
	lb *Loopback

	peerStatic []byte
	peerID     string
	route      string

	openMu sync.Mutex // OpenStreamContext

	streamsMu sync.Mutex
	streams   map[*Stream]struct{}

	dgMu sync.Mutex
	dgs  map[string]*C.pigeon_datagram
}

func newSession(c *C.pigeon_session) *Session {
	s := &Session{c: c, streams: make(map[*Stream]struct{}), dgs: make(map[string]*C.pigeon_datagram)}
	peer := make([]byte, staticKeyLen)
	C.pigeon_session_peer_static(c, (*C.uint8_t)(unsafe.Pointer(&peer[0])))
	s.peerStatic = peer
	s.peerID = C.GoString(C.pigeon_session_peer_instance_id(c))
	s.route = C.GoString(C.pigeon_session_route(c))
	return s
}

// enter takes the lifetime read lock; false if the session is closed.
func (s *Session) enter() bool {
	if s == nil {
		return false
	}
	s.life.RLock()
	if s.c == nil {
		s.life.RUnlock()
		return false
	}
	return true
}

func (s *Session) leave() { s.life.RUnlock() }

// DatagramChannel describes a pre-agreed name → channel ID mapping.
// Both peers must declare an identical list.
type DatagramChannel struct {
	Name string
	ID   uint64
}

// MaxDatagramChannels must equal PIGEON_MAX_DATAGRAM_CHANNELS.
const MaxDatagramChannels = 16

// MaxDatagramNameLen is the longest datagram channel name (bytes);
// PIGEON_MAX_NAME_LEN includes the NUL.
const MaxDatagramNameLen = C.PIGEON_MAX_NAME_LEN - 1

// datagramDefs marshals the (name, id) list into the C array layout.
func datagramDefs(datagrams []DatagramChannel) ([MaxDatagramChannels]C.pigeon_dgchannel_def, error) {
	var defs [MaxDatagramChannels]C.pigeon_dgchannel_def
	if len(datagrams) > MaxDatagramChannels {
		return defs, errors.New("cwire: too many datagram channels")
	}
	for i, dc := range datagrams {
		if dc.Name == "" || len(dc.Name) > MaxDatagramNameLen {
			return defs, errors.New("cwire: datagram channel name must be 1..63 bytes")
		}
		for j := 0; j < len(dc.Name); j++ {
			defs[i].name[j] = C.char(dc.Name[j])
		}
		defs[i].channel_id = C.uint64_t(dc.ID)
	}
	return defs, nil
}

// newSessionPair runs pigeon_test_session_pair over two connected C
// transports and wraps the two sessions.
func newSessionPair(ti, tr *C.pigeon_transport, datagrams []DatagramChannel) (*Session, *Session, error) {
	defs, err := datagramDefs(datagrams)
	if err != nil {
		return nil, nil, err
	}
	var defsPtr *C.pigeon_dgchannel_def
	if len(datagrams) > 0 {
		defsPtr = &defs[0]
	}
	var ci, cr *C.pigeon_session
	if C.cwire_test_session_pair(ti, tr, defsPtr, C.size_t(len(datagrams)), &ci, &cr) != 0 {
		return nil, nil, errors.New("cwire: in-memory session handshake failed")
	}
	return newSession(ci), newSession(cr), nil
}

// NewLoopbackSessionPair runs a full in-memory Noise_IKpsk2 session
// handshake (fresh static keys and pairing secret) between two paired
// loopback endpoints and returns the initiator's and the responder's v2
// sessions. The sessions own the endpoints. Tests only.
func NewLoopbackSessionPair(datagrams []DatagramChannel) (initiator, responder *Session, err error) {
	la, lb := NewLoopbackPair()
	var ta, tb C.pigeon_transport
	C.pigeon_loopback_fill_transport(&ta, la.c)
	C.pigeon_loopback_fill_transport(&tb, lb.c)
	si, sr, err := newSessionPair(&ta, &tb, datagrams)
	if err != nil {
		la.Close()
		lb.Close()
		return nil, nil, err
	}
	si.lb, sr.lb = la, lb
	return si, sr, nil
}

// StreamCount is the number of streams the session holds: opened or
// accepted and not yet freed. A stream the application has finished with
// (Close) is not counted.
func (s *Session) StreamCount() int {
	s.streamsMu.Lock()
	defer s.streamsMu.Unlock()
	return len(s.streams)
}

// PeerStatic is the peer's authenticated static public key.
func (s *Session) PeerStatic() []byte { return append([]byte(nil), s.peerStatic...) }

// PeerInstanceID is InstanceID(PeerStatic()), computed from the
// authenticated key.
func (s *Session) PeerInstanceID() string { return s.peerID }

// Route is the route the initiator selected in message 1.
func (s *Session) Route() string { return s.route }

// Aborted reports whether the session aborted (a forged or malformed
// record; docs/protocol-v2.md section 14) or was closed.
func (s *Session) Aborted() bool {
	if !s.enter() {
		return true
	}
	defer s.leave()
	return bool(C.pigeon_session_aborted(s.c))
}

// DatagramsDropped counts datagrams dropped by the replay window, the
// tag check, plaintext validation or an undeclared channel ID.
func (s *Session) DatagramsDropped() uint64 {
	if !s.enter() {
		return 0
	}
	defer s.leave()
	return uint64(C.pigeon_session_datagrams_dropped(s.c))
}

// SetMaxDatagramPayload sets the largest QUIC datagram the transport
// carries (default 1200); sends split payloads into parts sized from it.
func (s *Session) SetMaxDatagramPayload(n int) error {
	if !s.enter() {
		return ErrClosed
	}
	defer s.leave()
	if n <= 0 || C.pigeon_session_set_max_datagram_payload(s.c, C.size_t(n)) != 0 {
		return errors.New("cwire: max datagram payload too small")
	}
	return nil
}

// SendClose sends the close record on the primary stream and ends it
// (docs/protocol-v2.md section 13). Idempotent.
func (s *Session) SendClose() error {
	if !s.enter() {
		return ErrClosed
	}
	defer s.leave()
	if rv := C.pigeon_session_close(s.c); rv != 0 {
		return recordError("session close", rv)
	}
	return nil
}

// AwaitClose reads the primary stream for the peer's close record
// (docs/protocol-v2.md section 13). It returns nil once a verified close
// record arrives, an error wrapping ErrSessionLost if the stream ends
// without one, and an aborting error (the session aborts) for anything
// else on the primary stream. It blocks until one of those happens; end
// the transport to unblock it. At most one AwaitClose runs at a time.
func (s *Session) AwaitClose() error {
	if !s.enter() {
		return ErrClosed
	}
	defer s.leave()
	if rv := C.pigeon_session_await_close(s.c); rv != 0 {
		return recordError("session await close", rv)
	}
	return nil
}

// Close frees every stream of the session, wipes the session's keys and
// frees it, then releases its transport bridge and any loopback
// endpoint it owns. It waits for calls in progress: end the transport
// first. Safe to call more than once.
func (s *Session) Close() {
	if s == nil {
		return
	}
	s.life.Lock()
	if s.c == nil {
		s.life.Unlock()
		return
	}
	s.streamsMu.Lock()
	streams := s.streams
	s.streams = make(map[*Stream]struct{})
	s.streamsMu.Unlock()
	for st := range streams {
		// No call is in progress (they hold the session read lock).
		if st.c != nil {
			C.pigeon_stream_free(st.c)
			st.c = nil
			s.releaseHandle(st.handle)
		}
	}
	s.dgMu.Lock()
	for name, d := range s.dgs {
		C.free(unsafe.Pointer(d))
		delete(s.dgs, name)
	}
	s.dgMu.Unlock()
	C.pigeon_session_free(s.c)
	s.c = nil
	s.releaseHandle(s.primary)
	s.primary = nil
	ref := s.ref
	s.ref = nil
	s.life.Unlock()
	if ref != nil {
		ref.Close()
	}
	if s.lb != nil {
		s.lb.Close()
		s.lb = nil
	}
}

func (s *Session) releaseHandle(h unsafe.Pointer) {
	if h == nil {
		return
	}
	if r, ok := s.transport.(StreamReleaser); ok {
		r.ReleaseStream(h)
	}
}

// Stream wraps a pigeon_stream. Send may run concurrently with Recv;
// the session's caller serialises receives on one stream.
//
// The C stream is freed (its keys wiped, its transport handle and QUIC
// stream slot returned) once both of its directions have ended (this
// side closed or reset it, and a receive returned the end), when Close
// finishes it in both directions at once, or when the session closes.
// Calls after that return the stream's final error.
type Stream struct {
	session *Session
	name    string
	handle  unsafe.Pointer

	life sync.RWMutex
	c    *C.pigeon_stream

	mu       sync.Mutex
	sendDone bool
	closed   bool  // Close ran
	recvErr  error // the terminal receive result, once one happened
}

func (s *Session) trackStream(c *C.pigeon_stream) *Stream {
	var n C.size_t
	b := C.pigeon_stream_name_bytes(c, &n)
	st := &Stream{
		session: s,
		c:       c,
		name:    C.GoStringN((*C.char)(unsafe.Pointer(b)), C.int(n)),
		handle:  unsafe.Pointer(C.pigeon_stream_transport_handle(c)),
	}
	s.streamsMu.Lock()
	s.streams[st] = struct{}{}
	s.streamsMu.Unlock()
	return st
}

// OpenStream opens a fresh application stream: the name (1..64 bytes
// of UTF-8 without 0x00) travels only in the sealed open record.
func (s *Session) OpenStream(name string) (*Stream, error) {
	if !s.enter() {
		return nil, ErrClosed
	}
	defer s.leave()
	cName := C.CString(name)
	defer C.free(unsafe.Pointer(cName))
	if len(name) == 0 || C.strlen(cName) != C.size_t(len(name)) {
		return nil, fmt.Errorf("cwire: open stream: %w", ErrStreamName)
	}
	var c *C.pigeon_stream
	if rv := C.pigeon_session_open_stream(s.c, cName, &c); rv != 0 {
		return nil, recordError("open stream", rv)
	}
	return s.trackStream(c), nil
}

// OpenStreamContext is OpenStream that waits for the peer's stream credit
// until ctx is done, when the transport can (OpenContexter): a QUIC peer
// allows only so many streams open at once, and an open past that waits
// for the peer to finish one instead of failing. ctx ending, or the
// session's, returns an error. Opens are serialised.
func (s *Session) OpenStreamContext(ctx context.Context, name string) (*Stream, error) {
	oc, ok := s.transport.(OpenContexter)
	if !ok {
		return s.OpenStream(name)
	}
	s.openMu.Lock()
	defer s.openMu.Unlock()
	oc.SetOpenContext(ctx)
	defer oc.SetOpenContext(nil)
	return s.OpenStream(name)
}

// OpenLibraryStream opens a stream with a reserved library name (first
// byte 0x00; docs/protocol-v2.md section 11.5).
func (s *Session) OpenLibraryStream(name string) (*Stream, error) {
	if !s.enter() {
		return nil, ErrClosed
	}
	defer s.leave()
	if len(name) == 0 || name[0] != 0 {
		return nil, fmt.Errorf("cwire: open library stream: %w", ErrStreamName)
	}
	b := C.CBytes([]byte(name))
	defer C.free(b)
	var c *C.pigeon_stream
	if rv := C.pigeon_session_open_library_stream(s.c, (*C.uint8_t)(b), C.size_t(len(name)), &c); rv != 0 {
		return nil, recordError("open library stream", rv)
	}
	return s.trackStream(c), nil
}

// DeliverLibraryStreams makes AcceptNextStream return peer-opened
// streams with reserved library names instead of resetting them. Call
// before the first accept.
func (s *Session) DeliverLibraryStreams() {
	if !s.enter() {
		return
	}
	defer s.leave()
	C.pigeon_session_set_deliver_library_streams(s.c, true)
}

// AcceptIncomingStream pulls the next peer-opened stream with the given
// name. Streams that arrive with another name are buffered (in C) for
// a later matching call.
func (s *Session) AcceptIncomingStream(name string) (*Stream, error) {
	if !s.enter() {
		return nil, ErrClosed
	}
	defer s.leave()
	cName := C.CString(name)
	defer C.free(unsafe.Pointer(cName))
	var c *C.pigeon_stream
	if rv := C.pigeon_session_accept_incoming_stream(s.c, cName, &c); rv != 0 {
		return nil, recordError("accept stream", rv)
	}
	return s.trackStream(c), nil
}

// AcceptNextStream pulls the next peer-opened stream whatever its name.
// A first frame with a seen, zero or too-old stream number, a bad tag or
// an invalid name aborts the session (section 11.6).
func (s *Session) AcceptNextStream() (*Stream, error) {
	if !s.enter() {
		return nil, ErrClosed
	}
	defer s.leave()
	var c *C.pigeon_stream
	if rv := C.pigeon_session_accept_next_stream(s.c, &c); rv != 0 {
		return nil, recordError("accept stream", rv)
	}
	return s.trackStream(c), nil
}

// enter takes the session's and the stream's lifetime read locks; false
// once the stream (or its session) is freed.
func (st *Stream) enter() bool {
	if st == nil || !st.session.enter() {
		return false
	}
	st.life.RLock()
	if st.c == nil {
		st.life.RUnlock()
		st.session.leave()
		return false
	}
	return true
}

func (st *Stream) leave() {
	st.life.RUnlock()
	st.session.leave()
}

// Name returns the stream's name (a library name starts with 0x00).
func (st *Stream) Name() string { return st.name }

// Send seals and writes one message (at most MaxRecordPlaintext bytes).
func (st *Stream) Send(msg []byte) error {
	if !st.enter() {
		return ErrClosed
	}
	defer st.leave()
	var p *C.uint8_t
	if len(msg) > 0 {
		p = (*C.uint8_t)(unsafe.Pointer(&msg[0]))
	}
	if rv := C.pigeon_stream_send(st.c, p, C.size_t(len(msg))); rv != 0 {
		return recordError("stream send", rv)
	}
	return nil
}

// MaxRecordPlaintext must equal PIGEON_MAX_RECORD_PLAINTEXT.
const MaxRecordPlaintext = C.PIGEON_MAX_RECORD_PLAINTEXT

// Recv reads and opens the next message. It returns io.EOF after the
// peer's verified close record and the end of the stream that must
// follow it, ErrStreamTruncated if the stream ended without a close
// record, and ErrStreamReset for a reset. Anything on the stream after
// the close record aborts the session (docs/protocol-v2.md section
// 11.7): the receive that reads the close record goes on to read the
// stream's end, so it returns that abort, not io.EOF, when the peer sent
// more. Do not run two Recv calls on one stream at once.
func (st *Stream) Recv() ([]byte, error) {
	st.mu.Lock()
	if err := st.recvErr; err != nil {
		st.mu.Unlock()
		return nil, err
	}
	st.mu.Unlock()
	if !st.enter() {
		return nil, st.finalError()
	}
	out := make([]byte, MaxRecordPlaintext)
	n := C.pigeon_stream_recv(st.c, (*C.uint8_t)(unsafe.Pointer(&out[0])), C.size_t(len(out)))
	if n == C.PIGEON_ERR_EOF {
		// A verified close record. The peer's direction is not over until
		// its FIN: read on, so bytes after the close record are seen (the
		// core aborts the session on them) and a transport error after it
		// is the same end of stream. An honest peer sends the FIN straight
		// after the close record.
		n = C.pigeon_stream_recv(st.c, (*C.uint8_t)(unsafe.Pointer(&out[0])), C.size_t(len(out)))
		if n >= 0 {
			// Not the end of the stream, and not a failure the core
			// reported: bytes the core opened as data cannot follow a close
			// record, so this does not happen. Treat it as a protocol break.
			n = C.PIGEON_ERR_PROTOCOL
		} else if n != C.PIGEON_ERR_PROTOCOL && n != C.PIGEON_ERR_AUTH && n != C.PIGEON_ERR_ABORTED {
			n = C.PIGEON_ERR_EOF
		}
	}
	st.leave()
	if n >= 0 {
		return append([]byte(nil), out[:int(n)]...), nil
	}
	// Every failure ends this side's receive direction.
	err := recordError("stream recv", n)
	st.mu.Lock()
	if st.recvErr == nil {
		st.recvErr = err
	}
	err = st.recvErr
	done := st.sendDone
	st.mu.Unlock()
	if done {
		st.free()
	}
	return nil, err
}

// finalError is what a call on a freed stream returns: the stream's
// terminal receive result if it has one (a stream this side closed
// returns ErrClosed), else ErrClosed.
func (st *Stream) finalError() error {
	st.mu.Lock()
	defer st.mu.Unlock()
	if st.recvErr != nil {
		return st.recvErr
	}
	return ErrClosed
}

// CloseWrite ends this side's direction with a close record and FIN. The
// stream stays readable: Recv returns what the peer still sends. The
// stream is not released until it has also been read to its end (or
// closed with Close, reset or freed), so a caller that does not intend
// to read to the end calls Close instead.
func (st *Stream) CloseWrite() error {
	if !st.enter() {
		return nil
	}
	rv := C.pigeon_stream_close_write(st.c)
	st.leave()
	st.endSend()
	// A close record that cannot be delivered because the peer has stopped
	// reading (STOP_SENDING, docs/protocol-v2.md section 11.7) or the
	// transport has failed is not a failure of the half-close: the sender's
	// direction is over either way, and a responder that replies and closes
	// at once makes this the usual outcome of a request sent just before.
	// Aborts and counter exhaustion are still errors.
	if rv != 0 && rv != C.PIGEON_ERR {
		return recordError("stream close", rv)
	}
	return nil
}

// Close finishes the stream in both directions: it sends this side's
// close record and FIN if that has not been done, stops reading (the
// peer's sends fail with a stop, and the stream's QUIC slot returns to
// the peer even when the peer's direction was never read to its end),
// wipes the stream's keys and releases its transport handle. A Recv in
// progress returns ErrClosed; later calls return ErrClosed. A close record
// that cannot be delivered because the peer stopped reading or the
// transport failed is not an error. Safe to call more than once.
func (st *Stream) Close() error {
	if st == nil {
		return nil
	}
	st.mu.Lock()
	if st.closed {
		st.mu.Unlock()
		return nil
	}
	st.closed = true
	st.mu.Unlock()

	var err error
	if st.enter() {
		// A close record that cannot be sent because the peer already
		// stopped reading, or the connection is gone, is not a failure of
		// Close: the stream is finished either way. A generic transport
		// failure (PIGEON_ERR) is therefore dropped; aborts and counter
		// exhaustion are not.
		if rv := C.pigeon_stream_close_write(st.c); rv != 0 && rv != C.PIGEON_ERR {
			err = recordError("stream close", rv)
		}
		st.leave()
	}
	st.mu.Lock()
	st.sendDone = true
	if st.recvErr == nil {
		st.recvErr = fmt.Errorf("cwire: stream recv: %w", ErrClosed)
	}
	st.mu.Unlock()
	// A Recv blocked on the stream holds its lifetime lock: stop the read
	// so it returns, and free (which waits for it) can run.
	if r, ok := st.session.transport.(ReadStopper); ok && st.handle != nil {
		if st.session.enter() {
			r.StopReading(st.handle)
			st.session.leave()
		}
	}
	st.free()
	return err
}

// Reset aborts the stream (RESET_STREAM) in both directions.
func (st *Stream) Reset() error {
	if !st.enter() {
		return nil
	}
	rv := C.pigeon_stream_reset(st.c)
	st.leave()
	st.mu.Lock()
	if st.recvErr == nil {
		st.recvErr = fmt.Errorf("cwire: stream recv: %w", ErrStreamReset)
	}
	st.mu.Unlock()
	st.endSend()
	if rv != 0 {
		return recordError("stream reset", rv)
	}
	return nil
}

// endSend records that this side's direction ended, and frees the
// stream if its receive direction ended too.
func (st *Stream) endSend() {
	st.mu.Lock()
	st.sendDone = true
	done := st.recvErr != nil
	st.mu.Unlock()
	if done {
		st.free()
	}
}

// free wipes the stream's keys and frees it. It waits for calls on this
// stream in progress (a reset or the end of the stream unblocks them).
func (st *Stream) free() {
	s := st.session
	if !s.enter() {
		return // the session's Close freed it
	}
	st.life.Lock()
	c := st.c
	st.c = nil
	st.life.Unlock()
	if c != nil {
		C.pigeon_stream_free(c)
		s.releaseHandle(st.handle)
	}
	s.streamsMu.Lock()
	delete(s.streams, st)
	s.streamsMu.Unlock()
	s.leave()
}

// Free frees the stream now, whatever its state: wipes its keys and
// releases its transport handle. Reset or close it first. Safe to call
// more than once.
func (st *Stream) Free() {
	if st == nil {
		return
	}
	st.free()
}

// DatagramPart is one received datagram part's metadata (section 12.3).
type DatagramPart struct {
	ChannelID uint64
	MsgID     uint32
	Index     uint16
	Total     uint16
}

// datagramMaxRecv bounds one received datagram chunk; QUIC and
// WebTransport datagrams are far smaller.
const datagramMaxRecv = 1 << 16

// SendDatagram seals and sends payload on the declared channel name,
// split into parts when it does not fit one datagram (section 12).
func (s *Session) SendDatagram(name string, payload []byte) error {
	if !s.enter() {
		return ErrClosed
	}
	defer s.leave()
	d, err := s.datagramLocked(name)
	if err != nil {
		return err
	}
	var p *C.uint8_t
	if len(payload) > 0 {
		p = (*C.uint8_t)(unsafe.Pointer(&payload[0]))
	}
	if rv := C.pigeon_datagram_send(d, p, C.size_t(len(payload))); rv != 0 {
		return recordError("datagram send", rv)
	}
	return nil
}

// datagramLocked returns the C channel handle for name. The caller holds
// the session read lock.
func (s *Session) datagramLocked(name string) (*C.pigeon_datagram, error) {
	s.dgMu.Lock()
	defer s.dgMu.Unlock()
	if d, ok := s.dgs[name]; ok {
		return d, nil
	}
	cName := C.CString(name)
	defer C.free(unsafe.Pointer(cName))
	d := (*C.pigeon_datagram)(C.calloc(1, C.sizeof_pigeon_datagram))
	if C.pigeon_session_get_datagram(s.c, cName, d) != 0 {
		C.free(unsafe.Pointer(d))
		return nil, fmt.Errorf("cwire: datagram channel %q not declared", name)
	}
	s.dgs[name] = d
	return d, nil
}

// RecvDatagram reads the next valid datagram part on any declared
// channel. Invalid datagrams are dropped and counted (DatagramsDropped).
func (s *Session) RecvDatagram() ([]byte, DatagramPart, error) {
	for {
		if !s.enter() {
			return nil, DatagramPart{}, ErrClosed
		}
		buf := make([]byte, datagramMaxRecv)
		var cid C.uint64_t
		var part C.pigeon_datagram_part
		n := C.pigeon_session_datagram_recv_any(s.c, (*C.uint8_t)(unsafe.Pointer(&buf[0])),
			C.size_t(len(buf)), &cid, &part)
		s.leave()
		if n == C.PIGEON_ERR_TOO_LARGE {
			continue // consumed; a datagram this large is not ours to deliver
		}
		if n < 0 {
			return nil, DatagramPart{}, recordError("datagram recv", n)
		}
		return buf[:int(n):int(n)], DatagramPart{
			ChannelID: uint64(cid),
			MsgID:     uint32(part.msg_id),
			Index:     uint16(part.index),
			Total:     uint16(part.total),
		}, nil
	}
}

// Datagram is one declared channel of a session, for callers that read
// per channel.
type Datagram struct {
	session *Session
	name    string
}

// Datagram looks up a pre-declared datagram channel by name.
func (s *Session) Datagram(name string) (*Datagram, error) {
	if !s.enter() {
		return nil, ErrClosed
	}
	defer s.leave()
	if _, err := s.datagramLocked(name); err != nil {
		return nil, err
	}
	return &Datagram{session: s, name: name}, nil
}

// Send transmits a payload on this channel.
func (d *Datagram) Send(payload []byte) error { return d.session.SendDatagram(d.name, payload) }

// Recv reads the next datagram part on this channel. A valid datagram of
// another declared channel is held for that channel's Recv, not consumed.
func (d *Datagram) Recv() ([]byte, error) {
	s := d.session
	if !s.enter() {
		return nil, ErrClosed
	}
	defer s.leave()
	c, err := s.datagramLocked(d.name)
	if err != nil {
		return nil, err
	}
	buf := make([]byte, datagramMaxRecv)
	var part C.pigeon_datagram_part
	n := C.pigeon_datagram_recv(c, (*C.uint8_t)(unsafe.Pointer(&buf[0])), C.size_t(len(buf)), &part)
	if n < 0 {
		return nil, recordError("datagram recv", n)
	}
	return buf[:int(n):int(n)], nil
}
