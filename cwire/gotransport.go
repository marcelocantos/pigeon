// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package cwire

// #include <stdlib.h>
// #include <string.h>
// #include <stdint.h>
// #include "pigeon.h"
// #include "loopback.h"
//
// // The trampolines below are //export'd from gotransport.go's Go side.
// // Forward-declare them here so the .c file's cwire_make_go_transport
// // can reference them by name.
// extern int cwireGoOpenStream(void *udata, pigeon_stream_handle **out);
// extern int cwireGoAcceptStream(void *udata, pigeon_stream_handle **out);
// extern int cwireGoSendOnStream(void *udata, pigeon_stream_handle *h, uint8_t *data, size_t len);
// extern int cwireGoRecvOnStream(void *udata, pigeon_stream_handle *h, uint8_t *buf, size_t buf_len, size_t *out_len);
// extern int cwireGoCloseStream(void *udata, pigeon_stream_handle *h);
// extern int cwireGoResetStream(void *udata, pigeon_stream_handle *h);
// extern int cwireGoSendDatagram(void *udata, uint8_t *data, size_t len);
// extern int cwireGoRecvDatagram(void *udata, uint8_t *buf, size_t buf_len, size_t *out_len);
// extern void cwireGoAbort(void *udata, uint64_t app_error_code);
// extern void cwireGoDiscardDatagrams(void *udata);
//
// // Defined in cwire_pigeon.c.
// extern void cwire_make_go_transport(void *udata, pigeon_transport *out);
//
// typedef struct cwire_go_udata {
//     uintptr_t handle;
// } cwire_go_udata;
//
// extern cwire_go_udata *cwire_alloc_go_udata(uintptr_t handle);
// extern void cwire_free_go_udata(cwire_go_udata *u);
import "C"

import (
	"context"
	"crypto/subtle"
	"errors"
	"io"
	"runtime/cgo"
	"unsafe"

	"github.com/marcelocantos/pigeon/crypto"
)

// GoTransport is the Go-side counterpart of pigeon_transport. A
// concrete implementation provides in-process or networked I/O for a
// pigeon_session driven through cgo.
//
// Stream handles are opaque pointers: cwire stores them behind the
// C-side `pigeon_stream_handle*` and hands them back to the Go
// transport on every per-stream call. The transport must mint each
// handle as a real C pointer (e.g. via C.malloc) so the value can
// round-trip through cgo without uintptr conversions that go vet
// flags.
//
// Each message is one frame (a 4-byte big-endian length prefix on the
// wire, docs/protocol-v2.md section 4). RecvOnStream returns io.EOF for
// a clean end of the peer's direction (FIN) at a frame boundary, an error
// wrapping ErrFrameTooLarge for a length over 1 MiB and any other error for
// a reset or failure. CloseStream ends this side's
// direction (FIN) and must leave the receive direction readable;
// ResetStream aborts both directions.
type GoTransport interface {
	OpenStream() (handle unsafe.Pointer, err error)
	AcceptStream() (handle unsafe.Pointer, err error)
	SendOnStream(handle unsafe.Pointer, msg []byte) error
	RecvOnStream(handle unsafe.Pointer) ([]byte, error)
	CloseStream(handle unsafe.Pointer) error
	ResetStream(handle unsafe.Pointer) error
	SendDatagram(payload []byte) error
	RecvDatagram() ([]byte, error)
}

// ErrFrameTooLarge is what RecvOnStream returns (wrapped is fine) for a
// frame whose length prefix is over 1 MiB (docs/protocol-v2.md section 4).
// The C core aborts the session on it (section 14), in a stream read, a
// peer stream's first frame and the primary stream alike; any other
// RecvOnStream failure only resets that stream.
var ErrFrameTooLarge = errors.New("pigeon: frame length over 1 MiB")

// DatagramDiscarder is implemented by a GoTransport that queues received
// datagrams: the core calls DiscardDatagrams once on the responder, when
// the confirm record verifies, and every datagram received before then is
// dropped, not delivered afterwards (section 7).
type DatagramDiscarder interface {
	DiscardDatagrams()
}

// Aborter is implemented by a GoTransport whose connection the C core can
// abort: on every session, session-handshake and pairing abort the core
// calls Abort(0x1), and the transport closes its connection with that
// QUIC application error code and an empty reason (docs/protocol-v2.md
// section 14). Blocked and later calls then fail.
type Aborter interface {
	Abort(appErrorCode uint64)
}

// StreamReleaser is implemented by a GoTransport that keeps per-handle
// state: a Session calls ReleaseStream once it has freed the stream that
// used the handle (and for the primary stream when the session closes).
type StreamReleaser interface {
	ReleaseStream(handle unsafe.Pointer)
}

// ReadStopper is implemented by a GoTransport that can stop reading a
// stream (STOP_SENDING toward the peer) and fail a RecvOnStream blocked
// on it. Stream.Close uses it to end a receive in progress before it
// frees the stream; a transport without it makes Close wait for the
// receive to return on its own.
type ReadStopper interface {
	StopReading(handle unsafe.Pointer)
}

