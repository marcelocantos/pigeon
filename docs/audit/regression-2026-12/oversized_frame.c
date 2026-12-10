// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Audit regression for docs/protocol-v2.md section 4 and the section 14
// row "Frame length over 1 MiB | abort". Exits 0 when the defect is
// present: a length above PIGEON_MAX_MSG (1 048 576) does not abort the
// session. Exits 1 if that no longer happens.
//
// Two halves, because the session never sees L. The ngtcp2 transport
// parses it and returns -1; the session treats every -1 as a reset of
// that stream, or as a lost connection on the primary stream.
//
// Build and run (from the repo root, after `make amalgamate` and
// `make build-vendor-deps`):
//
//   clang -O1 -g -fno-omit-frame-pointer \
//     -fsanitize=address,undefined -fno-sanitize=function \
//     -fno-sanitize-recover=all \
//     -DPIGEON_CRYPTO_LIBSODIUM \
//     -Ic/include -Ic/src -Idist -Ic/vendor/build/include \
//     docs/audit/regression-2026-12/oversized_frame.c dist/pigeon.c \
//     c/vendor/build/lib/libngtcp2_crypto_quictls.a \
//     c/vendor/build/lib/libngtcp2.a \
//     c/vendor/build/lib/libssl.a \
//     c/vendor/build/lib/libcrypto.a \
//     c/vendor/build/lib/libsodium.a \
//     -lpthread -ldl -framework Security -framework CoreFoundation \
//     -o docs/audit/regression-2026-12/oversized_frame
//   ASAN_OPTIONS=detect_leaks=0:abort_on_error=1:halt_on_error=1 \
//     UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
//     ./docs/audit/regression-2026-12/oversized_frame

#include "pigeon.h"
#include "record_internal.h"
#include "session_internal.h"
#include "ngtcp2_transport.c"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks = 0;
#define CHECK(cond) do { checks++; if (!(cond)) { \
    fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    return 1; } } while (0)

static pigeon_ngtcp2_transport *seam_new(void)
{
    pigeon_ngtcp2_transport *t = calloc(1, sizeof(*t));
    if (!t) return NULL;
    t->fd = -1;
    t->stream_id = -1;
    for (int i = 0; i < PIGEON_NGTCP2_MAX_SLOTS; i++) t->slots[i].stream_id = -1;
    pthread_mutex_init(&t->io_mu, NULL);
    pthread_cond_init(&t->io_idle, NULL);
    t->io_ready = true;
    return t;
}

static void seam_free(pigeon_ngtcp2_transport *t)
{
    pigeon_ngtcp2_transport_close(t);
    pthread_cond_destroy(&t->io_idle);
    pthread_mutex_destroy(&t->io_mu);
    free(t);
}

static pigeon_stream_handle *peer_stream(pigeon_ngtcp2_transport *t, int64_t id)
{
    if (stream_open_cb(NULL, id, t) != 0) return NULL;
    pigeon_stream_handle *h = NULL;
    if (transport_accept_stream(t, &h) != 0) return NULL;
    return h;
}

static int deliver(pigeon_ngtcp2_transport *t, int64_t id, const uint8_t *p, size_t n)
{
    return recv_stream_data_cb(NULL, 0, id, 0, p, n, t, NULL);
}

// L = 1 048 577 on one stream. The connection stays usable: a second
// stream still delivers a normal frame, and nothing marks the transport
// broken (transport_abort is what would).
static int check_transport(void)
{
    pigeon_ngtcp2_transport *t = seam_new();
    CHECK(t != NULL);
    pigeon_stream_handle *h = peer_stream(t, 1);
    CHECK(h != NULL);
    const uint8_t hdr[4] = {0x00, 0x10, 0x00, 0x01}; // 1048577 > PIGEON_MAX_MSG
    CHECK(deliver(t, 1, hdr, sizeof(hdr)) == 0);

    uint8_t *buf = malloc(PIGEON_MAX_MSG);
    CHECK(buf != NULL);
    size_t n = 99;
    int rc = transport_recv_on_stream(t, h, buf, PIGEON_MAX_MSG, &n);
    free(buf);
    CHECK(rc == -1);
    CHECK(!t->broken);
    CHECK(t->close_sent == false);
    pigeon_ngtcp2_stream_slot *slot = slot_of(t, h);
    CHECK(slot != NULL && slot->peer_reset);

    pigeon_stream_handle *h2 = peer_stream(t, 5);
    CHECK(h2 != NULL);
    const uint8_t ok[7] = {0, 0, 0, 3, 'y', 'e', 's'};
    CHECK(deliver(t, 5, ok, sizeof(ok)) == 0);
    uint8_t out[8];
    n = 0;
    CHECK(transport_recv_on_stream(t, h2, out, sizeof(out), &n) == 0);
    CHECK(n == 3 && memcmp(out, "yes", 3) == 0);
    CHECK(!t->broken);
    seam_free(t);
    return 0;
}

