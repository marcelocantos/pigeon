// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Wraps the amalgamated C library (dist/pigeon.c) into the cgo build
// of package cwire. We compile the amalgamation here rather than
// linking a static lib because libpigeon hasn't been packaged yet —
// once T32 step 3 finishes the multi-stream port, this file can be
// replaced with a `#cgo LDFLAGS: -lpigeon` and a binary distribution.
//
// dist/pigeon.c must be regenerated whenever the C sources change:
//   make amalgamate

#include "pigeon.c"
#include "loopback.h"

#include <string.h>
#include <stdlib.h>

// Runs pigeon_test_session_pair with its args struct on the C stack: a
// Go-allocated args struct would hold Go pointers to the transports,
// which cgo forbids.
int cwire_test_session_pair(const pigeon_transport *initiator,
                            const pigeon_transport *responder,
                            const pigeon_dgchannel_def *datagrams,
                            size_t datagram_count,
                            pigeon_session **out_initiator,
                            pigeon_session **out_responder)
{
    pigeon_test_session_pair_args args = {
        .initiator = initiator,
        .responder = responder,
        .datagrams = datagrams,
        .datagram_count = datagram_count,
    };
    return pigeon_test_session_pair(&args, out_initiator, out_responder);
}

// User-data box for the Go transport bridge. We can't pass a
// cgo.Handle bit-pattern through `void *userdata` without
// unsafe.Pointer ↔ uintptr conversions that go vet (correctly)
// flags as risky. Instead we malloc a tiny C struct that carries the
// handle, hand its pointer to the C library as userdata, and the
// //export'd Go trampolines recover the handle by reading
// `udata->handle` — a normal C pointer dereference, no vet flag.
typedef struct cwire_go_udata {
    uintptr_t handle;
} cwire_go_udata;

cwire_go_udata *cwire_alloc_go_udata(uintptr_t handle)
{
    cwire_go_udata *u = (cwire_go_udata *)calloc(1, sizeof(*u));
    if (u) u->handle = handle;
    return u;
}

void cwire_free_go_udata(cwire_go_udata *u)
{
    free(u);
}

// Forward-declare the //export'd Go trampolines from gotransport.go.
// cgo emits their definitions into _cgo_export.c so they're linked
// into the same shared object. We avoid #including _cgo_export.h
// here because that header pulls in the cgo prelude (which makes
// builds slower and creates duplicate-symbol risk).
extern int cwireGoOpenStream(void *udata, pigeon_stream_handle **out);
extern int cwireGoAcceptStream(void *udata, pigeon_stream_handle **out);
extern int cwireGoSendOnStream(void *udata, pigeon_stream_handle *h,
                               const uint8_t *data, size_t len);
extern int cwireGoRecvOnStream(void *udata, pigeon_stream_handle *h,
                               uint8_t *buf, size_t buf_len, size_t *out_len);
extern int cwireGoCloseStream(void *udata, pigeon_stream_handle *h);
extern int cwireGoResetStream(void *udata, pigeon_stream_handle *h);
extern int cwireGoSendDatagram(void *udata, const uint8_t *data, size_t len);
extern int cwireGoRecvDatagram(void *udata, uint8_t *buf, size_t buf_len,
                               size_t *out_len);
extern void cwireGoAbort(void *udata, uint64_t app_error_code);
extern void cwireGoDiscardDatagrams(void *udata);

// Populate a pigeon_transport vtable with the //export'd Go
// callbacks. `udata` is the cgo.Handle (uintptr cast to void*) for
// the Go transport instance. cwire/gotransport.go calls this from
// NewGoSessionPair, Connect, Accept and the pairing bridge.
void cwire_make_go_transport(void *udata, pigeon_transport *out)
{
    memset(out, 0, sizeof(*out));
    out->userdata        = udata;
    out->open_stream     = cwireGoOpenStream;
    out->accept_stream   = cwireGoAcceptStream;
    out->send_on_stream  = cwireGoSendOnStream;
    out->recv_on_stream  = cwireGoRecvOnStream;
    out->close_stream    = cwireGoCloseStream;
    out->reset_stream    = cwireGoResetStream;
    out->send_datagram   = cwireGoSendDatagram;
    out->recv_datagram   = cwireGoRecvDatagram;
    // The Go SDK enforces the handshake deadline with QUIC stream
    // deadlines (api.go), so set_read_deadline stays NULL. The core's
    // aborts close the connection through cwireGoAbort.
    out->abort           = cwireGoAbort;
    // The responder drops datagrams that arrived before key confirmation
    // (section 7); a transport that queues none ignores the call. The Go
    // pairing package enforces the token's expiry with its own timer
    // (pairing.Ceremony.expire), so set_read_cap stays NULL.
    out->discard_datagrams = cwireGoDiscardDatagrams;
}

// --- Pairing (protocol v2) ---
//
// The C core performs the static-key X25519 of the pairing handshake
// through a callback, so a crypto.Identity never hands its private key
// to C. The callback's userdata is a cwire_go_udata box holding a
// cgo.Handle for the Identity (same box pattern as the transport
// bridge); cwireGoStaticDH (pairing.go) recovers it.

extern int cwireGoStaticDH(void *udata, uint8_t *peer_public, uint8_t *out);

static int cwire_static_dh_trampoline(void *udata,
                                      const uint8_t peer_public[PIGEON_NOISE_KEY_LEN],
                                      uint8_t out[PIGEON_NOISE_KEY_LEN])
{
    return cwireGoStaticDH(udata, (uint8_t *)peer_public, out);
}