// OpenContexter is implemented by a GoTransport whose OpenStream can wait
// for the peer's stream credit: Session.OpenStreamContext sets the context
// the next OpenStream waits on (and clears it afterwards), so a caller's
// context bounds the wait. A transport without it opens at once or fails.
type OpenContexter interface {
	SetOpenContext(ctx context.Context)
}

// GoTransportRef ties a GoTransport to a cgo.Handle. The C-side
// transport vtable holds a pointer to a small heap-allocated box
// (cwire_go_udata) that carries the cgo.Handle bit-pattern; the
// //export'd trampolines below recover it via a normal C-pointer
// dereference (no unsafe.Pointer ↔ uintptr round-trip, no vet flag).
//
// Lifecycle: the ref must outlive every pigeon_session that copies its
// transport vtable. A Session returned by Connect or Accept owns its ref
// and closes it in Session.Close; otherwise call Close() once no session
// references the transport.
type GoTransportRef struct {
	handle cgo.Handle
	cudata *C.cwire_go_udata
}

// NewGoTransportRef registers a Go transport with the cgo handle
// table and allocates the C-side userdata box.
func NewGoTransportRef(t GoTransport) *GoTransportRef {
	h := cgo.NewHandle(t)
	cu := C.cwire_alloc_go_udata(C.uintptr_t(h))
	return &GoTransportRef{handle: h, cudata: cu}
}

// transport returns the registered GoTransport.
func (r *GoTransportRef) transport() GoTransport {
	if r == nil || r.handle == 0 {
		return nil
	}
	return r.handle.Value().(GoTransport)
}

// Close releases the cgo.Handle and frees the C-side userdata box.
// Safe to call multiple times.
func (r *GoTransportRef) Close() {
	if r == nil {
		return
	}
	if r.cudata != nil {
		C.cwire_free_go_udata(r.cudata)
		r.cudata = nil
	}
	if r.handle != 0 {
		r.handle.Delete()
		r.handle = 0
	}
}

// NewGoSessionPair runs a full in-memory Noise_IKpsk2 session handshake
// (fresh static keys and psk) between two connected Go transports and
// returns the initiator's and the responder's v2 sessions. The
// initiator opens the primary stream on its transport; the responder
// accepts it. Both refs must outlive the sessions. Tests only.
func NewGoSessionPair(initiator, responder *GoTransportRef, datagrams []DatagramChannel) (*Session, *Session, error) {
	if initiator == nil || initiator.cudata == nil || responder == nil || responder.cudata == nil {
		return nil, nil, errors.New("cwire: nil GoTransportRef")
	}
	var ti, tr C.pigeon_transport
	C.cwire_make_go_transport(unsafe.Pointer(initiator.cudata), &ti)
	C.cwire_make_go_transport(unsafe.Pointer(responder.cudata), &tr)
	si, sr, err := newSessionPair(&ti, &tr, datagrams)
	if err != nil {
		return nil, nil, err
	}
	// The sessions release stream handles through their transports, as
	// sessions made by Connect and Accept do.
	si.transport = initiator.transport()
	sr.transport = responder.transport()
	return si, sr, nil
}

// --- //export'd trampolines ---
//
// Each one recovers the GoTransport from the cgo.Handle stashed in
// the C transport's userdata, dispatches to the Go method, and
// translates errors to a -1 return.

//export cwireGoOpenStream
func cwireGoOpenStream(udata unsafe.Pointer, out **C.pigeon_stream_handle) C.int {
	t := recoverGoTransport(udata)
	h, err := t.OpenStream()
	if err != nil {
		return -1
	}
	*out = (*C.pigeon_stream_handle)(h)
	return 0
}

//export cwireGoAcceptStream
func cwireGoAcceptStream(udata unsafe.Pointer, out **C.pigeon_stream_handle) C.int {
	t := recoverGoTransport(udata)
	h, err := t.AcceptStream()
	if err != nil {
		return -1
	}
	*out = (*C.pigeon_stream_handle)(h)
	return 0
}

//export cwireGoSendOnStream
func cwireGoSendOnStream(udata unsafe.Pointer, h *C.pigeon_stream_handle, data *C.uint8_t, n C.size_t) C.int {
	t := recoverGoTransport(udata)
	src := unsafe.Slice((*byte)(unsafe.Pointer(data)), int(n))
	msg := make([]byte, len(src))
	copy(msg, src)
	if err := t.SendOnStream(unsafe.Pointer(h), msg); err != nil {
		return -1
	}
	return 0
}

