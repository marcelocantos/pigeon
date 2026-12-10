// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build csdke2e

package csdke2e

// 🎯T97.13: the C transport's QUIC idle timeout (cgo is not allowed in
// _test.go files).

// #include <stdlib.h>
// #include "pigeon.h"
// #include "pigeon/ngtcp2_transport.h"
// extern pigeon_ngtcp2_transport *csdke2e_idle_open(const char *host, const char *port, unsigned idle_ms);
// extern unsigned csdke2e_idle_advertised_ms(pigeon_ngtcp2_transport *t);
// extern int csdke2e_idle_read(pigeon_ngtcp2_transport *t, unsigned limit_ms, unsigned *elapsed_ms);
// extern void csdke2e_silent_close(pigeon_ngtcp2_transport *t);
import "C"

import (
	"errors"
	"time"
	"unsafe"
)

// idleTransport is a C ngtcp2 transport on a relay connection.
type idleTransport struct{ t *C.pigeon_ngtcp2_transport }

// transportResultTimeout is PIGEON_TRANSPORT_TIMEOUT: a read that ended
// only because its own bound passed.
const transportResultTimeout = int(C.PIGEON_TRANSPORT_TIMEOUT)

func openIdleTransport(host, port string, idle time.Duration) (*idleTransport, error) {
	cHost := C.CString(host)
	defer C.free(unsafe.Pointer(cHost))
	cPort := C.CString(port)
	defer C.free(unsafe.Pointer(cPort))
	t := C.csdke2e_idle_open(cHost, cPort, C.uint(idle/time.Millisecond))
	if t == nil {
		return nil, errors.New("csdke2e_idle_open failed")
	}
	return &idleTransport{t: t}, nil
}

// advertised is the idle timeout the connection told the peer.
func (i *idleTransport) advertised() time.Duration {
	return time.Duration(C.csdke2e_idle_advertised_ms(i.t)) * time.Millisecond
}

// read blocks in one read of the primary stream for at most limit, and
// reports the transport's result and how long it took.
func (i *idleTransport) read(limit time.Duration) (int, time.Duration) {
	var elapsed C.uint
	rv := C.csdke2e_idle_read(i.t, C.uint(limit/time.Millisecond), &elapsed)
	return int(rv), time.Duration(elapsed) * time.Millisecond
}

func (i *idleTransport) close() {
	if i.t != nil {
		C.csdke2e_silent_close(i.t)
		i.t = nil
	}
}
