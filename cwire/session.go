// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package cwire

// #include <stdlib.h>
// #include "pigeon.h"
// #include "loopback.h"
// #include "v1_internal.h"
//
// // Defined in cwire_pigeon.c — a heap allocator that dodges cgo's
// // sometimes-flaky parsing of `calloc(1, sizeof(struct))`.
// extern void *cwire_calloc_channel(void);
// extern int cwire_test_session_pair(const pigeon_transport *initiator,
//                                    const pigeon_transport *responder,
//                                    const pigeon_dgchannel_def *datagrams,
//                                    size_t datagram_count,
//                                    pigeon_session **out_initiator,
//                                    pigeon_session **out_responder);
import "C"

import (
	"errors"
	"fmt"
	"io"
	"runtime"
	"sync"
	"unsafe"
)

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

// Channel is a thin wrapper around the protocol v1 pigeon_channel (C-backed
// AES-GCM). It backs the Go pigeon.Session data path until that moves onto
// the C v2 session (🎯T73.4 / 🎯T73.6): 🎯T53 gives each named stream its
// own ModeStrict Channel via streamChans, plus one ModeDatagrams dgChannel —
// see api.go streamChannel and newSession. The raw-key v1 entry points are
// internal to libpigeon (c/src/v1_internal.h), so a Channel can only be made
// inside this package, from v1 session material.
//
// The C struct is heap-allocated via C.calloc so it can be passed
// across cgo without tripping Go's "Go pointer to Go pointer" rule.
//
// Concurrent Encrypt/Decrypt on the *same* Channel races pigeon_channel's
// non-atomic send_seq/recv_seq updates in C. mu serialises those mutations
// per Channel so every message on that AEAD context gets a distinct nonce.
// Distinct stream/datagram paths use distinct Channel instances with
// independent keys and counters (cwire/t53_channel_isolation_test.go).
type Channel struct {
	mu sync.Mutex
	c  *C.pigeon_channel
}

// newChannel constructs a v1 Channel with separate send/recv keys (each
// 32 bytes). Mode is one of "stream" (PIGEON_MODE_STRICT) or
// "datagram" (PIGEON_MODE_DATAGRAMS). Unexported: no public API takes raw
// keys (🎯T73 decision 7).
func newChannel(sendKey, recvKey []byte, mode string) (*Channel, error) {
	if len(sendKey) != 32 || len(recvKey) != 32 {
		return nil, errors.New("cwire: channel keys must be 32 bytes")
	}
	var cmode C.pigeon_channel_mode = C.PIGEON_MODE_STRICT
	if mode == "datagram" {
		cmode = C.PIGEON_MODE_DATAGRAMS
	}
	ch := &Channel{
		c: (*C.pigeon_channel)(C.cwire_calloc_channel()),
	}
	C.pigeon_channel_init(ch.c,
		(*C.uint8_t)(unsafe.Pointer(&sendKey[0])),
		(*C.uint8_t)(unsafe.Pointer(&recvKey[0])),
		cmode)
	runtime.SetFinalizer(ch, func(ch *Channel) {
		if ch.c != nil {
			C.free(unsafe.Pointer(ch.c))
			ch.c = nil
		}
	})
	return ch, nil
}

// Encrypt AEAD-seals plaintext and returns [8-byte seq LE][ciphertext+tag].
// Mirrors crypto.Channel.Encrypt's wire format so the two are interchangeable
// over an existing session.
func (ch *Channel) Encrypt(plaintext []byte) ([]byte, error) {
	if ch == nil || ch.c == nil {
		return nil, errors.New("cwire: Channel.Encrypt: nil channel")
	}
	// Serialise the non-atomic C send_seq++ so concurrent senders on a
	// shared channel never collide on a (key, nonce) pair.
	ch.mu.Lock()
	defer ch.mu.Unlock()
	// Output is 8 bytes of seq + plaintext + 16-byte GCM tag.
	out := make([]byte, 8+len(plaintext)+16)
	var pPtr *C.uint8_t
	if len(plaintext) > 0 {
		pPtr = (*C.uint8_t)(unsafe.Pointer(&plaintext[0]))
	}
	n := C.pigeon_channel_encrypt(ch.c,
		pPtr, C.size_t(len(plaintext)),
		(*C.uint8_t)(unsafe.Pointer(&out[0])), C.size_t(len(out)))
	if n < 0 {
		return nil, errors.New("cwire: pigeon_channel_encrypt failed")
	}
	return out[:n], nil
}

