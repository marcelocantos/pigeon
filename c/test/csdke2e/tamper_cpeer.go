// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build csdke2e

package csdke2e

// 🎯T97.4: the C SDK calls the tamper harness needs, bounded by read
// deadlines (cgo is not allowed in _test.go files).

// #include <stdint.h>
// #include <stdlib.h>
// #include "pigeon.h"
// extern int csdke2e_session_set_deadline(pigeon_session *s, int ms);
// extern int csdke2e_session_alive(pigeon_session *s);
// extern void csdke2e_session_dgram_counts(pigeon_session *s, uint64_t *arrived, uint64_t *queued);
import "C"

import (
	"fmt"
	"os"
	"time"
	"unsafe"
)

// setDeadline bounds every later blocking read on the session's
// transport by d (0 clears it).
func (s *sessionHandle) setDeadline(d time.Duration) {
	ms := int((d + time.Millisecond - 1) / time.Millisecond) // 0 would clear the bound
	if rc := C.csdke2e_session_set_deadline(s.c, C.int(ms)); rc != 0 && os.Getenv("TAMPER_DEBUG") != "" {
		fmt.Fprintf(os.Stderr, "tamper debug: set_read_deadline(%v) = %d\n", d, int(rc))
	}
}

// acceptStreamRC is one bounded accept attempt of the stream named name.
func (s *sessionHandle) acceptStreamRC(name string) (*streamHandle, int) {
	cName := C.CString(name)
	defer C.free(unsafe.Pointer(cName))
	st := &streamHandle{}
	rv := C.pigeon_session_accept_incoming_stream(s.c, cName, &st.c)
	if rv != 0 {
		return nil, int(rv)
	}
	return st, 0
}

// dgramAccount is what became of the datagrams that reached the session's
// transport: how many arrived, how many the transport still queues, and how
// many the session dropped and counted (the replay window, the tag and
// plaintext checks, an undeclared channel, a full per-channel hold).
func (s *sessionHandle) dgramAccount() (arrived, queued, dropped uint64) {
	var a, q C.uint64_t
	C.csdke2e_session_dgram_counts(s.c, &a, &q)
	return uint64(a), uint64(q), uint64(C.pigeon_session_datagrams_dropped(s.c))
}

func (s *sessionHandle) alive() bool { return C.csdke2e_session_alive(s.c) != 0 }

// closeRC sends the close record on the primary stream (section 13).
func (s *sessionHandle) closeRC() int { return int(C.pigeon_session_close(s.c)) }

// awaitCloseRC reads the primary stream for the peer's close record.
func (s *sessionHandle) awaitCloseRC() int { return int(C.pigeon_session_await_close(s.c)) }

func (s *sessionHandle) aborted() bool { return bool(C.pigeon_session_aborted(s.c)) }

// recvInto receives one message into buf; the result is a length or a
// PIGEON_ERR_* code.
func (s *streamHandle) recvInto(buf []byte) int {
	return int(C.pigeon_stream_recv(s.c, (*C.uint8_t)(unsafe.Pointer(&buf[0])), C.size_t(len(buf))))
}

// recvInto receives one datagram part into buf; the result is a length
// or a PIGEON_ERR_* code.
func (d *datagramHandle) recvInto(buf []byte) int {
	var part C.pigeon_datagram_part
	return int(C.pigeon_datagram_recv(&d.c, (*C.uint8_t)(unsafe.Pointer(&buf[0])), C.size_t(len(buf)), &part))
}

// The PIGEON_ERR_* codes the harness maps to kinds.
const (
	cErrTruncated   = int(C.PIGEON_ERR_TRUNCATED)
	cErrReset       = int(C.PIGEON_ERR_RESET)
	cErrAuth        = int(C.PIGEON_ERR_AUTH)
	cErrProtocol    = int(C.PIGEON_ERR_PROTOCOL)
	cErrAborted     = int(C.PIGEON_ERR_ABORTED)
	cErrHandshake   = int(C.PIGEON_ERR_HANDSHAKE)
	cErrSessionLost = int(C.PIGEON_ERR_SESSION_LOST)
	cErrTimeout     = int(C.PIGEON_ERR_TIMEOUT)
	cErrUnknownPeer = int(C.PIGEON_ERR_UNKNOWN_PEER)
)
