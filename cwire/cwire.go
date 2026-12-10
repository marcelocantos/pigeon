// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Package cwire is the cgo bridge to libpigeon: wire-format helpers
// (varint, stream-header) plus connect, pairing, session, and listener
// wrappers over the C peer library. Sessions use the C v2 record layer
// (docs/protocol-v2.md sections 11-12) and are built only from a
// completed handshake.
//
// Build mode: cgo. Compiles the shipped dist/pigeon.c and links against
// system libsodium (pkg-config libsodium). Consumers need the libsodium
// development package; c/vendor/build is only for source-tree C SDK builds.
package cwire

// #cgo CFLAGS: -I${SRCDIR}/../dist -I${SRCDIR}/../c/src -DPIGEON_CRYPTO_LIBSODIUM
// #cgo CFLAGS: -fstack-protector-strong -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=2
// #cgo pkg-config: libsodium
// #include <stdlib.h>
// #include <string.h>
// #include "pigeon.h"
import "C"

import (
	"errors"
	"unsafe"
)

// EncodeUvarint encodes v in Go's binary.PutUvarint format using the
// C implementation; useful for proving wire-byte equivalence between
// the Go and C peer libraries.
func EncodeUvarint(v uint64) []byte {
	var buf [10]byte
	n := C.pigeon_uvarint_encode(C.uint64_t(v),
		(*C.uint8_t)(unsafe.Pointer(&buf[0])), 10)
	if n < 0 {
		return nil
	}
	out := make([]byte, int(n))
	copy(out, buf[:int(n)])
	return out
}

// DecodeUvarint mirrors EncodeUvarint via the C implementation.
// Returns the decoded value and the number of bytes consumed (1..10),
// or an error if the input is truncated or malformed.
func DecodeUvarint(buf []byte) (uint64, int, error) {
	if len(buf) == 0 {
		return 0, 0, errors.New("cwire: empty buf")
	}
	var v C.uint64_t
	n := C.pigeon_uvarint_decode(
		(*C.uint8_t)(unsafe.Pointer(&buf[0])),
		C.size_t(len(buf)),
		&v)
	switch {
	case n > 0:
		return uint64(v), int(n), nil
	case n == 0:
		return 0, 0, errors.New("cwire: truncated varint")
	default:
		return 0, 0, errors.New("cwire: malformed varint")
	}
}