// The session's reaction to that -1. recv_on_stream is what the
// transport returns above; the rest of the vtable succeeds so the
// session can be built and a stream opened.
static int stub_open(void *ud, pigeon_stream_handle **out)
{
    (void)ud;
    *out = (pigeon_stream_handle *)(uintptr_t)0x20;
    return 0;
}

static int stub_accept_calls;

static int stub_accept(void *ud, pigeon_stream_handle **out)
{
    (void)ud;
    if (stub_accept_calls++ == 0) {
        *out = (pigeon_stream_handle *)(uintptr_t)0x21;
        return 0;
    }
    return -1;
}

static int stub_send(void *ud, pigeon_stream_handle *h, const uint8_t *d, size_t n)
{
    (void)ud;
    (void)h;
    (void)d;
    (void)n;
    return 0;
}

static int stub_recv(void *ud, pigeon_stream_handle *h, uint8_t *b, size_t cap, size_t *got)
{
    (void)ud;
    (void)h;
    (void)b;
    (void)cap;
    (void)got;
    return -1;
}

static int abort_calls;
static uint64_t abort_code;

static void stub_abort(void *ud, uint64_t code)
{
    (void)ud;
    abort_calls++;
    abort_code = code;
}

static int check_session(void)
{
    CHECK(sodium_init() >= 0);
    uint8_t send_m[PIGEON_RECORD_KEY_LEN];
    uint8_t recv_m[PIGEON_RECORD_KEY_LEN];
    randombytes_buf(send_m, sizeof(send_m));
    randombytes_buf(recv_m, sizeof(recv_m));

    pigeon_transport tp;
    memset(&tp, 0, sizeof(tp));
    tp.open_stream = stub_open;
    tp.accept_stream = stub_accept;
    tp.send_on_stream = stub_send;
    tp.recv_on_stream = stub_recv;
    tp.abort = stub_abort;

    pigeon_session_masters_args args = {
        .role = PIGEON_RECORD_ROLE_INITIATOR,
        .send_master = send_m,
        .recv_master = recv_m,
        .transport = &tp,
        .primary = (pigeon_stream_handle *)(uintptr_t)0x10,
    };
    pigeon_session *s = NULL;
    CHECK(pigeon_session_new_from_masters(&args, &s) == PIGEON_OK);
    CHECK(!pigeon_session_aborted(s));
    CHECK(abort_calls == 0);

    pigeon_stream *st = NULL;
    CHECK(pigeon_session_open_stream(s, "chat", &st) == PIGEON_OK);
    uint8_t msg[8];
    int rv = pigeon_stream_recv(st, msg, sizeof(msg));
    CHECK(rv == PIGEON_ERR_RESET);
    CHECK(!pigeon_session_aborted(s));
    CHECK(abort_calls == 0);
    pigeon_stream_free(st);

    // A first frame whose transport read fails is discarded. The session
    // stays up and the abort hook is not called.
    pigeon_stream *in = (pigeon_stream *)(uintptr_t)1;
    rv = pigeon_session_accept_next_stream(s, &in);
    CHECK(rv == PIGEON_ERR);
    CHECK(in == NULL);
    CHECK(!pigeon_session_aborted(s));
    CHECK(abort_calls == 0);

    // The same -1 on the primary stream is reported as a lost session,
    // not as the section 14 abort.
    CHECK(pigeon_session_await_close(s) == PIGEON_ERR_SESSION_LOST);
    CHECK(!pigeon_session_aborted(s));
    CHECK(abort_calls == 0);

    pigeon_session_free(s);
    sodium_memzero(send_m, sizeof(send_m));
    sodium_memzero(recv_m, sizeof(recv_m));
    return 0;
}

int main(void)
{
    if (check_transport() != 0) return 1;
    if (check_session() != 0) return 1;
    printf("oversized frame: defect present (%d checks)\n", checks);
    return 0;
}