// Decrypt AEAD-opens [8-byte seq LE][ciphertext+tag] and returns the plaintext.
// Sequence-number checking respects the mode the Channel was constructed with
// (strict for streams, gap-tolerant for datagrams).
func (ch *Channel) Decrypt(data []byte) ([]byte, error) {
	if ch == nil || ch.c == nil {
		return nil, errors.New("cwire: Channel.Decrypt: nil channel")
	}
	if len(data) < 8+16 {
		return nil, errors.New("cwire: Channel.Decrypt: input too short")
	}
	// Serialise the non-atomic C recv_seq update against concurrent
	// Decrypt callers (stream + datagram recv pumps share one channel).
	ch.mu.Lock()
	defer ch.mu.Unlock()
	// Plaintext is at most len(data) - 8 (seq) - 16 (tag) bytes.
	out := make([]byte, len(data))
	n := C.pigeon_channel_decrypt(ch.c,
		(*C.uint8_t)(unsafe.Pointer(&data[0])), C.size_t(len(data)),
		(*C.uint8_t)(unsafe.Pointer(&out[0])), C.size_t(len(out)))
	if n < 0 {
		return nil, errors.New("cwire: pigeon_channel_decrypt failed")
	}
	return out[:n], nil
}

// Session wraps a v2 pigeon_session. It exists only after a completed
// handshake: NewLoopbackSessionPair and NewGoSessionPair run a real
// in-memory Noise handshake, and Connect / AcceptOnTransport run v1
// activation. No constructor takes key material.
type Session struct {
	c *C.pigeon_session
	// lb is the loopback endpoint this session rides, when the session
	// owns it (NewLoopbackSessionPair); freed after the session.
	lb *Loopback
}

// DatagramChannel describes a pre-agreed name → varint id mapping.
// Both peers must declare an identical list.
type DatagramChannel struct {
	Name string
	ID   uint64
}

// maxDatagramChannels must equal PIGEON_MAX_DATAGRAM_CHANNELS.
const maxDatagramChannels = 16

// maxDatagramNameLen must equal PIGEON_MAX_NAME_LEN (including the NUL).
const maxDatagramNameLen = 64