// Builds the static key and the pairing args on the C stack (a
// Go-allocated args struct would hold Go pointers, which cgo forbids),
// takes the transport's one stream as the bridged primary, and creates
// the ceremony. The handshake copies the static key.
int cwire_pairing_new(int responder,
                      pigeon_pairing_token *token,
                      const uint8_t *static_public,
                      void *identity_udata,
                      const uint8_t *challenge,
                      const pigeon_transport *transport,
                      pigeon_pairing **out)
{
    if (!token || !static_public || !transport || !out) return PIGEON_ERR;
    pigeon_noise_static_key key;
    memcpy(key.public_key, static_public, PIGEON_NOISE_KEY_LEN);
    key.dh = cwire_static_dh_trampoline;
    key.userdata = identity_udata;

    pigeon_stream_handle *primary = NULL;
    int got = responder ? transport->accept_stream(transport->userdata, &primary)
                        : transport->open_stream(transport->userdata, &primary);
    if (got != 0 || !primary) return PIGEON_ERR;

    pigeon_pairing_args args = {
        .token = token,
        .identity = &key,
        .transport = transport,
        .primary = primary,
        .challenge = challenge,
    };
    return responder ? pigeon_pairing_responder_new(&args, out)
                     : pigeon_pairing_initiator_new(&args, out);
}

// --- Session handshake (protocol v2 reconnect) ---
//
// The static key's DH runs in the Go identity (cwire_static_dh_trampoline
// above); the responder's record lookup runs in Go through
// cwireGoLookup (handshake.go), keyed by the initiator's authenticated
// static key. Args are built on the C stack (a Go-allocated args struct
// would hold Go pointers, which cgo forbids).

extern int cwireGoLookup(void *udata, uint8_t *peer_static, pigeon_pairing_record *out);

static int cwire_lookup_trampoline(void *udata,
                                   const uint8_t peer_static[PIGEON_NOISE_KEY_LEN],
                                   pigeon_pairing_record *out)
{
    return cwireGoLookup(udata, (uint8_t *)peer_static, out);
}

int cwire_session_connect(const uint8_t *static_public,
                          void *identity_udata,
                          const pigeon_pairing_record *record,
                          const char *route,
                          const uint8_t *challenge,
                          const pigeon_transport *transport,
                          pigeon_stream_handle *primary,
                          const pigeon_dgchannel_def *datagrams,
                          size_t datagram_count,
                          pigeon_session **out)
{
    if (!static_public || !record || !transport || !out) return PIGEON_ERR;
    pigeon_noise_static_key key;
    memcpy(key.public_key, static_public, PIGEON_NOISE_KEY_LEN);
    key.dh = cwire_static_dh_trampoline;
    key.userdata = identity_udata;
    pigeon_session_handshake_args a = {
        .identity = &key,
        .record = record,
        .route = route,
        .challenge = challenge,
        .transport = transport,
        .primary = primary,
        .datagrams = datagrams,
        .datagram_count = datagram_count,
    };
    return pigeon_session_connect(&a, out);
}

int cwire_session_accept(const uint8_t *static_public,
                         void *identity_udata,
                         void *lookup_udata,
                         const pigeon_transport *transport,
                         pigeon_stream_handle *primary,
                         const pigeon_dgchannel_def *datagrams,
                         size_t datagram_count,
                         pigeon_session **out)
{
    if (!static_public || !transport || !out) return PIGEON_ERR;
    pigeon_noise_static_key key;
    memcpy(key.public_key, static_public, PIGEON_NOISE_KEY_LEN);
    key.dh = cwire_static_dh_trampoline;
    key.userdata = identity_udata;
    pigeon_session_handshake_args a = {
        .identity = &key,
        .lookup = cwire_lookup_trampoline,
        .lookup_userdata = lookup_udata,
        .transport = transport,
        .primary = primary,
        .datagrams = datagrams,
        .datagram_count = datagram_count,
    };
    return pigeon_session_accept(&a, out);
}

// --- Connect admission (🎯T97.7, docs/protocol-v2.md section 5.5) ---
//
// The backend's stateless checks on an admit request, with the static
// key's DH and the record lookup in Go as above.

int cwire_session_admit_check(const uint8_t *static_public,
                              void *identity_udata,
                              void *lookup_udata,
                              const uint8_t *challenge,
                              const uint8_t *message1, size_t message1_len)
{
    if (!static_public) return PIGEON_ERR;
    pigeon_noise_static_key key;
    memcpy(key.public_key, static_public, PIGEON_NOISE_KEY_LEN);
    key.dh = cwire_static_dh_trampoline;
    key.userdata = identity_udata;
    pigeon_session_admit_args a = {
        .identity = &key,
        .lookup = cwire_lookup_trampoline,
        .lookup_userdata = lookup_udata,
    };
    return pigeon_session_admit_check(&a, challenge, message1, message1_len);
}

int cwire_pairing_admit_check(pigeon_pairing_token *token,
                              const uint8_t *static_public,
                              void *identity_udata,
                              const uint8_t *challenge,
                              const uint8_t *message1, size_t message1_len)
{
    if (!static_public) return PIGEON_ERR;
    pigeon_noise_static_key key;
    memcpy(key.public_key, static_public, PIGEON_NOISE_KEY_LEN);
    key.dh = cwire_static_dh_trampoline;
    key.userdata = identity_udata;
    pigeon_pairing_admit_args a = {.token = token, .identity = &key};
    return pigeon_pairing_admit_check(&a, challenge, message1, message1_len);
}
