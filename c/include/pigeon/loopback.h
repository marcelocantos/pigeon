// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// In-process loopback transport for the pigeon peer library. Two
// endpoints route streams and datagrams to each other in memory, with
// no I/O. All language wrappers (cgo, SwiftPM, JNI) use this to drive
// pigeon_session / pigeon_stream / pigeon_datagram round-trip tests
// without pulling in ngtcp2 or a live relay.
//
// Heap-allocated so host-language callers can manage lifetime through
// their idiomatic patterns (Go finalisers, Swift Unmanaged, JNI
// pointer-return). Pair two endpoints with pigeon_loopback_pair, then
// fill a pigeon_transport from each via pigeon_loopback_fill_transport.

#ifndef PIGEON_LOOPBACK_H
#define PIGEON_LOOPBACK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "pigeon.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct pigeon_loopback_endpoint pigeon_loopback_endpoint;

// Allocate a fresh endpoint. Returns NULL on allocation failure.
pigeon_loopback_endpoint *pigeon_loopback_new(void);

// Pair two endpoints together. Each endpoint's send/open routes to
// the other's receive/accept queue.
void pigeon_loopback_pair(pigeon_loopback_endpoint *a,
                          pigeon_loopback_endpoint *b);

// Fill a pigeon_transport with the loopback vtable for endpoint e.
// The pigeon_transport's userdata pointer is set to e.
void pigeon_loopback_fill_transport(pigeon_transport *t,
                                    pigeon_loopback_endpoint *e);

// Free an endpoint allocated by pigeon_loopback_new. Idempotent on NULL.
void pigeon_loopback_free(pigeon_loopback_endpoint *e);

// The transport's abort hook closes both endpoints: every later call on
// either fails. True once e's connection was aborted, with the QUIC
// application error code in *app_error_code (may be NULL).
bool pigeon_loopback_aborted(const pigeon_loopback_endpoint *e, uint64_t *app_error_code);

// The read deadline last armed on e through set_read_deadline (0 =
// none) and its flags. Loopback reads never block, so it is only
// recorded, for tests that check the core arms and clears it.
uint32_t pigeon_loopback_read_deadline(const pigeon_loopback_endpoint *e, unsigned *flags);

// --- In-memory session handshake (TEST ONLY) ---
//
// Runs a complete Noise_IKpsk2 session handshake (docs/protocol-v2.md
// section 6) between two connected transports, with freshly generated
// static keys and psk, then builds both v2 sessions; the responder's
// session exists only after the initiator's confirm record verifies.
// The initiator opens the primary stream on `initiator`; the responder
// accepts it on `responder`. The steps run in order on the calling
// thread, so each transport's receive must return a message the peer
// has already sent (the loopback above, or any blocking transport).
//
// This is the only way tests in any SDK obtain a session without a
// relay: no caller ever supplies key material.
typedef struct {
    const pigeon_transport     *initiator;
    const pigeon_transport     *responder;
    const pigeon_dgchannel_def *datagrams; // declared on both sessions
    size_t                      datagram_count;
} pigeon_test_session_pair_args;

int pigeon_test_session_pair(const pigeon_test_session_pair_args *args,
                             pigeon_session **out_initiator,
                             pigeon_session **out_responder);

#ifdef __cplusplus
}
#endif

#endif // PIGEON_LOOPBACK_H