// datagramDefs marshals the (name, id) list into the C array layout.
func datagramDefs(datagrams []DatagramChannel) ([maxDatagramChannels]C.pigeon_dgchannel_def, error) {
	var defs [maxDatagramChannels]C.pigeon_dgchannel_def
	if len(datagrams) > maxDatagramChannels {
		return defs, errors.New("cwire: too many datagram channels")
	}
	for i, dc := range datagrams {
		if len(dc.Name) >= maxDatagramNameLen {
			return defs, errors.New("cwire: datagram channel name too long")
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
	return &Session{c: ci}, &Session{c: cr}, nil
}

// NewLoopbackSessionPair runs a full in-memory Noise_IKpsk2 session
// handshake (fresh static keys and psk) between two paired loopback
// endpoints and returns the initiator's and the responder's v2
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

// Close frees the session (wiping its keys), then any loopback endpoint
// it owns. Free its streams first. Safe to call more than once.
func (s *Session) Close() {
	if s == nil || s.c == nil {
		return
	}
	C.pigeon_session_free(s.c)
	s.c = nil
	if s.lb != nil {
		s.lb.Close()
		s.lb = nil
	}
}

// Aborted reports whether the session aborted (a forged or malformed
// record; docs/protocol-v2.md section 14).
func (s *Session) Aborted() bool {
	return s == nil || s.c == nil || bool(C.pigeon_session_aborted(s.c))
}

// Stream wraps a pigeon_stream.
type Stream struct {
	c       *C.pigeon_stream
	session *Session
}

// streamError maps a pigeon_stream_* status code to a Go error. A
// verified close record is io.EOF; anything else is an error.
func streamError(op string, rv C.int) error {
	switch rv {
	case C.PIGEON_ERR_EOF:
		return io.EOF
	case C.PIGEON_ERR_TRUNCATED:
		return fmt.Errorf("cwire: %s: stream truncated (ended without a close record)", op)
	case C.PIGEON_ERR_RESET:
		return fmt.Errorf("cwire: %s: stream reset", op)
	case C.PIGEON_ERR_AUTH:
		return fmt.Errorf("cwire: %s: authentication failure (session aborted)", op)
	case C.PIGEON_ERR_PROTOCOL:
		return fmt.Errorf("cwire: %s: protocol error (session aborted)", op)
	case C.PIGEON_ERR_ABORTED:
		return fmt.Errorf("cwire: %s: session aborted", op)
	case C.PIGEON_ERR_EXHAUSTED:
		return fmt.Errorf("cwire: %s: counter exhausted", op)
	case C.PIGEON_ERR_NAME:
		return fmt.Errorf("cwire: %s: invalid stream name", op)
	default:
		return fmt.Errorf("cwire: %s failed (%d)", op, int(rv))
	}
}

// OpenStream opens a fresh named stream on the session.
func (s *Session) OpenStream(name string) (*Stream, error) {
	cName := C.CString(name)
	defer C.free(unsafe.Pointer(cName))
	st := &Stream{session: s}
	if rv := C.pigeon_session_open_stream(s.c, cName, &st.c); rv != 0 {
		return nil, streamError("open stream", rv)
	}
	return st, nil
}

// Name returns the stream's name.
func (st *Stream) Name() string {
	return C.GoString(C.pigeon_stream_name(st.c))
}

// Send seals and writes a message on the stream.
func (st *Stream) Send(msg []byte) error {
	var p *C.uint8_t
	if len(msg) > 0 {
		p = (*C.uint8_t)(unsafe.Pointer(&msg[0]))
	}
	if rv := C.pigeon_stream_send(st.c, p, C.size_t(len(msg))); rv != 0 {
		return streamError("stream send", rv)
	}
	return nil
}

// maxRecordPlaintext must equal PIGEON_MAX_RECORD_PLAINTEXT.
const maxRecordPlaintext = 1<<20 - 17

// Recv reads and opens the next message on the stream. It returns
// io.EOF after the peer's verified close record, and a distinct error
// for a truncated or reset stream.
func (st *Stream) Recv() ([]byte, error) {
	out := make([]byte, maxRecordPlaintext)
	n := C.pigeon_stream_recv(st.c,
		(*C.uint8_t)(unsafe.Pointer(&out[0])), C.size_t(len(out)))
	if n < 0 {
		return nil, streamError("stream recv", n)
	}
	res := make([]byte, int(n))
	copy(res, out[:int(n)])
	return res, nil
}

// Close ends this side's direction with a close record and FIN.
func (st *Stream) Close() error {
	if st == nil || st.c == nil {
		return nil
	}
	if rv := C.pigeon_stream_close_write(st.c); rv != 0 {
		return streamError("stream close", rv)
	}
	return nil
}

// Reset aborts the stream (RESET_STREAM).
func (st *Stream) Reset() error {
	if rv := C.pigeon_stream_reset(st.c); rv != 0 {
		return streamError("stream reset", rv)
	}
	return nil
}

// Free wipes the stream's keys and frees it; it does not touch the
// transport stream. Call before closing the session. Safe to call more
// than once.
func (st *Stream) Free() {
	if st == nil || st.c == nil {
		return
	}
	C.pigeon_stream_free(st.c)
	st.c = nil
}

// Datagram wraps a pigeon_datagram on a session's pre-declared channel.
type Datagram struct {
	c C.pigeon_datagram
}

// Datagram looks up a pre-declared datagram channel by name.
func (s *Session) Datagram(name string) (*Datagram, error) {
	cName := C.CString(name)
	defer C.free(unsafe.Pointer(cName))
	d := &Datagram{}
	rv := C.pigeon_session_get_datagram(s.c, cName, &d.c)
	if rv != 0 {
		return nil, errors.New("cwire: pigeon_session_get_datagram failed")
	}
	return d, nil
}

// Send transmits a datagram payload on this channel.
func (d *Datagram) Send(payload []byte) error {
	var p *C.uint8_t
	if len(payload) > 0 {
		p = (*C.uint8_t)(unsafe.Pointer(&payload[0]))
	}
	if rv := C.pigeon_datagram_send(&d.c, p, C.size_t(len(payload))); rv != 0 {
		return streamError("datagram send", rv)
	}
	return nil
}

// ErrWrongChannel is returned by Datagram.Recv when the next valid
// datagram belongs to another declared channel (it is consumed).
var ErrWrongChannel = errors.New("cwire: wrong channel")

// Recv reads the next datagram part on this channel (🎯T59). Datagrams
// that fail the replay window, the tag or the plaintext checks are
// dropped and counted by the session.
func (d *Datagram) Recv() ([]byte, error) {
	out := make([]byte, 1<<20)
	var part C.pigeon_datagram_part
	n := C.pigeon_datagram_recv(&d.c,
		(*C.uint8_t)(unsafe.Pointer(&out[0])), C.size_t(len(out)), &part)
	switch {
	case n == C.PIGEON_ERR_WRONG_CHANNEL:
		return nil, ErrWrongChannel
	case n < 0:
		return nil, streamError("datagram recv", n)
	}
	res := make([]byte, int(n))
	copy(res, out[:int(n)])
	return res, nil
}
