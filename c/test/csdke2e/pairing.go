// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build csdke2e

package csdke2e

// Go wrappers over the C side of the C <-> Go pairing tests
// (csdke2e_pigeon.c): a C application pairing over the native ngtcp2
// stack. Records come back in their "PGR" v2 encoding from the C
// encoder.

// #include <stdlib.h>
// #include <stdint.h>
// #include "pigeon.h"
//
// typedef struct csdke2e_pair_responder csdke2e_pair_responder;
// extern int csdke2e_pair_responder_new(const char *host, const char *port, const char *relay_url,
//                                       const pigeon_keypair *id, uint64_t expiry,
//                                       csdke2e_pair_responder **out);
// extern const char *csdke2e_pair_responder_token(const csdke2e_pair_responder *r);
// extern int csdke2e_pair_responder_run(csdke2e_pair_responder *r, int accept,
//                                       pigeon_pairing_record *out, char *code);
// extern void csdke2e_pair_responder_free(csdke2e_pair_responder *r);
// extern int csdke2e_pair_initiate(const char *host, const char *port, const char *token_text,
//                                  const pigeon_keypair *id, int accept,
//                                  pigeon_pairing_record *out, char *code);
import "C"

import (
	"crypto/ecdh"
	"fmt"
	"time"
	"unsafe"
)

func cKeypairFrom(priv *ecdh.PrivateKey) *C.pigeon_keypair {
	kp := (*C.pigeon_keypair)(C.calloc(1, C.sizeof_pigeon_keypair))
	for i, b := range priv.Bytes() {
		kp.private_key[i] = C.uint8_t(b)
	}
	for i, b := range priv.PublicKey().Bytes() {
		kp.public_key[i] = C.uint8_t(b)
	}
	return kp
}

func freeKeypair(kp *C.pigeon_keypair) {
	C.pigeon_secure_zero(unsafe.Pointer(kp), C.sizeof_pigeon_keypair)
	C.free(unsafe.Pointer(kp))
}

// cPairOutcome is one C ceremony's result: the code and the encoded
// record.
type cPairOutcome struct {
	code   string
	record []byte
}

func cOutcome(rv C.int, rec *C.pigeon_pairing_record, code *C.char) (*cPairOutcome, error) {
	if rv != C.PIGEON_OK {
		return nil, fmt.Errorf("C ceremony failed: %d", int(rv))
	}
	buf := (*C.uint8_t)(C.malloc(C.PIGEON_PAIRING_RECORD_MAX_LEN))
	defer C.free(unsafe.Pointer(buf))
	var n C.size_t
	if erv := C.pigeon_pairing_record_encode(rec, buf, C.PIGEON_PAIRING_RECORD_MAX_LEN, &n); erv != C.PIGEON_OK {
		return nil, fmt.Errorf("pigeon_pairing_record_encode: %d", int(erv))
	}
	return &cPairOutcome{code: C.GoString(code), record: C.GoBytes(unsafe.Pointer(buf), C.int(n))}, nil
}

// cResponder is a C responder: a relay-assigned instance and its token.
type cResponder struct {
	r  *C.csdke2e_pair_responder
	kp *C.pigeon_keypair
}

func newCResponder(host, port, relayURL string, priv *ecdh.PrivateKey, expiry time.Time) (*cResponder, error) {
	ch, cp, cu := C.CString(host), C.CString(port), C.CString(relayURL)
	defer C.free(unsafe.Pointer(ch))
	defer C.free(unsafe.Pointer(cp))
	defer C.free(unsafe.Pointer(cu))
	kp := cKeypairFrom(priv)
	var r *C.csdke2e_pair_responder
	if rv := C.csdke2e_pair_responder_new(ch, cp, cu, kp, C.uint64_t(expiry.Unix()), &r); rv != C.PIGEON_OK {
		freeKeypair(kp)
		return nil, fmt.Errorf("C responder: %d", int(rv))
	}
	return &cResponder{r: r, kp: kp}, nil
}

func (r *cResponder) token() string { return C.GoString(C.csdke2e_pair_responder_token(r.r)) }

// run parks a listen and runs one ceremony with the given verdict.
func (r *cResponder) run(accept bool) (*cPairOutcome, error) {
	rec := (*C.pigeon_pairing_record)(C.calloc(1, C.sizeof_pigeon_pairing_record))
	defer func() {
		C.pigeon_pairing_record_wipe(rec)
		C.free(unsafe.Pointer(rec))
	}()
	code := (*C.char)(C.calloc(1, C.PIGEON_PAIRING_CODE_LEN+1))
	defer C.free(unsafe.Pointer(code))
	a := C.int(0)
	if accept {
		a = 1
	}
	return cOutcome(C.csdke2e_pair_responder_run(r.r, a, rec, code), rec, code)
}

func (r *cResponder) free() {
	C.csdke2e_pair_responder_free(r.r)
	freeKeypair(r.kp)
}

// cInitiate runs a C initiator ceremony with the token text.
func cInitiate(host, port, token string, priv *ecdh.PrivateKey, accept bool) (*cPairOutcome, error) {
	ch, cp, ct := C.CString(host), C.CString(port), C.CString(token)
	defer C.free(unsafe.Pointer(ch))
	defer C.free(unsafe.Pointer(cp))
	defer C.free(unsafe.Pointer(ct))
	kp := cKeypairFrom(priv)
	defer freeKeypair(kp)
	rec := (*C.pigeon_pairing_record)(C.calloc(1, C.sizeof_pigeon_pairing_record))
	defer func() {
		C.pigeon_pairing_record_wipe(rec)
		C.free(unsafe.Pointer(rec))
	}()
	code := (*C.char)(C.calloc(1, C.PIGEON_PAIRING_CODE_LEN+1))
	defer C.free(unsafe.Pointer(code))
	a := C.int(0)
	if accept {
		a = 1
	}
	return cOutcome(C.csdke2e_pair_initiate(ch, cp, ct, kp, a, rec, code), rec, code)
}