//export cwireGoRecvOnStream
func cwireGoRecvOnStream(udata unsafe.Pointer, h *C.pigeon_stream_handle, buf *C.uint8_t, buflen C.size_t, outlen *C.size_t) C.int {
	t := recoverGoTransport(udata)
	msg, err := t.RecvOnStream(unsafe.Pointer(h))
	if errors.Is(err, io.EOF) {
		// A clean end of the peer's direction (FIN). The session reports
		// truncation unless a verified close record came first.
		return C.PIGEON_TRANSPORT_STREAM_END
	}
	if errors.Is(err, ErrFrameTooLarge) {
		return C.PIGEON_TRANSPORT_FRAME_TOO_LARGE
	}
	if err != nil {
		return -1
	}
	if C.size_t(len(msg)) > buflen {
		return -1
	}
	if len(msg) > 0 {
		dst := unsafe.Slice((*byte)(unsafe.Pointer(buf)), int(buflen))
		copy(dst, msg)
	}
	*outlen = C.size_t(len(msg))
	return 0
}

//export cwireGoCloseStream
func cwireGoCloseStream(udata unsafe.Pointer, h *C.pigeon_stream_handle) C.int {
	t := recoverGoTransport(udata)
	if err := t.CloseStream(unsafe.Pointer(h)); err != nil {
		return -1
	}
	return 0
}

//export cwireGoResetStream
func cwireGoResetStream(udata unsafe.Pointer, h *C.pigeon_stream_handle) C.int {
	t := recoverGoTransport(udata)
	if err := t.ResetStream(unsafe.Pointer(h)); err != nil {
		return -1
	}
	return 0
}

//export cwireGoSendDatagram
func cwireGoSendDatagram(udata unsafe.Pointer, data *C.uint8_t, n C.size_t) C.int {
	t := recoverGoTransport(udata)
	src := unsafe.Slice((*byte)(unsafe.Pointer(data)), int(n))
	msg := make([]byte, len(src))
	copy(msg, src)
	if err := t.SendDatagram(msg); err != nil {
		return -1
	}
	return 0
}

//export cwireGoRecvDatagram
func cwireGoRecvDatagram(udata unsafe.Pointer, buf *C.uint8_t, buflen C.size_t, outlen *C.size_t) C.int {
	t := recoverGoTransport(udata)
	msg, err := t.RecvDatagram()
	if err != nil {
		return -1
	}
	if C.size_t(len(msg)) > buflen {
		return -1
	}
	if len(msg) > 0 {
		dst := unsafe.Slice((*byte)(unsafe.Pointer(buf)), int(buflen))
		copy(dst, msg)
	}
	*outlen = C.size_t(len(msg))
	return 0
}

//export cwireGoDiscardDatagrams
func cwireGoDiscardDatagrams(udata unsafe.Pointer) {
	if d, ok := recoverGoTransport(udata).(DatagramDiscarder); ok {
		d.DiscardDatagrams()
	}
}

//export cwireGoAbort
func cwireGoAbort(udata unsafe.Pointer, code C.uint64_t) {
	if a, ok := recoverGoTransport(udata).(Aborter); ok {
		a.Abort(uint64(code))
	}
}

func recoverGoTransport(udata unsafe.Pointer) GoTransport {
	cu := (*C.cwire_go_udata)(udata)
	h := cgo.Handle(cu.handle)
	return h.Value().(GoTransport)
}

// --- Identity bridge (pairing.go) ---
//
// The pairing handshake's static-key X25519 runs in the identity, not in
// C: the C core calls back here through cwire_static_dh_trampoline
// (cwire_pigeon.c) with a box holding a cgo.Handle for the identity.

//export cwireGoStaticDH
func cwireGoStaticDH(udata unsafe.Pointer, peerPublic *C.uint8_t, out *C.uint8_t) C.int {
	cu := (*C.cwire_go_udata)(udata)
	id := cgo.Handle(cu.handle).Value().(crypto.Identity)
	peer := C.GoBytes(unsafe.Pointer(peerPublic), staticKeyLen)
	shared, err := id.ECDH(peer)
	if err != nil || len(shared) != staticKeyLen {
		return -1
	}
	dst := unsafe.Slice((*byte)(unsafe.Pointer(out)), staticKeyLen)
	copy(dst, shared)
	clear(shared)
	return 0
}

// --- Record lookup bridge (handshake.go) ---
//
// The responder's record lookup, called by the C core with the
// initiator's authenticated static key.

//export cwireGoLookup
func cwireGoLookup(udata unsafe.Pointer, peerStatic *C.uint8_t, out *C.pigeon_pairing_record) C.int {
	cu := (*C.cwire_go_udata)(udata)
	fn := cgo.Handle(cu.handle).Value().(func([]byte) (*crypto.PairingRecord, bool))
	peer := C.GoBytes(unsafe.Pointer(peerStatic), staticKeyLen)
	rec, ok := fn(peer)
	if !ok || rec == nil || rec.Role != crypto.RoleResponder ||
		len(rec.PeerStaticPublic) != staticKeyLen ||
		subtle.ConstantTimeCompare(rec.PeerStaticPublic, peer) != 1 {
		return -1
	}
	c, err := recordToC(rec)
	if err != nil {
		return -1
	}
	*out = *c
	freeRecordC(c)
	return 0
}
