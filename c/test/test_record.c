// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Tests for the v2 record layer and session object (🎯T73.3,
// docs/protocol-v2.md sections 7 and 11-14). Built from the
// amalgamation with -Ic/src so the tests can reach the internal record
// and session headers; see `make test-c-record`.
//
// Every session here comes from a real in-memory Noise handshake
// (pigeon_test_session_pair). The tests inspect the bytes the transport
// carries through a recording wrapper, and inject crafted frames
// through the raw transport to play the attacker.
//
//   ./test_record                 every test
//   ./test_record --concurrency   only the concurrent-sender tests (TSan)

#include "pigeon.h"
#include "loopback.h"
#include "record_internal.h"
#include "session_internal.h"

#include <pthread.h>
#include <sodium.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

// The fuzzing-only identity cipher (record.c) must never reach a build
// that these tests, or any SDK, compile.
#if defined(PIGEON_FUZZ_UNSAFE_ACCEPT_ANY_TAG) || defined(FUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION)
#error "the default build must not enable the fuzzing-only AEAD bypass"
#endif

static int tests_run = 0;
static int tests_passed = 0;
static const char *current_test = "";

#define TEST(name) do { tests_run++; current_test = (name); } while (0)
#define PASS() do { tests_passed++; printf("  %-66s OK\n", current_test); } while (0)
#define CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            printf("  %-66s FAIL: %s (line %d)\n", current_test, (msg), __LINE__); \
            return; \
        } \
    } while (0)

// --- A recording, locking transport around the library loopback ---
//
// Every vtable call takes the wrapper's lock (the loopback is not
// thread-safe) and every byte sent is appended to a capture log, which
// the tests search for plaintext.

// A blocking datagram inbox for the two-thread test: recv blocks until a
// datagram arrives or the connection aborts, and blocked readers are served
// in the order they started waiting (so which reader a datagram reaches is
// not left to the scheduler).
#define BD_MAX 64
#define BD_CAP 1400
typedef struct {
    pthread_mutex_t mu;
    pthread_cond_t  cv;
    uint8_t         q[BD_MAX][BD_CAP];
    size_t          lens[BD_MAX];
    size_t          head, count;
    unsigned        next_ticket, serving;
    bool            aborted;
} bd_inbox;

static void bd_init(bd_inbox *b)
{
    memset(b, 0, sizeof(*b));
    pthread_mutex_init(&b->mu, NULL);
    pthread_cond_init(&b->cv, NULL);
}

static void bd_destroy(bd_inbox *b)
{
    pthread_mutex_destroy(&b->mu);
    pthread_cond_destroy(&b->cv);
}

static void bd_abort(bd_inbox *b)
{
    pthread_mutex_lock(&b->mu);
    b->aborted = true;
    pthread_cond_broadcast(&b->cv);
    pthread_mutex_unlock(&b->mu);
}

static int bd_push(bd_inbox *b, const uint8_t *d, size_t n)
{
    int rv = -1;
    pthread_mutex_lock(&b->mu);
    if (!b->aborted && b->count < BD_MAX && n <= BD_CAP) {
        size_t slot = (b->head + b->count) % BD_MAX;
        memcpy(b->q[slot], d, n);
        b->lens[slot] = n;
        b->count++;
        rv = 0;
        pthread_cond_broadcast(&b->cv);
    }
    pthread_mutex_unlock(&b->mu);
    return rv;
}

static int bd_pop(bd_inbox *b, uint8_t *out, size_t cap, size_t *got)
{
    int rv = -1;
    pthread_mutex_lock(&b->mu);
    unsigned ticket = b->next_ticket++;
    while (!b->aborted && (b->count == 0 || ticket != b->serving)) {
        pthread_cond_wait(&b->cv, &b->mu);
    }
    if (!b->aborted) {
        size_t n = b->lens[b->head];
        if (n <= cap) {
            memcpy(out, b->q[b->head], n);
            *got = n;
            rv = 0;
        }
        b->head = (b->head + 1) % BD_MAX;
        b->count--;
        b->serving++;
        pthread_cond_broadcast(&b->cv);
    }
    pthread_mutex_unlock(&b->mu);
    return rv;
}

#define CAPTURE_MAX_FRAMES 512

typedef enum { CAP_STREAM, CAP_DATAGRAM } capture_kind;

typedef struct {
    capture_kind kind;
    pigeon_stream_handle *handle;
    size_t len;
    uint8_t *bytes;
} capture_frame;

typedef struct {
    pigeon_transport inner;
    pthread_mutex_t *mu; // shared by both ends of a pair
    capture_frame frames[CAPTURE_MAX_FRAMES];
    size_t frame_count;
    int opens;
    // When nonzero, recv_on_stream returns it instead of reading (for the
    // handle in override_handle, or any handle when that is NULL): the
    // transport's own failures, which the loopback cannot produce.
    int recv_override;
    pigeon_stream_handle *override_handle;
    // The abort hook: how many times the core called it, and with what.
    int aborts;
    uint64_t abort_code;
    // When set, datagrams go through blocking inboxes instead of the
    // loopback's: this side reads bd_in and writes bd_out.
    bd_inbox *bd_in, *bd_out;
    // The abort hook leaves a reader blocked in bd_in alone (a transport
    // whose abort does not interrupt a blocked read).
    bool bd_survive_abort;
} wrap;

static void capture(wrap *w, capture_kind kind, pigeon_stream_handle *h,
                    const uint8_t *data, size_t len)
{
    if (w->frame_count >= CAPTURE_MAX_FRAMES) return;
    capture_frame *f = &w->frames[w->frame_count++];
    f->kind = kind;
    f->handle = h;
    f->len = len;
    f->bytes = (uint8_t *)malloc(len > 0 ? len : 1);
    if (len > 0) memcpy(f->bytes, data, len);
}

static int w_open(void *ud, pigeon_stream_handle **out)
{
    wrap *w = ud;
    pthread_mutex_lock(w->mu);
    int rv = w->inner.open_stream(w->inner.userdata, out);
    if (rv == 0) w->opens++;
    pthread_mutex_unlock(w->mu);
    return rv;
}

static int w_accept(void *ud, pigeon_stream_handle **out)
{
    wrap *w = ud;
    pthread_mutex_lock(w->mu);
    int rv = w->inner.accept_stream(w->inner.userdata, out);
    pthread_mutex_unlock(w->mu);
    return rv;
}

static int w_send(void *ud, pigeon_stream_handle *h, const uint8_t *d, size_t n)
{
    wrap *w = ud;
    pthread_mutex_lock(w->mu);
    int rv = w->inner.send_on_stream(w->inner.userdata, h, d, n);
    if (rv == 0) capture(w, CAP_STREAM, h, d, n);
    pthread_mutex_unlock(w->mu);
    return rv;
}

static int w_recv(void *ud, pigeon_stream_handle *h, uint8_t *b, size_t cap, size_t *got)
{
    wrap *w = ud;
    pthread_mutex_lock(w->mu);
    int rv;
    if (w->recv_override != 0 && (!w->override_handle || w->override_handle == h)) {
        rv = w->recv_override;
    } else {
        rv = w->inner.recv_on_stream(w->inner.userdata, h, b, cap, got);
    }
    pthread_mutex_unlock(w->mu);
    return rv;
}

static int w_close(void *ud, pigeon_stream_handle *h)
{
    wrap *w = ud;
    pthread_mutex_lock(w->mu);
    int rv = w->inner.close_stream(w->inner.userdata, h);
    pthread_mutex_unlock(w->mu);
    return rv;
}

static int w_reset(void *ud, pigeon_stream_handle *h)
{
    wrap *w = ud;
    pthread_mutex_lock(w->mu);
    int rv = w->inner.reset_stream(w->inner.userdata, h);
    pthread_mutex_unlock(w->mu);
    return rv;
}

static int w_send_dg(void *ud, const uint8_t *d, size_t n)
{
    wrap *w = ud;
    if (w->bd_out) return bd_push(w->bd_out, d, n);
    pthread_mutex_lock(w->mu);
    int rv = w->inner.send_datagram(w->inner.userdata, d, n);
    if (rv == 0) capture(w, CAP_DATAGRAM, NULL, d, n);
    pthread_mutex_unlock(w->mu);
    return rv;
}

static int w_recv_dg(void *ud, uint8_t *b, size_t cap, size_t *got)
{
    wrap *w = ud;
    if (w->bd_in) return bd_pop(w->bd_in, b, cap, got);
    pthread_mutex_lock(w->mu);
    int rv = w->inner.recv_datagram(w->inner.userdata, b, cap, got);
    pthread_mutex_unlock(w->mu);
    return rv;
}

static void w_abort(void *ud, uint64_t code)
{
    wrap *w = ud;
    pthread_mutex_lock(w->mu);
    w->aborts++;
    w->abort_code = code;
    w->inner.abort(w->inner.userdata, code);
    pthread_mutex_unlock(w->mu);
    if (w->bd_survive_abort) return;
    if (w->bd_in) bd_abort(w->bd_in); // a reader blocked in the transport fails
    if (w->bd_out) bd_abort(w->bd_out);
}

static void w_discard(void *ud)
{
    wrap *w = ud;
    pthread_mutex_lock(w->mu);
    w->inner.discard_datagrams(w->inner.userdata);
    pthread_mutex_unlock(w->mu);
}

// A connected pair: initiator side `a`, responder side `b`.
typedef struct {
    pigeon_loopback_endpoint *ea, *eb;
    pthread_mutex_t mu;
    wrap wa, wb;
    pigeon_transport ta, tb; // the wrapped vtables the sessions use
    pigeon_session *sa, *sb;
} fixture;

static void wrap_init(wrap *w, pthread_mutex_t *mu, pigeon_loopback_endpoint *e,
                      pigeon_transport *out)
{
    memset(w, 0, sizeof(*w));
    w->mu = mu;
    pigeon_loopback_fill_transport(&w->inner, e);
    memset(out, 0, sizeof(*out));
    out->userdata = w;
    out->open_stream = w_open;
    out->accept_stream = w_accept;
    out->send_on_stream = w_send;
    out->recv_on_stream = w_recv;
    out->close_stream = w_close;
    out->reset_stream = w_reset;
    out->send_datagram = w_send_dg;
    out->recv_datagram = w_recv_dg;
    out->abort = w_abort;
    out->discard_datagrams = w_discard;
}

static const pigeon_dgchannel_def k_dgs[] = { { "ping", 1 }, { "metric", 2 } };
#define K_DG_COUNT (sizeof(k_dgs) / sizeof(k_dgs[0]))

// Transports only, no sessions.
static void fixture_transports(fixture *f)
{
    memset(f, 0, sizeof(*f));
    pthread_mutex_init(&f->mu, NULL);
    f->ea = pigeon_loopback_new();
    f->eb = pigeon_loopback_new();
    pigeon_loopback_pair(f->ea, f->eb);
    wrap_init(&f->wa, &f->mu, f->ea, &f->ta);
    wrap_init(&f->wb, &f->mu, f->eb, &f->tb);
}

static int fixture_init(fixture *f)
{
    fixture_transports(f);
    pigeon_test_session_pair_args args = {
        .initiator = &f->ta,
        .responder = &f->tb,
        .datagrams = k_dgs,
        .datagram_count = K_DG_COUNT,
    };
    return pigeon_test_session_pair(&args, &f->sa, &f->sb);
}

static void fixture_free(fixture *f)
{
    pigeon_session_free(f->sa);
    pigeon_session_free(f->sb);
    for (size_t i = 0; i < f->wa.frame_count; i++) free(f->wa.frames[i].bytes);
    for (size_t i = 0; i < f->wb.frame_count; i++) free(f->wb.frames[i].bytes);
    pigeon_loopback_free(f->ea);
    pigeon_loopback_free(f->eb);
    pthread_mutex_destroy(&f->mu);
}

static bool contains(const uint8_t *hay, size_t hay_len, const void *needle, size_t n)
{
    if (n == 0 || n > hay_len) return false;
    for (size_t i = 0; i + n <= hay_len; i++) {
        if (memcmp(hay + i, needle, n) == 0) return true;
    }
    return false;
}

static bool wire_contains(const wrap *w, const void *needle, size_t n)
{
    for (size_t i = 0; i < w->frame_count; i++) {
        if (contains(w->frames[i].bytes, w->frames[i].len, needle, n)) return true;
    }
    return false;
}

// The last frame `w` sent on `h`.
static const capture_frame *last_frame_on(const wrap *w, pigeon_stream_handle *h)
{
    for (size_t i = w->frame_count; i-- > 0;) {
        if (w->frames[i].kind == CAP_STREAM && w->frames[i].handle == h) return &w->frames[i];
    }
    return NULL;
}

static const capture_frame *first_frame_on(const wrap *w, pigeon_stream_handle *h)
{
    for (size_t i = 0; i < w->frame_count; i++) {
        if (w->frames[i].kind == CAP_STREAM && w->frames[i].handle == h) return &w->frames[i];
    }
    return NULL;
}

// Opens `name` on the initiator and accepts it on the responder.
static int open_pair(fixture *f, const char *name, pigeon_stream **a, pigeon_stream **b)
{
    if (pigeon_session_open_stream(f->sa, name, a) != PIGEON_OK) return -1;
    return pigeon_session_accept_incoming_stream(f->sb, name, b);
}

// Injects raw bytes on a fresh transport stream from the initiator side.
static pigeon_stream_handle *inject_stream(fixture *f, const uint8_t *frame, size_t len)
{
    pigeon_stream_handle *h = NULL;
    if (f->wa.inner.open_stream(f->wa.inner.userdata, &h) != 0) return NULL;
    if (f->wa.inner.send_on_stream(f->wa.inner.userdata, h, frame, len) != 0) return NULL;
    return h;
}

// --- Record layer units ---

static void test_kdf_matches_rfc5869(void)
{
    TEST("KDF is HKDF-SHA256 with empty salt (independent libsodium oracle)");
    uint8_t ikm[32], info[25], got[32], want[32], prk[32];
    randombytes_buf(ikm, sizeof(ikm));
    randombytes_buf(info, sizeof(info));
    CHECK(pigeon_record_kdf(ikm, info, sizeof(info), got) == PIGEON_RECORD_OK, "kdf");
    crypto_kdf_hkdf_sha256_extract(prk, NULL, 0, ikm, sizeof(ikm));
    crypto_kdf_hkdf_sha256_expand(want, sizeof(want), (const char *)info, sizeof(info), prk);
    CHECK(memcmp(got, want, sizeof(got)) == 0, "KDF differs from libsodium HKDF");

    // Stream keys: info = "pigeon/v2/stream" || O || LE64(N), 25 bytes.
    uint8_t send_m[32], recv_m[32];
    randombytes_buf(send_m, 32);
    randombytes_buf(recv_m, 32);
    pigeon_record_cipher s, r;
    CHECK(pigeon_record_stream_ciphers(send_m, recv_m, PIGEON_RECORD_ROLE_RESPONDER,
                                       0x0102030405060708ULL, &s, &r) == PIGEON_RECORD_OK,
          "stream ciphers");
    uint8_t sinfo[25];
    memcpy(sinfo, "pigeon/v2/stream", 16);
    sinfo[16] = 0x02;
    const uint8_t le[8] = { 0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01 };
    memcpy(sinfo + 17, le, 8);
    crypto_kdf_hkdf_sha256_extract(prk, NULL, 0, send_m, 32);
    crypto_kdf_hkdf_sha256_expand(want, 32, (const char *)sinfo, sizeof(sinfo), prk);
    CHECK(memcmp(s.key, want, 32) == 0, "send stream key layout");
    crypto_kdf_hkdf_sha256_extract(prk, NULL, 0, recv_m, 32);
    crypto_kdf_hkdf_sha256_expand(want, 32, (const char *)sinfo, sizeof(sinfo), prk);
    CHECK(memcmp(r.key, want, 32) == 0, "recv stream key layout");
    CHECK(s.counter == 0 && r.counter == 0, "counters start at 0");

    // Datagram key: info = "pigeon/v2/datagram".
    CHECK(pigeon_record_datagram_key(send_m, got) == PIGEON_RECORD_OK, "dg key");
    crypto_kdf_hkdf_sha256_extract(prk, NULL, 0, send_m, 32);
    crypto_kdf_hkdf_sha256_expand(want, 32, "pigeon/v2/datagram", 18, prk);
    CHECK(memcmp(got, want, 32) == 0, "datagram key layout");
    PASS();
}

static void test_record_format_and_aad(void)
{
    TEST("record = type || ChaChaPoly(key, 0^4||LE64(n), ad = type, p)");
    pigeon_record_cipher c, d;
    randombytes_buf(c.key, 32);
    c.counter = 5;
    d = c;
    const uint8_t msg[] = "abc";
    uint8_t rec[64];
    size_t n = 0;
    CHECK(pigeon_record_seal(&c, PIGEON_RECORD_TYPE_DATA, msg, 3, rec, sizeof(rec), &n) == 0, "seal");
    CHECK(n == 1 + 3 + 16 && rec[0] == 0x01 && c.counter == 6, "layout / counter");

    // Independent decryption with libsodium: nonce 0^4 || LE64(5), ad = type byte.
    uint8_t nonce[12] = {0};
    nonce[4] = 5;
    uint8_t out[8];
    unsigned long long m = 0;
    CHECK(crypto_aead_chacha20poly1305_ietf_decrypt(out, &m, NULL, rec + 1, n - 1, rec, 1,
                                                    nonce, d.key) == 0 && m == 3 &&
          memcmp(out, msg, 3) == 0, "libsodium oracle opens the record");

    // The type is authenticated: flipping data to close fails the tag.
    uint8_t type = 0;
    size_t pl = 0;
    rec[0] = PIGEON_RECORD_TYPE_CLOSE;
    pigeon_record_cipher e = d;
    CHECK(pigeon_record_open(&e, rec, n, &type, out, sizeof(out), &pl) == PIGEON_RECORD_ERR_AUTH,
          "retyped record must fail authentication");
    CHECK(e.counter == 5, "failed open must not advance the counter");
    rec[0] = 0x03;
    CHECK(pigeon_record_open(&e, rec, n, &type, out, sizeof(out), &pl) == PIGEON_RECORD_ERR_PROTOCOL,
          "unknown type is a protocol error");
    PASS();
}

// The default amalgamation really encrypts and verifies tags: the
// fuzzing build's identity cipher (PIGEON_FUZZ_UNSAFE_ACCEPT_ANY_TAG)
// would leave the plaintext on the wire and accept a zero tag.
static void test_tags_are_verified(void)
{
    TEST("record: tags are verified (fuzzing-only AEAD bypass compiled out)");
    pigeon_record_cipher c, d;
    randombytes_buf(c.key, 32);
    c.counter = 0;
    d = c;
    const uint8_t msg[] = "plaintext!";
    uint8_t rec[64];
    size_t n = 0;
    CHECK(pigeon_record_seal(&c, PIGEON_RECORD_TYPE_DATA, msg, 10, rec, sizeof(rec), &n) == 0, "seal");
    CHECK(memcmp(rec + 1, msg, 10) != 0, "sealed bytes must not be the plaintext");
    uint8_t forged[1 + 10 + 16] = {PIGEON_RECORD_TYPE_DATA};
    memcpy(forged + 1, msg, 10); // identity "ciphertext" with an all-zero tag
    uint8_t type = 0, out[16];
    size_t pl = 0;
    CHECK(pigeon_record_open(&d, forged, sizeof(forged), &type, out, sizeof(out), &pl) ==
              PIGEON_RECORD_ERR_AUTH, "a zero tag must fail");

    uint8_t key[32];
    randombytes_buf(key, sizeof(key));
    uint8_t dg[8 + 16 + 1 + 16] = {0}; // q = 0, header + 1 byte, zero tag
    pigeon_record_window w;
    pigeon_record_window_init(&w, PIGEON_RECORD_DATAGRAM_WINDOW);
    pigeon_record_datagram_header h;
    size_t cl = 0;
    CHECK(pigeon_record_datagram_open(key, &w, dg, sizeof(dg), &h, out, sizeof(out), &cl) ==
              PIGEON_RECORD_ERR_AUTH, "a zero datagram tag must fail");
    PASS();
}

static void test_record_forgery_does_not_disturb_next(void)
{
    TEST("record: a forged record at the expected counter leaves state alone");
    pigeon_record_cipher tx, rx;
    randombytes_buf(tx.key, 32);
    tx.counter = 0;
    rx = tx;
    uint8_t rec[64], forged[64], out[64];
    size_t n = 0, pl = 0;
    uint8_t type = 0;
    CHECK(pigeon_record_seal(&tx, PIGEON_RECORD_TYPE_DATA, (const uint8_t *)"genuine", 7,
                             rec, sizeof(rec), &n) == 0, "seal");
    memcpy(forged, rec, n);
    forged[3] ^= 0x40;
    CHECK(pigeon_record_open(&rx, forged, n, &type, out, sizeof(out), &pl) == PIGEON_RECORD_ERR_AUTH,
          "forgery must fail");
    CHECK(rx.counter == 0, "counter unchanged");
    CHECK(pigeon_record_open(&rx, rec, n, &type, out, sizeof(out), &pl) == PIGEON_RECORD_OK &&
          pl == 7 && memcmp(out, "genuine", 7) == 0, "the genuine record still opens");
    PASS();
}

static void test_record_counter_exhaustion(void)
{
    TEST("record: counter 2^64-1 is never used to seal or open");
    pigeon_record_cipher c;
    randombytes_buf(c.key, 32);
    c.counter = UINT64_MAX - 1;
    uint8_t rec[32];
    size_t n = 0;
    CHECK(pigeon_record_seal(&c, PIGEON_RECORD_TYPE_DATA, NULL, 0, rec, sizeof(rec), &n) == 0,
          "counter 2^64-2 is usable");
    CHECK(c.counter == UINT64_MAX, "advanced");
    CHECK(pigeon_record_seal(&c, PIGEON_RECORD_TYPE_DATA, NULL, 0, rec, sizeof(rec), &n) ==
          PIGEON_RECORD_ERR_EXHAUSTED, "counter 2^64-1 must refuse");
    uint8_t type = 0;
    size_t pl = 0;
    CHECK(pigeon_record_open(&c, rec, n, &type, NULL, 0, &pl) == PIGEON_RECORD_ERR_EXHAUSTED,
          "receiver refuses a record needing counter 2^64-1");
    PASS();
}

// A naive model of the section 12.4 window: the set of accepted numbers.
#define MODEL_MAX 4096
typedef struct { uint64_t seen[MODEL_MAX]; size_t n; uint64_t top; } window_model;

static bool model_accepts(const window_model *m, uint64_t q, unsigned size)
{
    if (q == UINT64_MAX) return false;
    if (q > m->top) return true;
    if (m->top - q >= size) return false;
    for (size_t i = 0; i < m->n; i++) if (m->seen[i] == q) return false;
    return true;
}

static void model_commit(window_model *m, uint64_t q)
{
    if (m->n < MODEL_MAX) m->seen[m->n++] = q;
    if (q > m->top) m->top = q;
}

static void test_window_cases(void)
{
    TEST("window: in-order, reordered, duplicate, too-old, 2^64-1");
    pigeon_record_window w;
    pigeon_record_window_init(&w, PIGEON_RECORD_DATAGRAM_WINDOW);
    CHECK(pigeon_record_window_commit(&w, 0), "initial state accepts 0 once");
    CHECK(!pigeon_record_window_check(&w, 0), "0 again is a duplicate");
    for (uint64_t q = 1; q <= 10; q++) CHECK(pigeon_record_window_commit(&w, q), "in order");
    CHECK(pigeon_record_window_commit(&w, 20), "jump ahead");
    CHECK(pigeon_record_window_commit(&w, 15), "reordered within the window");
    CHECK(!pigeon_record_window_commit(&w, 15), "duplicate of a reordered one");
    CHECK(!pigeon_record_window_commit(&w, 10), "duplicate of an in-order one");
    CHECK(pigeon_record_window_commit(&w, 20 + 63), "edge of the window");
    CHECK(!pigeon_record_window_check(&w, 20), "20 is 63 behind and already seen");
    CHECK(!pigeon_record_window_check(&w, 19), "19 is 64 behind: too old");
    PASS();
}

static void test_window_edges(void)
{
    TEST("window: exact 64-entry boundary and 2^64-1");
    pigeon_record_window w;
    pigeon_record_window_init(&w, PIGEON_RECORD_DATAGRAM_WINDOW);
    CHECK(pigeon_record_window_commit(&w, 100), "100");
    CHECK(pigeon_record_window_check(&w, 100 - 63), "63 behind is inside");
    CHECK(!pigeon_record_window_check(&w, 100 - 64), "64 behind is too old");
    CHECK(pigeon_record_window_commit(&w, 100 + 64), "shift by exactly 64 clears");
    CHECK(!pigeon_record_window_check(&w, 100), "100 is now too old");
    CHECK(!pigeon_record_window_check(&w, UINT64_MAX), "2^64-1 is always rejected");
    CHECK(!pigeon_record_window_commit(&w, UINT64_MAX), "and cannot be committed");
    CHECK(pigeon_record_window_commit(&w, UINT64_MAX - 1), "2^64-2 is acceptable");
    CHECK(!pigeon_record_window_check(&w, UINT64_MAX - 1), "once");
    PASS();
}

static void test_window_matches_model(void)
{
    TEST("window: 64 and 1024 windows match a naive model on random input");
    const unsigned sizes[] = { PIGEON_RECORD_DATAGRAM_WINDOW, PIGEON_RECORD_STREAM_NUMBER_WINDOW };
    static window_model m;
    for (size_t si = 0; si < 2; si++) {
        unsigned size = sizes[si];
        for (int round = 0; round < 20; round++) {
            pigeon_record_window w;
            pigeon_record_window_init(&w, size);
            memset(&m, 0, sizeof(m));
            uint64_t base = 0;
            for (int i = 0; i < 3000; i++) {
                uint32_t r = randombytes_uniform(100);
                uint64_t q;
                if (r < 60) q = base + randombytes_uniform(size / 4 + 1);   // near the front
                else if (r < 85) {                                           // behind
                    uint64_t back = randombytes_uniform(size * 2);
                    q = back > m.top ? 0 : m.top - back;
                }
                else q = base + randombytes_uniform(size * 3);              // jumps
                bool want = model_accepts(&m, q, size);
                bool got = pigeon_record_window_check(&w, q);
                CHECK(got == want, "check disagrees with the model");
                if (want) {
                    CHECK(pigeon_record_window_commit(&w, q), "commit");
                    model_commit(&m, q);
                }
                if (m.top > base + size) base = m.top - size / 8;
            }
        }
    }
    PASS();
}

static void test_names(void)
{
    TEST("names: 1..64 bytes of UTF-8; reserved names need the 0x00 prefix");
    CHECK(pigeon_record_app_name_valid((const uint8_t *)"chat", 4), "ascii");
    CHECK(pigeon_record_app_name_valid((const uint8_t *)"\xc3\xa9t\xc3\xa9", 5), "utf-8");
    CHECK(!pigeon_record_app_name_valid((const uint8_t *)"", 0), "empty");
    uint8_t long_name[65];
    memset(long_name, 'a', sizeof(long_name));
    CHECK(pigeon_record_app_name_valid(long_name, 64), "64 bytes");
    CHECK(!pigeon_record_app_name_valid(long_name, 65), "65 bytes");
    CHECK(!pigeon_record_app_name_valid((const uint8_t *)"\xc0\x80", 2), "overlong NUL");
    CHECK(!pigeon_record_app_name_valid((const uint8_t *)"\xed\xa0\x80", 3), "surrogate");
    CHECK(!pigeon_record_app_name_valid((const uint8_t *)"a\x00" "b", 3), "embedded 0x00");
    CHECK(!pigeon_record_app_name_valid((const uint8_t *)"\xff", 1), "invalid byte");
    CHECK(pigeon_record_reserved_name((const uint8_t *)"\x00pigeon.goaway", 14), "goaway");
    CHECK(!pigeon_record_reserved_name((const uint8_t *)"\x00pigeon.other", 13), "unknown reserved");
    CHECK(!pigeon_record_reserved_name((const uint8_t *)"pigeon.goaway", 13), "needs the prefix");
    PASS();
}

// --- Sessions ---

static void test_session_requires_finished_handshake(void)
{
    TEST("session: built only from a finished handshake, once per result");
    fixture f;
    fixture_transports(&f);
    pigeon_session *s = NULL;
    pigeon_session_args none = { .handshake = NULL, .transport = &f.ta };
    CHECK(pigeon_session_new(&none, &s) == PIGEON_ERR && s == NULL, "NULL handshake");

    // Run a real handshake by hand, then try to build two sessions from
    // one result.
    pigeon_keypair ik, rk;
    pigeon_generate_keypair(&ik);
    pigeon_generate_keypair(&rk);
    uint8_t psk[32];
    randombytes_buf(psk, 32);
    pigeon_noise_handshake *ih = NULL, *rh = NULL;
    const uint8_t prologue[] = "test";
    CHECK(pigeon_noise_initiator_new(&ih, ik.private_key, rk.public_key, prologue, 4) == 0, "ini");
    CHECK(pigeon_noise_responder_new(&rh, rk.private_key, prologue, 4) == 0, "res");
    uint8_t m1[128], m2[64], pl[8];
    size_t n1 = 0, n2 = 0, pn = 0;
    CHECK(pigeon_noise_write_message1(ih, NULL, 0, m1, sizeof(m1), &n1) == 0, "m1");
    CHECK(pigeon_noise_read_message1(rh, m1, n1, pl, sizeof(pl), &pn) == 0, "r1");
    CHECK(pigeon_noise_write_message2(rh, psk, NULL, 0, m2, sizeof(m2), &n2) == 0, "m2");
    CHECK(pigeon_noise_read_message2(ih, psk, m2, n2, pl, sizeof(pl), &pn) == 0, "r2");
    pigeon_noise_result *ir = NULL, *rr = NULL;
    CHECK(pigeon_noise_handshake_finish(ih, &ir) == 0, "fin i");
    CHECK(pigeon_noise_handshake_finish(rh, &rr) == 0, "fin r");

    pigeon_stream_handle *ip = NULL, *rp = NULL;
    f.ta.open_stream(f.ta.userdata, &ip);
    f.tb.accept_stream(f.tb.userdata, &rp);
    pigeon_session_args ia = { .handshake = ir, .transport = &f.ta, .primary = ip };
    pigeon_session_args ra = { .handshake = rr, .transport = &f.tb, .primary = rp };
    CHECK(pigeon_session_new(&ia, &f.sa) == PIGEON_OK, "initiator session");
    pigeon_session *again = NULL;
    CHECK(pigeon_session_new(&ia, &again) == PIGEON_ERR && again == NULL,
          "a result must not build a second session");
    CHECK(pigeon_session_new(&ra, &f.sb) == PIGEON_OK, "responder session");
    CHECK(f.sa->role == PIGEON_RECORD_ROLE_INITIATOR && f.sb->role == PIGEON_RECORD_ROLE_RESPONDER,
          "the role comes from the handshake");

    pigeon_noise_handshake_free(ih);
    pigeon_noise_handshake_free(rh);
    pigeon_noise_result_free(ir);
    pigeon_noise_result_free(rr);
    fixture_free(&f);
    PASS();
}

static void test_key_confirmation(void)
{
    TEST("session: responder needs a verified confirm record (17 bytes)");
    fixture f;
    CHECK(fixture_init(&f) == 0, "handshake");
    // The initiator's first record on the primary is 0x01 || tag.
    const capture_frame *confirm = NULL;
    for (size_t i = 0; i < f.wa.frame_count; i++) {
        if (f.wa.frames[i].handle == f.sa->primary) confirm = &f.wa.frames[i];
    }
    CHECK(confirm && confirm->len == 17 && confirm->bytes[0] == 0x01, "confirm layout");
    fixture_free(&f);
    PASS();
}

static int g_flip_confirm = 0;
static int flip_recv(void *ud, pigeon_stream_handle *h, uint8_t *b, size_t cap, size_t *got)
{
    int rv = w_recv(ud, h, b, cap, got);
    if (rv == 0 && *got == 17 && g_flip_confirm) b[5] ^= 0x01;
    return rv;
}

static void test_key_confirmation_tampered(void)
{
    TEST("session: a tampered confirm record yields no responder session");
    fixture f;
    fixture_transports(&f);
    f.tb.recv_on_stream = flip_recv;
    g_flip_confirm = 1;
    pigeon_test_session_pair_args args = { .initiator = &f.ta, .responder = &f.tb };
    int rv = pigeon_test_session_pair(&args, &f.sa, &f.sb);
    g_flip_confirm = 0;
    CHECK(rv != 0 && f.sa == NULL && f.sb == NULL, "pair must fail");
    fixture_free(&f);
    PASS();
}

static void test_same_name_unrelated_keystreams(void)
{
    TEST("streams: two streams with one name have unrelated keystreams");
    fixture f;
    CHECK(fixture_init(&f) == 0, "handshake");
    pigeon_stream *a1, *b1, *a2, *b2;
    CHECK(open_pair(&f, "chat", &a1, &b1) == 0, "first chat");
    CHECK(open_pair(&f, "chat", &a2, &b2) == 0, "second chat");
    CHECK(a1->number == 1 && a2->number == 2, "opener-assigned numbers 1 and 2");

    uint8_t zeros[64] = {0};
    CHECK(pigeon_stream_send(a1, zeros, sizeof(zeros)) == 0, "send 1");
    CHECK(pigeon_stream_send(a2, zeros, sizeof(zeros)) == 0, "send 2");
    const capture_frame *r1 = last_frame_on(&f.wa, a1->handle);
    const capture_frame *r2 = last_frame_on(&f.wa, a2->handle);
    CHECK(r1 && r2 && r1->len == r2->len, "captured both records");
    // Same plaintext, same counter (1), same name: the ciphertexts are
    // the keystreams, and they must differ.
    CHECK(memcmp(r1->bytes + 1, r2->bytes + 1, sizeof(zeros)) != 0, "keystreams must differ");
    // So must the open records, which carry the same name.
    const capture_frame *o1 = first_frame_on(&f.wa, a1->handle);
    const capture_frame *o2 = first_frame_on(&f.wa, a2->handle);
    CHECK(memcmp(o1->bytes + 9, o2->bytes + 9, o1->len - 9) != 0, "open records differ");

    uint8_t buf[128];
    CHECK(pigeon_stream_recv(b1, buf, sizeof(buf)) == 64, "recv 1");
    CHECK(pigeon_stream_recv(b2, buf, sizeof(buf)) == 64, "recv 2");
    pigeon_stream_free(a1); pigeon_stream_free(b1);
    pigeon_stream_free(a2); pigeon_stream_free(b2);
    fixture_free(&f);
    PASS();
}

static void test_open_frame_layout_and_no_plaintext(void)
{
    TEST("streams: first frame is LE64(N)||0x01||ct||tag; no name on the wire");
    fixture f;
    CHECK(fixture_init(&f) == 0, "handshake");
    const char *name = "very-secret-stream-name";
    const char *msg = "a very secret message body";
    pigeon_stream *a, *b;
    CHECK(open_pair(&f, name, &a, &b) == 0, "open");
    const capture_frame *open = first_frame_on(&f.wa, a->handle);
    CHECK(open->len == 26 + strlen(name), "26 + L bytes");
    CHECK(pigeon_record_get_le64(open->bytes) == 1 && open->bytes[8] == 0x01, "N=1, data type");

    CHECK(pigeon_stream_send(a, (const uint8_t *)msg, strlen(msg)) == 0, "send a");
    CHECK(pigeon_stream_send(b, (const uint8_t *)msg, strlen(msg)) == 0, "send b");
    pigeon_datagram d;
    CHECK(pigeon_session_get_datagram(f.sa, "ping", &d) == 0, "dg");
    CHECK(pigeon_datagram_send(&d, (const uint8_t *)msg, strlen(msg)) == 0, "dg send");
    CHECK(pigeon_stream_close_write(a) == 0, "close");

    CHECK(!wire_contains(&f.wa, name, strlen(name)), "stream name visible on the wire");
    CHECK(!wire_contains(&f.wa, msg, strlen(msg)), "message visible (initiator)");
    CHECK(!wire_contains(&f.wb, msg, strlen(msg)), "message visible (responder)");
    CHECK(!wire_contains(&f.wa, "ping", 4), "datagram channel name visible");

    // Every frame after the handshake is a record (or a first frame),
    // and every datagram is LE64(q) || ct || tag of the right length.
    for (size_t i = 0; i < f.wa.frame_count; i++) {
        const capture_frame *fr = &f.wa.frames[i];
        if (fr->kind == CAP_DATAGRAM) {
            CHECK(fr->len == 8 + 16 + strlen(msg) + 16, "datagram length");
            continue;
        }
        if (fr->handle == f.sa->primary) continue; // message 1, then records
        if (fr == first_frame_on(&f.wa, fr->handle)) continue;
        CHECK(fr->bytes[0] == 0x01 || fr->bytes[0] == 0x02, "record type byte");
    }
    pigeon_stream_free(a);
    pigeon_stream_free(b);
    fixture_free(&f);
    PASS();
}

static void test_seen_stream_number_rejected(void)
{
    TEST("streams: a replayed first frame (seen number) aborts the session");
    fixture f;
    CHECK(fixture_init(&f) == 0, "handshake");
    pigeon_stream *a, *b;
    CHECK(open_pair(&f, "chat", &a, &b) == 0, "open");
    const capture_frame *open = first_frame_on(&f.wa, a->handle);
    uint8_t copy[PIGEON_RECORD_OPEN_FRAME_MAX];
    size_t n = open->len;
    memcpy(copy, open->bytes, n);
    CHECK(inject_stream(&f, copy, n) != NULL, "inject replay");
    pigeon_stream *again = NULL;
    CHECK(pigeon_session_accept_incoming_stream(f.sb, "chat", &again) == PIGEON_ERR_PROTOCOL,
          "replayed number must be rejected");
    CHECK(again == NULL && pigeon_session_aborted(f.sb), "session aborted");
    CHECK(sodium_is_zero(f.sb->recv_master, 32) && sodium_is_zero(f.sb->send_master, 32),
          "abort wipes the masters");
    uint8_t buf[8];
    CHECK(pigeon_stream_recv(b, buf, sizeof(buf)) == PIGEON_ERR_ABORTED, "streams refuse");
    pigeon_stream_free(a);
    pigeon_stream_free(b);
    fixture_free(&f);
    PASS();
}

static void test_bad_stream_numbers(void)
{
    TEST("streams: number 0, 2^64-1 and too-old numbers abort the session");
    const uint64_t bad[] = { 0, UINT64_MAX };
    for (size_t i = 0; i < 2; i++) {
        fixture f;
        CHECK(fixture_init(&f) == 0, "handshake");
        uint8_t frame[27] = {0};
        pigeon_record_put_le64(frame, bad[i]);
        frame[8] = 0x01;
        CHECK(inject_stream(&f, frame, sizeof(frame)) != NULL, "inject");
        pigeon_stream *st = NULL;
        CHECK(pigeon_session_accept_incoming_stream(f.sb, "x", &st) == PIGEON_ERR_PROTOCOL,
              "must be a protocol error");
        CHECK(pigeon_session_aborted(f.sb), "aborted");
        fixture_free(&f);
    }

    // Too old: the peer's numbers reached 1100; 1100 - 1024 = 76 is out.
    fixture f;
    CHECK(fixture_init(&f) == 0, "handshake");
    f.sa->next_stream_number = 1100;
    pigeon_stream *a, *b;
    CHECK(open_pair(&f, "late", &a, &b) == 0, "open 1100");
    f.sa->next_stream_number = 1100 - 1024;
    pigeon_stream *old = NULL;
    CHECK(pigeon_session_open_stream(f.sa, "old", &old) == 0, "open 76");
    pigeon_stream *got = NULL;
    CHECK(pigeon_session_accept_incoming_stream(f.sb, "old", &got) == PIGEON_ERR_PROTOCOL,
          "a number 1024 behind is treated as seen");
    pigeon_stream_free(a); pigeon_stream_free(b); pigeon_stream_free(old);
    fixture_free(&f);
    PASS();
}

static void test_forged_open_record(void)
{
    TEST("streams: a forged open record aborts and does not mark the number");
    fixture f;
    CHECK(fixture_init(&f) == 0, "handshake");
    pigeon_stream *a = NULL;
    CHECK(pigeon_session_open_stream(f.sa, "chat", &a) == 0, "open");
    // Tamper with the open record in flight: replace the stream's frame
    // with a copy whose ciphertext has a flipped bit.
    const capture_frame *open = first_frame_on(&f.wa, a->handle);
    uint8_t forged[PIGEON_RECORD_OPEN_FRAME_MAX];
    memcpy(forged, open->bytes, open->len);
    forged[12] ^= 0x01;
    pigeon_record_put_le64(forged, 7);
    CHECK(inject_stream(&f, forged, open->len) != NULL, "inject");
    pigeon_stream *b = NULL;
    // The genuine stream 1 is accepted first; then the forgery aborts.
    CHECK(pigeon_session_accept_incoming_stream(f.sb, "chat", &b) == 0, "genuine");
    pigeon_stream *x = NULL;
    CHECK(pigeon_session_accept_incoming_stream(f.sb, "chat", &x) == PIGEON_ERR_AUTH,
          "forgery is an authentication failure");
    CHECK(pigeon_record_window_check(&f.sb->seen, 7), "number 7 was not marked seen");
    pigeon_stream_free(a);
    pigeon_stream_free(b);
    fixture_free(&f);
    PASS();
}

static void test_close_truncation_reset(void)
{
    TEST("streams: close record = EOF; bare FIN = truncation; RESET = reset");
    fixture f;
    CHECK(fixture_init(&f) == 0, "handshake");
    pigeon_stream *a1, *b1, *a2, *b2, *a3, *b3;
    CHECK(open_pair(&f, "clean", &a1, &b1) == 0, "open clean");
    CHECK(open_pair(&f, "trunc", &a2, &b2) == 0, "open trunc");
    CHECK(open_pair(&f, "reset", &a3, &b3) == 0, "open reset");
    uint8_t buf[16];

    CHECK(pigeon_stream_send(a1, (const uint8_t *)"m", 1) == 0, "send");
    CHECK(pigeon_stream_close_write(a1) == 0, "close_write");
    const capture_frame *close = last_frame_on(&f.wa, a1->handle);
    CHECK(close->len == 17 && close->bytes[0] == 0x02, "close record layout");
    CHECK(pigeon_stream_recv(b1, buf, sizeof(buf)) == 1, "data first");
    CHECK(pigeon_stream_recv(b1, buf, sizeof(buf)) == PIGEON_ERR_EOF, "clean EOF");
    CHECK(pigeon_stream_recv(b1, buf, sizeof(buf)) == PIGEON_ERR_EOF, "EOF stays EOF");
    // The other direction stays open after a half-close.
    CHECK(pigeon_stream_send(b1, (const uint8_t *)"r", 1) == 0, "reply after peer close");
    CHECK(pigeon_stream_recv(a1, buf, sizeof(buf)) == 1, "reply received");

    // FIN without a close record: the attacker (or a crash) ends the
    // stream at a record boundary.
    CHECK(pigeon_stream_send(a2, (const uint8_t *)"m", 1) == 0, "send");
    CHECK(f.wa.inner.close_stream(f.wa.inner.userdata, a2->handle) == 0, "bare FIN");
    CHECK(pigeon_stream_recv(b2, buf, sizeof(buf)) == 1, "data first");
    CHECK(pigeon_stream_recv(b2, buf, sizeof(buf)) == PIGEON_ERR_TRUNCATED,
          "FIN without close record is truncation, never EOF");
    CHECK(!pigeon_session_aborted(f.sb), "truncation does not abort the session");

    CHECK(pigeon_stream_reset(a3) == 0, "reset");
    CHECK(pigeon_stream_recv(b3, buf, sizeof(buf)) == PIGEON_ERR_RESET, "reset error");
    CHECK(!pigeon_session_aborted(f.sb), "reset does not abort the session");

    pigeon_stream_free(a1); pigeon_stream_free(b1);
    pigeon_stream_free(a2); pigeon_stream_free(b2);
    pigeon_stream_free(a3); pigeon_stream_free(b3);
    fixture_free(&f);
    PASS();
}

// Seals a record with a copy of the stream's own send cipher, as only a
// misbehaving peer (which holds the key) could.
static int peer_record(pigeon_stream *st, uint8_t type, const char *p, uint8_t *out, size_t *n)
{
    size_t len = p ? strlen(p) : 0;
    return pigeon_record_seal(&st->send, type, (const uint8_t *)p, len, out, 128, n);
}

static void test_close_rules_abort(void)
{
    TEST("streams: data after close, non-empty close, unknown type all abort");
    for (int c = 0; c < 3; c++) {
        fixture f;
        CHECK(fixture_init(&f) == 0, "handshake");
        pigeon_stream *a, *b;
        CHECK(open_pair(&f, "rules", &a, &b) == 0, "open");
        uint8_t rec[128];
        size_t n = 0;
        uint8_t buf[16];
        if (c == 0) {
            CHECK(peer_record(a, PIGEON_RECORD_TYPE_CLOSE, NULL, rec, &n) == 0, "close");
            f.wa.inner.send_on_stream(f.wa.inner.userdata, a->handle, rec, n);
            CHECK(peer_record(a, PIGEON_RECORD_TYPE_DATA, "late", rec, &n) == 0, "late data");
            f.wa.inner.send_on_stream(f.wa.inner.userdata, a->handle, rec, n);
            CHECK(pigeon_stream_recv(b, buf, sizeof(buf)) == PIGEON_ERR_EOF, "close first");
        } else if (c == 1) {
            CHECK(peer_record(a, PIGEON_RECORD_TYPE_CLOSE, "body", rec, &n) == 0, "close+body");
            f.wa.inner.send_on_stream(f.wa.inner.userdata, a->handle, rec, n);
        } else {
            CHECK(peer_record(a, PIGEON_RECORD_TYPE_DATA, "x", rec, &n) == 0, "data");
            rec[0] = 0x07;
            f.wa.inner.send_on_stream(f.wa.inner.userdata, a->handle, rec, n);
        }
        CHECK(pigeon_stream_recv(b, buf, sizeof(buf)) == PIGEON_ERR_PROTOCOL, "protocol error");
        CHECK(pigeon_session_aborted(f.sb), "session aborted");
        pigeon_stream_free(a);
        pigeon_stream_free(b);
        fixture_free(&f);
    }
    PASS();
}

static void test_forged_stream_record_aborts(void)
{
    TEST("streams: a record whose tag fails aborts the whole session");
    fixture f;
    CHECK(fixture_init(&f) == 0, "handshake");
    pigeon_stream *a, *b;
    CHECK(open_pair(&f, "x", &a, &b) == 0, "open");
    uint8_t rec[32] = { 0x01 };
    randombytes_buf(rec + 1, sizeof(rec) - 1);
    f.wa.inner.send_on_stream(f.wa.inner.userdata, a->handle, rec, sizeof(rec));
    uint8_t buf[32];
    CHECK(pigeon_stream_recv(b, buf, sizeof(buf)) == PIGEON_ERR_AUTH, "auth failure");
    CHECK(pigeon_session_aborted(f.sb), "aborted");
    pigeon_datagram d;
    pigeon_session_get_datagram(f.sb, "ping", &d);
    CHECK(pigeon_datagram_send(&d, (const uint8_t *)"x", 1) == PIGEON_ERR_ABORTED, "no more sends");
    pigeon_stream_free(a);
    pigeon_stream_free(b);
    fixture_free(&f);
    PASS();
}

static void test_name_errors_send_nothing(void)
{
    TEST("streams: invalid names return PIGEON_ERR_NAME and send nothing");
    fixture f;
    CHECK(fixture_init(&f) == 0, "handshake");
    char long_name[66];
    memset(long_name, 'n', 65);
    long_name[65] = '\0';
    int opens = f.wa.opens;
    size_t frames = f.wa.frame_count;
    pigeon_stream *st = NULL;
    CHECK(pigeon_session_open_stream(f.sa, long_name, &st) == PIGEON_ERR_NAME, "65 bytes");
    CHECK(pigeon_session_open_stream(f.sa, "", &st) == PIGEON_ERR_NAME, "empty");
    CHECK(pigeon_session_open_stream(f.sa, "\xc0\x80", &st) == PIGEON_ERR_NAME, "overlong");
    CHECK(st == NULL && f.wa.opens == opens && f.wa.frame_count == frames, "nothing sent");
    long_name[64] = '\0';
    pigeon_stream *b = NULL;
    CHECK(open_pair(&f, long_name, &st, &b) == 0, "64 bytes is fine");
    CHECK(strcmp(pigeon_stream_name(b), long_name) == 0, "name delivered");
    pigeon_stream_free(st);
    pigeon_stream_free(b);
    fixture_free(&f);
    PASS();
}

static void test_reserved_name_is_reset(void)
{
    TEST("streams: a reserved name with no handler is reset, not delivered");
    fixture f;
    CHECK(fixture_init(&f) == 0, "handshake");
    // Craft an authentic open record for a reserved name with the
    // initiator's next stream ciphers (a library peer could send this).
    pigeon_record_cipher tx, rx;
    CHECK(pigeon_record_stream_ciphers(f.sa->send_master, f.sa->recv_master,
                                       PIGEON_RECORD_ROLE_INITIATOR, 1, &tx, &rx) == 0, "keys");
    uint8_t frame[PIGEON_RECORD_OPEN_FRAME_MAX];
    size_t n = 0;
    CHECK(pigeon_record_open_frame_seal(&tx, 1, (const uint8_t *)"\x00pigeon.goaway", 14,
                                        frame, sizeof(frame), &n) == 0, "seal");
    CHECK(inject_stream(&f, frame, n) != NULL, "inject");
    f.sa->next_stream_number = 2;
    pigeon_stream *a, *b;
    CHECK(open_pair(&f, "after", &a, &b) == 0, "the next stream still arrives");
    CHECK(!pigeon_session_aborted(f.sb), "not an abort");
    pigeon_stream_free(a);
    pigeon_stream_free(b);
    fixture_free(&f);
    PASS();
}

static void test_stream_exhaustion(void)
{
    TEST("exhaustion: stream number and record counter 2^64-1 refused");
    fixture f;
    CHECK(fixture_init(&f) == 0, "handshake");
    pigeon_stream *a, *b;
    CHECK(open_pair(&f, "x", &a, &b) == 0, "open");
    f.sa->next_stream_number = UINT64_MAX;
    int opens = f.wa.opens;
    pigeon_stream *st = NULL;
    CHECK(pigeon_session_open_stream(f.sa, "y", &st) == PIGEON_ERR_EXHAUSTED, "number");
    CHECK(f.wa.opens == opens, "no stream opened");
    size_t frames = f.wa.frame_count;
    a->send.counter = UINT64_MAX;
    CHECK(pigeon_stream_send(a, (const uint8_t *)"m", 1) == PIGEON_ERR_EXHAUSTED, "counter");
    CHECK(f.wa.frame_count == frames, "nothing sent");
    pigeon_stream_free(a);
    pigeon_stream_free(b);
    fixture_free(&f);
    PASS();
}

static void test_datagram_roundtrip_and_split(void)
{
    TEST("datagrams: whole and split messages; header inside the plaintext");
    fixture f;
    CHECK(fixture_init(&f) == 0, "handshake");
    pigeon_datagram da, db, dm;
    CHECK(pigeon_session_get_datagram(f.sa, "ping", &da) == 0, "a");
    CHECK(pigeon_session_get_datagram(f.sb, "ping", &db) == 0, "b");
    CHECK(pigeon_session_get_datagram(f.sb, "metric", &dm) == 0, "m");
    uint8_t buf[2048];
    pigeon_datagram_part part;
    CHECK(pigeon_datagram_send(&da, (const uint8_t *)"p1", 2) == 0, "send");
    CHECK(pigeon_datagram_recv(&db, buf, sizeof(buf), &part) == 2 && memcmp(buf, "p1", 2) == 0,
          "recv");
    CHECK(part.total == 1 && part.index == 0 && part.msg_id == 0, "whole");
    const capture_frame *w = &f.wa.frames[f.wa.frame_count - 1];
    CHECK(w->kind == CAP_DATAGRAM && w->len == 8 + 16 + 2 + 16 &&
          pigeon_record_get_le64(w->bytes) == 0, "sequence 0, 42 bytes");

    CHECK(pigeon_session_set_max_datagram_payload(f.sa, 50) == 0, "max 50: 10-byte chunks");
    uint8_t big[35];
    for (size_t i = 0; i < sizeof(big); i++) big[i] = (uint8_t)i;
    CHECK(pigeon_datagram_send(&da, big, sizeof(big)) == 0, "send split");
    uint32_t msg_id = 0;
    for (uint16_t i = 0; i < 4; i++) {
        int n = pigeon_datagram_recv(&db, buf, sizeof(buf), &part);
        CHECK(n == (i < 3 ? 10 : 5) && part.index == i && part.total == 4, "part");
        CHECK(memcmp(buf, big + i * 10, (size_t)n) == 0, "part bytes");
        if (i == 0) msg_id = part.msg_id;
        CHECK(part.msg_id != 0 && part.msg_id == msg_id, "message ID");
    }
    CHECK(pigeon_datagram_send(&da, (const uint8_t *)"x", 1) == 0, "another");
    // A receive on "metric" draws the "ping" datagram: it is held for
    // "ping", not consumed (🎯T97.14), and the receive reads on.
    CHECK(pigeon_datagram_recv(&dm, buf, sizeof(buf), &part) == PIGEON_ERR, "nothing for metric");
    CHECK(pigeon_datagram_recv(&db, buf, sizeof(buf), &part) == 1 && buf[0] == 'x',
          "the ping datagram is still there");
    CHECK(pigeon_session_datagrams_dropped(f.sb) == 0, "nothing dropped");
    fixture_free(&f);
    PASS();
}

static void test_datagram_replay_and_forgery(void)
{
    TEST("datagrams: duplicates dropped; a forgery at the next seq is harmless");
    fixture f;
    CHECK(fixture_init(&f) == 0, "handshake");
    pigeon_datagram da, db;
    pigeon_session_get_datagram(f.sa, "ping", &da);
    pigeon_session_get_datagram(f.sb, "ping", &db);
    uint8_t buf[256];
    pigeon_datagram_part part;

    CHECK(pigeon_datagram_send(&da, (const uint8_t *)"one", 3) == 0, "send");
    const capture_frame *w = &f.wa.frames[f.wa.frame_count - 1];
    uint8_t copy[64];
    size_t n = w->len;
    memcpy(copy, w->bytes, n);
    CHECK(pigeon_datagram_recv(&db, buf, sizeof(buf), &part) == 3, "first copy");
    f.wa.inner.send_datagram(f.wa.inner.userdata, copy, n);
    CHECK(pigeon_datagram_recv(&db, buf, sizeof(buf), &part) == PIGEON_ERR, "duplicate dropped");
    CHECK(pigeon_session_datagrams_dropped(f.sb) == 1, "and counted");

    // Forgery claiming the next sequence (1): dropped, window unchanged.
    uint8_t forged[64];
    memcpy(forged, copy, n);
    pigeon_record_put_le64(forged, 1);
    f.wa.inner.send_datagram(f.wa.inner.userdata, forged, n);
    CHECK(pigeon_datagram_recv(&db, buf, sizeof(buf), &part) == PIGEON_ERR, "forgery dropped");
    CHECK(pigeon_session_datagrams_dropped(f.sb) == 2, "counted");
    CHECK(pigeon_datagram_send(&da, (const uint8_t *)"two", 3) == 0, "genuine seq 1");
    CHECK(pigeon_datagram_recv(&db, buf, sizeof(buf), &part) == 3 && memcmp(buf, "two", 3) == 0,
          "the genuine datagram at that sequence is accepted");

    // Sequence 2^64-1 sealed with the real key is still rejected.
    pigeon_record_datagram_header hdr = { .channel_id = 1, .total = 1 };
    uint8_t plain[16 + 1] = {0};
    plain[0] = 1;
    plain[14] = 1;
    uint8_t wire[64];
    pigeon_record_put_le64(wire, UINT64_MAX);
    uint8_t nonce[12] = {0};
    memset(nonce + 4, 0xff, 8);
    unsigned long long cl = 0;
    crypto_aead_chacha20poly1305_ietf_encrypt(wire + 8, &cl, plain, sizeof(plain), wire, 8,
                                              NULL, nonce, f.sa->dg_send_key);
    (void)hdr;
    f.wa.inner.send_datagram(f.wa.inner.userdata, wire, 8 + (size_t)cl);
    CHECK(pigeon_datagram_recv(&db, buf, sizeof(buf), &part) == PIGEON_ERR, "2^64-1 dropped");
    CHECK(pigeon_session_datagrams_dropped(f.sb) == 3, "counted");
    fixture_free(&f);
    PASS();
}

static void test_datagram_reordered_and_old(void)
{
    TEST("datagrams: reordered within 64 accepted; 64 behind dropped");
    fixture f;
    CHECK(fixture_init(&f) == 0, "handshake");
    pigeon_datagram da, db;
    pigeon_session_get_datagram(f.sa, "ping", &da);
    pigeon_session_get_datagram(f.sb, "ping", &db);
    // Send 0..65, holding back 0 and 2; deliver everything else, then 2
    // (still inside), then 0 (65 behind: too old).
    uint8_t held0[64], held2[64];
    size_t n0 = 0, n2 = 0;
    for (int i = 0; i <= 65; i++) {
        uint8_t b = (uint8_t)i;
        if (i == 0 || i == 2) {
            // Deliver what is queued, so the next datagram is at the head.
            uint8_t buf[8];
            pigeon_datagram_part p;
            while (pigeon_datagram_recv(&db, buf, sizeof(buf), &p) == 1) {}
        }
        CHECK(pigeon_datagram_send(&da, &b, 1) == 0, "send");
        if (i == 0 || i == 2) {
            // Pull the datagram back out of the loopback queue.
            size_t got = 0;
            uint8_t *dst = i == 0 ? held0 : held2;
            CHECK(f.wb.inner.recv_datagram(f.wb.inner.userdata, dst, 64, &got) == 0, "hold");
            if (i == 0) n0 = got; else n2 = got;
        }
        if (i % 30 == 29) {
            uint8_t buf[8];
            pigeon_datagram_part p;
            while (pigeon_datagram_recv(&db, buf, sizeof(buf), &p) == 1) {}
        }
    }
    uint8_t buf[8];
    pigeon_datagram_part p;
    while (pigeon_datagram_recv(&db, buf, sizeof(buf), &p) == 1) {}
    CHECK(pigeon_session_datagrams_dropped(f.sb) == 0, "in order, no drops");
    f.wa.inner.send_datagram(f.wa.inner.userdata, held2, n2);
    CHECK(pigeon_datagram_recv(&db, buf, sizeof(buf), &p) == 1 && buf[0] == 2, "2 accepted late");
    f.wa.inner.send_datagram(f.wa.inner.userdata, held0, n0);
    CHECK(pigeon_datagram_recv(&db, buf, sizeof(buf), &p) == PIGEON_ERR, "0 too old");
    CHECK(pigeon_session_datagrams_dropped(f.sb) == 1, "counted");
    fixture_free(&f);
    PASS();
}

static void test_datagram_plaintext_rules(void)
{
    TEST("datagrams: invalid header or undeclared channel dropped after tag");
    fixture f;
    CHECK(fixture_init(&f) == 0, "handshake");
    pigeon_datagram db;
    pigeon_session_get_datagram(f.sb, "ping", &db);
    const pigeon_record_datagram_header bad[] = {
        { .channel_id = 1, .msg_id = 9, .index = 0, .total = 1 }, // whole with msg ID
        { .channel_id = 1, .msg_id = 0, .index = 0, .total = 2 }, // split without msg ID
        { .channel_id = 1, .msg_id = 3, .index = 2, .total = 2 }, // index >= total
        { .channel_id = 1, .msg_id = 0, .index = 0, .total = 0 }, // total 0
        { .channel_id = 0, .msg_id = 0, .index = 0, .total = 1 }, // channel 0
        { .channel_id = 99, .msg_id = 0, .index = 0, .total = 1 }, // undeclared
    };
    const size_t count = sizeof(bad) / sizeof(bad[0]);
    uint8_t wire[128];
    for (size_t i = 0; i < count; i++) {
        size_t n = 0;
        CHECK(pigeon_record_datagram_seal(f.sa->dg_send_key, i, &bad[i], (const uint8_t *)"z", 1,
                                          wire, sizeof(wire), &n) == 0, "seal");
        f.wa.inner.send_datagram(f.wa.inner.userdata, wire, n);
    }
    uint8_t buf[8];
    pigeon_datagram_part p;
    CHECK(pigeon_datagram_recv(&db, buf, sizeof(buf), &p) == PIGEON_ERR, "all dropped");
    CHECK(pigeon_session_datagrams_dropped(f.sb) == count, "all counted");
    // A short plaintext (no header) is dropped too.
    uint8_t shortp[8 + 4 + 16];
    pigeon_record_put_le64(shortp, count);
    uint8_t nonce[12] = {0};
    nonce[4] = (uint8_t)count;
    unsigned long long cl = 0;
    crypto_aead_chacha20poly1305_ietf_encrypt(shortp + 8, &cl, (const uint8_t *)"abcd", 4,
                                              shortp, 8, NULL, nonce, f.sa->dg_send_key);
    f.wa.inner.send_datagram(f.wa.inner.userdata, shortp, sizeof(shortp));
    CHECK(pigeon_datagram_recv(&db, buf, sizeof(buf), &p) == PIGEON_ERR, "short dropped");
    CHECK(pigeon_session_datagrams_dropped(f.sb) == count + 1, "counted");
    fixture_free(&f);
    PASS();
}

static void test_datagram_exhaustion(void)
{
    TEST("exhaustion: datagram sequence 2^64-1 is never sent");
    fixture f;
    CHECK(fixture_init(&f) == 0, "handshake");
    pigeon_datagram da;
    pigeon_session_get_datagram(f.sa, "ping", &da);
    f.sa->dg_next_seq = UINT64_MAX - 1;
    CHECK(pigeon_datagram_send(&da, (const uint8_t *)"x", 1) == 0, "2^64-2 is usable");
    size_t frames = f.wa.frame_count;
    CHECK(pigeon_datagram_send(&da, (const uint8_t *)"x", 1) == PIGEON_ERR_EXHAUSTED, "refused");
    f.sa->dg_next_seq = UINT64_MAX - 2;
    pigeon_session_set_max_datagram_payload(f.sa, 41);
    CHECK(pigeon_datagram_send(&da, (const uint8_t *)"abc", 3) == PIGEON_ERR_EXHAUSTED,
          "a split message that would need 2^64-1 sends nothing");
    CHECK(f.wa.frame_count == frames, "nothing sent");
    fixture_free(&f);
    PASS();
}

// 🎯T97.14: a receive on one channel never consumes another channel's
// datagram. Two channels interleave and each receiver gets its own, in
// order.
static void test_datagram_channels_interleaved(void)
{
    TEST("datagrams: a receive on one channel leaves the other channel's datagrams");
    fixture f;
    CHECK(fixture_init(&f) == 0, "handshake");
    pigeon_datagram ping_tx, metric_tx, ping_rx, metric_rx;
    CHECK(pigeon_session_get_datagram(f.sa, "ping", &ping_tx) == 0, "ping tx");
    CHECK(pigeon_session_get_datagram(f.sa, "metric", &metric_tx) == 0, "metric tx");
    CHECK(pigeon_session_get_datagram(f.sb, "ping", &ping_rx) == 0, "ping rx");
    CHECK(pigeon_session_get_datagram(f.sb, "metric", &metric_rx) == 0, "metric rx");
    uint8_t buf[16];
    pigeon_datagram_part part;

    // p0 m0 p1 m1 p2 m2 p3 m3
    for (uint8_t i = 0; i < 4; i++) {
        uint8_t p = (uint8_t)(0x10 + i), m = (uint8_t)(0x20 + i);
        CHECK(pigeon_datagram_send(&ping_tx, &p, 1) == 0, "send ping");
        CHECK(pigeon_datagram_send(&metric_tx, &m, 1) == 0, "send metric");
    }
    // The metric receiver goes first and has to read past every ping.
    for (uint8_t i = 0; i < 4; i++) {
        CHECK(pigeon_datagram_recv(&metric_rx, buf, sizeof(buf), &part) == 1 && buf[0] == 0x20 + i,
              "metric datagram, in order");
    }
    CHECK(pigeon_datagram_recv(&metric_rx, buf, sizeof(buf), &part) == PIGEON_ERR, "metric drained");
    for (uint8_t i = 0; i < 4; i++) {
        CHECK(pigeon_datagram_recv(&ping_rx, buf, sizeof(buf), &part) == 1 && buf[0] == 0x10 + i,
              "ping datagram, in order, none lost to the metric receive");
    }
    CHECK(pigeon_datagram_recv(&ping_rx, buf, sizeof(buf), &part) == PIGEON_ERR, "ping drained");
    CHECK(pigeon_session_datagrams_dropped(f.sb) == 0, "nothing dropped");

    // A receive of any channel takes the held parts in arrival order.
    for (uint8_t i = 0; i < 3; i++) {
        uint8_t p = (uint8_t)(0x30 + i), m = (uint8_t)(0x40 + i);
        CHECK(pigeon_datagram_send(&ping_tx, &p, 1) == 0, "send ping");
        CHECK(pigeon_datagram_send(&metric_tx, &m, 1) == 0, "send metric");
    }
    CHECK(pigeon_datagram_recv(&metric_rx, buf, sizeof(buf), &part) == 1 && buf[0] == 0x40, "metric 0");
    uint64_t chan = 0;
    CHECK(pigeon_session_datagram_recv_any(f.sb, buf, sizeof(buf), &chan, &part) == 1 &&
          chan == 1 && buf[0] == 0x30, "any: the held ping first");
    CHECK(pigeon_session_datagram_recv_any(f.sb, buf, sizeof(buf), &chan, &part) == 1 &&
          chan == 1 && buf[0] == 0x31, "any: then the next arrival, a ping");
    CHECK(pigeon_session_datagram_recv_any(f.sb, buf, sizeof(buf), &chan, &part) == 1 &&
          chan == 2 && buf[0] == 0x41, "any: then the next metric");
    fixture_free(&f);
    PASS();
}

// The held parts are bounded: PIGEON_SESSION_DATAGRAM_QUEUE per channel,
// the oldest dropped and counted.
static void test_datagram_held_queue_bound(void)
{
    TEST("datagrams: held parts are bounded per channel, oldest dropped and counted");
    fixture f;
    CHECK(fixture_init(&f) == 0, "handshake");
    pigeon_datagram ping_tx, metric_tx, ping_rx, metric_rx;
    pigeon_session_get_datagram(f.sa, "ping", &ping_tx);
    pigeon_session_get_datagram(f.sa, "metric", &metric_tx);
    pigeon_session_get_datagram(f.sb, "ping", &ping_rx);
    pigeon_session_get_datagram(f.sb, "metric", &metric_rx);
    uint8_t buf[16];
    pigeon_datagram_part part;

    const int sent = PIGEON_SESSION_DATAGRAM_QUEUE + 4;
    for (int i = 0; i < sent; i++) {
        uint8_t p = (uint8_t)i;
        CHECK(pigeon_datagram_send(&ping_tx, &p, 1) == 0, "send ping");
    }
    uint8_t m = 0x77;
    CHECK(pigeon_datagram_send(&metric_tx, &m, 1) == 0, "send metric");
    // Reading for "metric" holds every ping (the queue keeps the newest).
    CHECK(pigeon_datagram_recv(&metric_rx, buf, sizeof(buf), &part) == 1 && buf[0] == 0x77, "metric");
    CHECK(pigeon_session_datagrams_dropped(f.sb) == 4, "the 4 oldest pings dropped and counted");
    for (int i = 4; i < sent; i++) {
        CHECK(pigeon_datagram_recv(&ping_rx, buf, sizeof(buf), &part) == 1 && buf[0] == (uint8_t)i,
              "the newest PIGEON_SESSION_DATAGRAM_QUEUE pings, in order");
    }
    CHECK(pigeon_datagram_recv(&ping_rx, buf, sizeof(buf), &part) == PIGEON_ERR, "drained");

    // One channel's overflow does not cost the other its held parts.
    for (int i = 0; i < PIGEON_SESSION_DATAGRAM_QUEUE; i++) {
        uint8_t v = (uint8_t)(0x80 + i);
        CHECK(pigeon_datagram_send(&metric_tx, &v, 1) == 0, "send metric");
    }
    uint8_t p = 0x55;
    CHECK(pigeon_datagram_send(&ping_tx, &p, 1) == 0, "send ping");
    for (int i = 0; i < PIGEON_SESSION_DATAGRAM_QUEUE + 2; i++) {
        uint8_t v = (uint8_t)(0xA0 + i);
        CHECK(pigeon_datagram_send(&ping_tx, &v, 1) == 0, "more ping");
    }
    CHECK(pigeon_datagram_recv(&ping_rx, buf, sizeof(buf), &part) == 1, "ping read, metrics held");
    for (int i = 0; i < PIGEON_SESSION_DATAGRAM_QUEUE; i++) {
        CHECK(pigeon_datagram_recv(&metric_rx, buf, sizeof(buf), &part) == 1 &&
              buf[0] == (uint8_t)(0x80 + i), "all 16 metric parts survive");
    }
    fixture_free(&f);
    PASS();
}

// A held part larger than the receiver's buffer is that receiver's to
// refuse; one for another channel is not refused to this one.
static void test_datagram_held_too_large(void)
{
    TEST("datagrams: a part too big for the buffer is refused to its own channel only");
    fixture f;
    CHECK(fixture_init(&f) == 0, "handshake");
    pigeon_datagram ping_tx, ping_rx, metric_rx;
    pigeon_session_get_datagram(f.sa, "ping", &ping_tx);
    pigeon_session_get_datagram(f.sb, "ping", &ping_rx);
    pigeon_session_get_datagram(f.sb, "metric", &metric_rx);
    uint8_t big[100];
    memset(big, 0x42, sizeof(big));
    uint8_t buf[16];
    pigeon_datagram_part part;
    CHECK(pigeon_datagram_send(&ping_tx, big, sizeof(big)) == 0, "send");
    // The metric receiver's small buffer does not matter: it is not its datagram.
    CHECK(pigeon_datagram_recv(&metric_rx, buf, sizeof(buf), &part) == PIGEON_ERR, "held, not refused");
    uint8_t out[128];
    CHECK(pigeon_datagram_recv(&ping_rx, out, sizeof(out), &part) == (int)sizeof(big) &&
          memcmp(out, big, sizeof(big)) == 0, "delivered whole to ping");
    CHECK(pigeon_datagram_send(&ping_tx, big, sizeof(big)) == 0, "send again");
    CHECK(pigeon_datagram_recv(&ping_rx, buf, sizeof(buf), &part) == PIGEON_ERR_TOO_LARGE,
          "its own channel's too-big datagram is refused (and consumed)");
    fixture_free(&f);
    PASS();
}

// 🎯T97.14: two receivers of different channels, no read deadline. Receiver
// A (ping) is inside the transport, receiver B (metric) is behind it. A
// metric datagram arrives: A draws it, holds it and goes on waiting for a
// ping. B must be handed its part then, not left blocked until some other
// datagram arrives (the held queue was checked once, before the transport).
typedef struct {
    pigeon_datagram d;
    uint8_t         buf[64];
    int             rv;
    atomic_int      done;
} two_reader;

static void *two_reader_main(void *arg)
{
    two_reader *r = arg;
    pigeon_datagram_part part;
    r->rv = pigeon_datagram_recv(&r->d, r->buf, sizeof(r->buf), &part);
    atomic_store(&r->done, 1);
    return NULL;
}

static bool wait_flag(atomic_int *f, int ms)
{
    for (int i = 0; i < ms; i++) {
        if (atomic_load(f)) return true;
        struct timespec ts = {0, 1000000};
        nanosleep(&ts, NULL);
    }
    return atomic_load(f) != 0;
}

static void test_datagram_two_receivers_no_lost_wakeup(void)
{
    TEST("datagrams: a receiver behind another is handed its held part (no read deadline)");
    fixture f;
    fixture_transports(&f);
    bd_inbox ia, ib;
    bd_init(&ia);
    bd_init(&ib);
    f.wa.bd_in = &ia; f.wa.bd_out = &ib;
    f.wb.bd_in = &ib; f.wb.bd_out = &ia;
    pigeon_test_session_pair_args args = {
        .initiator = &f.ta, .responder = &f.tb, .datagrams = k_dgs, .datagram_count = K_DG_COUNT,
    };
    CHECK(pigeon_test_session_pair(&args, &f.sa, &f.sb) == 0, "handshake");
    pigeon_datagram metric_tx, ping_tx;
    CHECK(pigeon_session_get_datagram(f.sa, "metric", &metric_tx) == 0, "metric tx");
    CHECK(pigeon_session_get_datagram(f.sa, "ping", &ping_tx) == 0, "ping tx");

    two_reader a, b;
    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    CHECK(pigeon_session_get_datagram(f.sb, "ping", &a.d) == 0, "ping rx");
    CHECK(pigeon_session_get_datagram(f.sb, "metric", &b.d) == 0, "metric rx");
    pthread_t ta, tb;
    CHECK(pthread_create(&ta, NULL, two_reader_main, &a) == 0, "thread a");
    // Wait until A is inside the transport.
    for (int i = 0; i < 2000; i++) {
        pthread_mutex_lock(&ib.mu);
        unsigned n = ib.next_ticket;
        pthread_mutex_unlock(&ib.mu);
        if (n >= 1) break;
        struct timespec ts = {0, 1000000};
        nanosleep(&ts, NULL);
    }
    CHECK(pthread_create(&tb, NULL, two_reader_main, &b) == 0, "thread b");
    // Give B time to pass the held-queue check; in a core that then enters
    // the transport it takes a second ticket (with the fix it waits for A
    // instead and never does, so this just times out).
    for (int i = 0; i < 400; i++) {
        pthread_mutex_lock(&ib.mu);
        unsigned n = ib.next_ticket;
        pthread_mutex_unlock(&ib.mu);
        if (n >= 2) break;
        struct timespec ts = {0, 1000000};
        nanosleep(&ts, NULL);
    }

    CHECK(pigeon_datagram_send(&metric_tx, (const uint8_t *)"m1", 2) == 0, "send metric");
    bool b_done = wait_flag(&b.done, 3000);
    // Unblock whatever is left, then join: a failure must not hang the run.
    if (!b_done) bd_abort(&ib);
    else CHECK(pigeon_datagram_send(&ping_tx, (const uint8_t *)"p1", 2) == 0, "send ping");
    bool a_done = b_done ? wait_flag(&a.done, 3000) : true;
    if (!a_done) bd_abort(&ib);
    pthread_join(ta, NULL);
    pthread_join(tb, NULL);
    CHECK(b_done, "B's metric part was held by A and B was left blocked");
    CHECK(b.rv == 2 && memcmp(b.buf, "m1", 2) == 0, "B got its datagram");
    CHECK(a_done && a.rv == 2 && memcmp(a.buf, "p1", 2) == 0, "A still gets its own");
    fixture_free(&f);
    bd_destroy(&ia);
    bd_destroy(&ib);
    PASS();
}

// An abort wakes a receiver waiting behind the reader even when the
// transport's abort does not interrupt the reader's blocked read (the
// reader is then released by the connection closing, here by hand), and
// neither deadlocks.
static void test_datagram_abort_wakes_receivers(void)
{
    TEST("datagrams: an abort wakes a receiver waiting behind the reader");
    fixture f;
    fixture_transports(&f);
    f.wb.bd_survive_abort = true;
    bd_inbox ia, ib;
    bd_init(&ia);
    bd_init(&ib);
    f.wa.bd_in = &ia; f.wa.bd_out = &ib;
    f.wb.bd_in = &ib; f.wb.bd_out = &ia;
    pigeon_test_session_pair_args args = {
        .initiator = &f.ta, .responder = &f.tb, .datagrams = k_dgs, .datagram_count = K_DG_COUNT,
    };
    CHECK(pigeon_test_session_pair(&args, &f.sa, &f.sb) == 0, "handshake");
    two_reader a, b;
    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    CHECK(pigeon_session_get_datagram(f.sb, "ping", &a.d) == 0, "ping rx");
    CHECK(pigeon_session_get_datagram(f.sb, "metric", &b.d) == 0, "metric rx");
    pigeon_stream *sa_st, *sb_st;
    CHECK(open_pair(&f, "chat", &sa_st, &sb_st) == 0, "a stream to abort on");
    pthread_t ta, tb;
    CHECK(pthread_create(&ta, NULL, two_reader_main, &a) == 0, "thread a");
    for (int i = 0; i < 2000; i++) {
        pthread_mutex_lock(&ib.mu);
        unsigned n = ib.next_ticket;
        pthread_mutex_unlock(&ib.mu);
        if (n >= 1) break;
        struct timespec ts = {0, 1000000};
        nanosleep(&ts, NULL);
    }
    CHECK(pthread_create(&tb, NULL, two_reader_main, &b) == 0, "thread b");
    struct timespec settle = {0, 100000000};
    nanosleep(&settle, NULL);
    // Abort the session: the core's abort hook closes the connection, which
    // fails the reader's transport read; the waiter sees the abort.
    f.wb.recv_override = PIGEON_TRANSPORT_FRAME_TOO_LARGE;
    f.wb.override_handle = sb_st->handle;
    uint8_t one[8];
    CHECK(pigeon_stream_recv(sb_st, one, sizeof(one)) == PIGEON_ERR_PROTOCOL, "the abort");
    bool b_done = wait_flag(&b.done, 3000); // the waiter, woken by the abort alone
    bd_abort(&ib);                          // the connection closing: releases the reader
    bool a_done = wait_flag(&a.done, 3000);
    if (!a_done) bd_abort(&ia);
    pthread_join(ta, NULL);
    pthread_join(tb, NULL);
    CHECK(b_done, "the waiting receiver stayed blocked after the abort");
    CHECK(b.rv == PIGEON_ERR_ABORTED, "and reports the abort");
    CHECK(a_done && a.rv < 0, "the reader fails once its transport does");
    pigeon_stream_free(sa_st);
    pigeon_stream_free(sb_st);
    fixture_free(&f);
    bd_destroy(&ia);
    bd_destroy(&ib);
    PASS();
}

// 🎯T97.11 L3, section 7: datagrams that arrive before the confirm record
// verifies are dropped, not delivered once the session exists. Built from
// masters so the test can send a datagram between the initiator's confirm
// and the responder's verification.
static void early_datagram_run(bool responder_discards, bool *early_delivered, bool *late_delivered)
{
    fixture f;
    fixture_transports(&f);
    if (!responder_discards) f.tb.discard_datagrams = NULL; // control: a transport with no hook
    uint8_t m1[PIGEON_RECORD_KEY_LEN], m2[PIGEON_RECORD_KEY_LEN];
    randombytes_buf(m1, sizeof(m1));
    randombytes_buf(m2, sizeof(m2));
    pigeon_stream_handle *ini_primary = NULL, *res_primary = NULL;
    f.ta.open_stream(f.ta.userdata, &ini_primary);
    f.tb.accept_stream(f.tb.userdata, &res_primary);

    pigeon_session_masters_args ia = {
        .role = PIGEON_RECORD_ROLE_INITIATOR, .send_master = m1, .recv_master = m2,
        .transport = &f.ta, .primary = ini_primary, .datagrams = k_dgs, .datagram_count = K_DG_COUNT,
    };
    pigeon_session *si = NULL, *sr = NULL;
    int rv = pigeon_session_new_from_masters(&ia, &si); // sends the confirm record
    pigeon_datagram tx;
    if (rv == 0) rv = pigeon_session_get_datagram(si, "ping", &tx);
    // Sent after the confirm record, but the responder has not verified
    // it yet: the datagram is early (section 7).
    if (rv == 0) rv = pigeon_datagram_send(&tx, (const uint8_t *)"early", 5);
    pigeon_session_masters_args ra = {
        .role = PIGEON_RECORD_ROLE_RESPONDER, .send_master = m2, .recv_master = m1,
        .transport = &f.tb, .primary = res_primary, .datagrams = k_dgs, .datagram_count = K_DG_COUNT,
    };
    if (rv == 0) rv = pigeon_session_new_from_masters(&ra, &sr); // verifies the confirm record
    *early_delivered = *late_delivered = false;
    if (rv == 0) {
        pigeon_datagram rx;
        uint8_t buf[16];
        pigeon_datagram_part part;
        pigeon_session_get_datagram(sr, "ping", &rx);
        *early_delivered = pigeon_datagram_recv(&rx, buf, sizeof(buf), &part) == 5;
        if (pigeon_datagram_send(&tx, (const uint8_t *)"later", 5) == 0) {
            *late_delivered = pigeon_datagram_recv(&rx, buf, sizeof(buf), &part) == 5 &&
                              memcmp(buf, "later", 5) == 0;
        }
    }
    sodium_memzero(m1, sizeof(m1));
    sodium_memzero(m2, sizeof(m2));
    f.sa = si;
    f.sb = sr;
    fixture_free(&f); // frees both sessions (NULL is ignored)
}

static void test_early_datagrams_dropped(void)
{
    TEST("datagrams: one that arrives before the confirm record verifies is dropped");
    bool early = false, late = false;
    early_datagram_run(true, &early, &late);
    CHECK(!early, "an early datagram is never delivered");
    CHECK(late, "one sent after the session exists is delivered");
    // The control: with no discard hook the same datagram comes out, so
    // the check above is the hook's doing.
    early_datagram_run(false, &early, &late);
    CHECK(early, "control: without the hook the early datagram is delivered");
    PASS();
}

// 🎯T97.11 L1, section 4 and the section 14 row "Frame length over 1 MiB |
// abort": a transport that reports an oversized length prefix aborts the
// session on every read path; a reset or a clean end still affects only
// the stream.
static void test_oversized_frame_aborts_session(void)
{
    TEST("frames: a length over 1 MiB aborts the session (stream, accept, primary)");
    uint8_t buf[8];

    // An established stream.
    {
        fixture f;
        CHECK(fixture_init(&f) == 0, "handshake");
        pigeon_stream *a, *b;
        CHECK(open_pair(&f, "chat", &a, &b) == 0, "open");
        f.wb.recv_override = PIGEON_TRANSPORT_FRAME_TOO_LARGE;
        f.wb.override_handle = b->handle;
        CHECK(pigeon_stream_recv(b, buf, sizeof(buf)) == PIGEON_ERR_PROTOCOL, "protocol error");
        CHECK(pigeon_session_aborted(f.sb), "session aborted");
        CHECK(f.wb.aborts == 1 && f.wb.abort_code == PIGEON_ABORT_ERROR_CODE,
              "connection closed with application error 0x1");
        CHECK(pigeon_stream_recv(b, buf, sizeof(buf)) == PIGEON_ERR_ABORTED, "later calls fail");
        pigeon_stream_free(a);
        pigeon_stream_free(b);
        fixture_free(&f);
    }
    // The same transport reporting a reset or a clean end: that stream only.
    {
        fixture f;
        CHECK(fixture_init(&f) == 0, "handshake");
        pigeon_stream *a, *b;
        CHECK(open_pair(&f, "chat", &a, &b) == 0, "open");
        f.wb.override_handle = b->handle;
        f.wb.recv_override = -1;
        CHECK(pigeon_stream_recv(b, buf, sizeof(buf)) == PIGEON_ERR_RESET, "reset");
        CHECK(!pigeon_session_aborted(f.sb) && f.wb.aborts == 0, "a reset does not abort");
        f.wb.recv_override = PIGEON_TRANSPORT_STREAM_END;
        CHECK(pigeon_stream_recv(b, buf, sizeof(buf)) == PIGEON_ERR_TRUNCATED, "end without close");
        CHECK(!pigeon_session_aborted(f.sb) && f.wb.aborts == 0, "nor does a bare end");
        pigeon_stream_free(a);
        pigeon_stream_free(b);
        fixture_free(&f);
    }
    // The first frame of a peer-opened stream.
    {
        fixture f;
        CHECK(fixture_init(&f) == 0, "handshake");
        pigeon_stream *a = NULL, *b = NULL;
        CHECK(pigeon_session_open_stream(f.sa, "chat", &a) == 0, "open");
        f.wb.recv_override = PIGEON_TRANSPORT_FRAME_TOO_LARGE;
        CHECK(pigeon_session_accept_next_stream(f.sb, &b) == PIGEON_ERR_PROTOCOL, "protocol error");
        CHECK(b == NULL && pigeon_session_aborted(f.sb), "session aborted");
        CHECK(f.wb.aborts == 1 && f.wb.abort_code == PIGEON_ABORT_ERROR_CODE, "closed with 0x1");
        pigeon_stream_free(a);
        fixture_free(&f);
    }
    {
        fixture f;
        CHECK(fixture_init(&f) == 0, "handshake");
        pigeon_stream *a = NULL, *b = NULL;
        CHECK(pigeon_session_open_stream(f.sa, "chat", &a) == 0, "open");
        f.wb.recv_override = -1; // a failed first read: discarded, no abort
        CHECK(pigeon_session_accept_next_stream(f.sb, &b) == PIGEON_ERR, "nothing to accept");
        CHECK(!pigeon_session_aborted(f.sb) && f.wb.aborts == 0, "a failed first read does not abort");
        pigeon_stream_free(a);
        fixture_free(&f);
    }
    // The primary stream.
    {
        fixture f;
        CHECK(fixture_init(&f) == 0, "handshake");
        f.wb.recv_override = PIGEON_TRANSPORT_FRAME_TOO_LARGE;
        f.wb.override_handle = f.sb->primary;
        CHECK(pigeon_session_await_close(f.sb) == PIGEON_ERR_PROTOCOL, "protocol error");
        CHECK(pigeon_session_aborted(f.sb), "session aborted");
        CHECK(f.wb.aborts == 1 && f.wb.abort_code == PIGEON_ABORT_ERROR_CODE, "closed with 0x1");
        fixture_free(&f);
    }
    {
        fixture f;
        CHECK(fixture_init(&f) == 0, "handshake");
        f.wb.recv_override = -1;
        f.wb.override_handle = f.sb->primary;
        CHECK(pigeon_session_await_close(f.sb) == PIGEON_ERR_SESSION_LOST, "lost");
        CHECK(!pigeon_session_aborted(f.sb), "a lost connection is not an abort");
        fixture_free(&f);
    }
    PASS();
}

// 🎯T97.11 L2, section 11.5. The review feared an empty authenticated
// open body (a read of body[0] with nothing written). It cannot reach
// pigeon_record_open_frame_open: a frame must be at least 26 bytes (one
// byte of body) before anything is decrypted, so the body it opens is
// never empty. This test seals the empty body the review had in mind and
// checks that it is a protocol error, and that the length gate is what
// stops it before the cipher moves.
static void test_empty_open_body(void)
{
    TEST("streams: an empty open body is a protocol error, refused before decryption");
    uint8_t m1[PIGEON_RECORD_KEY_LEN], m2[PIGEON_RECORD_KEY_LEN];
    randombytes_buf(m1, sizeof(m1));
    randombytes_buf(m2, sizeof(m2));
    pigeon_record_cipher opener_send, opener_recv, recv_send, recv_recv;
    CHECK(pigeon_record_stream_ciphers(m1, m2, PIGEON_RECORD_ROLE_INITIATOR, 7,
                                       &opener_send, &opener_recv) == PIGEON_RECORD_OK, "opener");
    CHECK(pigeon_record_stream_ciphers(m2, m1, PIGEON_RECORD_ROLE_INITIATOR, 7,
                                       &recv_send, &recv_recv) == PIGEON_RECORD_OK, "receiver");

    uint8_t frame[PIGEON_RECORD_STREAM_NUMBER_LEN + PIGEON_RECORD_OVERHEAD];
    pigeon_record_put_le64(frame, 7);
    size_t n = 0;
    CHECK(pigeon_record_seal(&opener_send, PIGEON_RECORD_TYPE_DATA, NULL, 0,
                             frame + PIGEON_RECORD_STREAM_NUMBER_LEN,
                             sizeof(frame) - PIGEON_RECORD_STREAM_NUMBER_LEN, &n) == PIGEON_RECORD_OK,
          "seal an empty open body");
    CHECK(PIGEON_RECORD_STREAM_NUMBER_LEN + n == sizeof(frame), "25 bytes");
    uint8_t name[PIGEON_RECORD_NAME_MAX];
    size_t name_len = 99;
    CHECK(pigeon_record_open_frame_open(&recv_recv, frame, sizeof(frame), name, &name_len) ==
          PIGEON_RECORD_ERR_PROTOCOL, "an empty open body is a protocol error");
    CHECK(name_len == 99, "no name was produced");
    CHECK(recv_recv.counter == 0, "refused before the cipher moved: the length gate");

    // One body byte is the smallest a frame can carry; with the length byte
    // naming 1 byte that is not there, it is still a protocol error.
    pigeon_record_cipher s2, r2, sx, rx;
    CHECK(pigeon_record_stream_ciphers(m1, m2, PIGEON_RECORD_ROLE_INITIATOR, 8, &s2, &r2) == 0, "o2");
    CHECK(pigeon_record_stream_ciphers(m2, m1, PIGEON_RECORD_ROLE_INITIATOR, 8, &sx, &rx) == 0, "r2");
    uint8_t frame2[PIGEON_RECORD_STREAM_NUMBER_LEN + PIGEON_RECORD_OVERHEAD + 1];
    pigeon_record_put_le64(frame2, 8);
    const uint8_t lying_body[1] = { 1 };
    CHECK(pigeon_record_seal(&s2, PIGEON_RECORD_TYPE_DATA, lying_body, 1,
                             frame2 + PIGEON_RECORD_STREAM_NUMBER_LEN,
                             sizeof(frame2) - PIGEON_RECORD_STREAM_NUMBER_LEN, &n) == PIGEON_RECORD_OK, "seal");
    CHECK(pigeon_record_open_frame_open(&rx, frame2, sizeof(frame2), name, &name_len) ==
          PIGEON_RECORD_ERR_PROTOCOL, "a length byte that disagrees with the body");
    sodium_memzero(m1, sizeof(m1));
    sodium_memzero(m2, sizeof(m2));
    PASS();
}

// Section 11: a peer stream that ends before its first frame is complete
// is discarded without touching the seen-number window, so the number it
// would have used is still free.
static void test_stream_ending_before_first_frame(void)
{
    TEST("streams: one that ends before its first frame leaves the seen window alone");
    fixture f;
    CHECK(fixture_init(&f) == 0, "handshake");
    pigeon_stream_handle *h = NULL;
    CHECK(f.wa.inner.open_stream(f.wa.inner.userdata, &h) == 0, "a raw stream, never written");
    f.wb.recv_override = PIGEON_TRANSPORT_STREAM_END;
    pigeon_stream *none = NULL;
    CHECK(pigeon_session_accept_next_stream(f.sb, &none) == PIGEON_ERR, "nothing delivered");
    CHECK(none == NULL && !pigeon_session_aborted(f.sb), "no abort");
    for (uint64_t n = 1; n < 4; n++) {
        CHECK(pigeon_record_window_check(&f.sb->seen, n), "no number was marked seen");
    }
    f.wb.recv_override = 0;
    pigeon_stream *a, *b;
    CHECK(open_pair(&f, "chat", &a, &b) == 0, "stream number 1 is still usable");
    pigeon_stream_free(a);
    pigeon_stream_free(b);
    fixture_free(&f);
    PASS();
}

// Section 12.6: MaxDatagramPayload defaults to 1200 bytes per datagram, so
// 1160 payload bytes (1200 less the 40-byte overhead) go whole and one more
// byte splits.
static void test_default_max_datagram_payload(void)
{
    TEST("datagrams: the default MaxDatagramPayload is 1200 (1160 payload bytes)");
    fixture f;
    CHECK(fixture_init(&f) == 0, "handshake");
    pigeon_datagram da;
    CHECK(pigeon_session_get_datagram(f.sa, "ping", &da) == 0, "get");
    uint8_t payload[1161];
    memset(payload, 0x5a, sizeof(payload));
    size_t before = f.wa.frame_count;
    CHECK(pigeon_datagram_send(&da, payload, 1160) == 0, "send 1160");
    CHECK(f.wa.frame_count == before + 1, "one datagram");
    const capture_frame *w = &f.wa.frames[f.wa.frame_count - 1];
    CHECK(w->kind == CAP_DATAGRAM && w->len == 1200, "exactly 1200 bytes on the wire");
    before = f.wa.frame_count;
    CHECK(pigeon_datagram_send(&da, payload, 1161) == 0, "send 1161");
    CHECK(f.wa.frame_count == before + 2, "split in two");
    CHECK(f.wa.frames[before].len <= 1200 && f.wa.frames[before + 1].len <= 1200, "each within 1200");
    fixture_free(&f);
    PASS();
}

// Section 11.5: an open body whose name is invalid, correctly sealed with
// the stream key, aborts the session. The sender-side tests refuse to send
// such a name; this seals one by hand.
static void test_sealed_illegal_names_abort(void)
{
    TEST("streams: a correctly sealed open body with an illegal name aborts");
    struct { const char *what; uint8_t body[8]; size_t len; } cases[] = {
        { "length byte over the body",   { 5, 'a', 'b' },       3 },
        { "length byte under the body",  { 1, 'a', 'b' },       3 },
        { "zero-length name",            { 0 },                 1 },
        { "embedded NUL",                { 3, 'a', 0, 'b' },    4 },
        { "overlong UTF-8 NUL",          { 2, 0xC0, 0x80 },     3 },
        { "truncated UTF-8",             { 2, 'a', 0xE2 },      3 },
        { "unknown reserved name",       { 2, 0x00, 'x' },      3 },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        fixture f;
        CHECK(fixture_init(&f) == 0, "handshake");
        const uint64_t number = 40 + i;
        pigeon_record_cipher send, recv;
        CHECK(pigeon_record_stream_ciphers(f.sa->send_master, f.sa->recv_master,
                                           PIGEON_RECORD_ROLE_INITIATOR, number, &send, &recv) ==
              PIGEON_RECORD_OK, "ciphers");
        uint8_t frame[PIGEON_RECORD_OPEN_FRAME_MAX + 16];
        pigeon_record_put_le64(frame, number);
        size_t n = 0;
        CHECK(pigeon_record_seal(&send, PIGEON_RECORD_TYPE_DATA, cases[i].body, cases[i].len,
                                 frame + 8, sizeof(frame) - 8, &n) == PIGEON_RECORD_OK, "seal");
        CHECK(inject_stream(&f, frame, 8 + n) != NULL, cases[i].what);
        pigeon_stream *st = NULL;
        CHECK(pigeon_session_accept_next_stream(f.sb, &st) == PIGEON_ERR_PROTOCOL, cases[i].what);
        CHECK(st == NULL && pigeon_session_aborted(f.sb), "session aborted");
        fixture_free(&f);
    }
    PASS();
}

static void test_session_close(void)
{
    TEST("session close: verified primary close vs lost connection");
    fixture f;
    CHECK(fixture_init(&f) == 0, "handshake");
    CHECK(pigeon_session_close(f.sa) == 0, "close");
    CHECK(pigeon_session_close(f.sa) == 0, "idempotent");
    CHECK(pigeon_session_await_close(f.sb) == 0, "peer sees a clean close");
    CHECK(pigeon_session_await_close(f.sa) == PIGEON_ERR_SESSION_LOST,
          "no close from the responder: lost");
    fixture_free(&f);

    // A data record on the primary after confirmation aborts.
    CHECK(fixture_init(&f) == 0, "handshake");
    uint8_t rec[32];
    size_t n = 0;
    pigeon_record_cipher c = f.sa->primary_send;
    CHECK(pigeon_record_seal(&c, PIGEON_RECORD_TYPE_DATA, NULL, 0, rec, sizeof(rec), &n) == 0, "seal");
    f.wa.inner.send_on_stream(f.wa.inner.userdata, f.sa->primary, rec, n);
    CHECK(pigeon_session_await_close(f.sb) == PIGEON_ERR_PROTOCOL, "unexpected primary data");
    CHECK(pigeon_session_aborted(f.sb), "aborted");
    fixture_free(&f);
    PASS();
}

// --- Concurrency (run under ThreadSanitizer by make test-c-record) ---

#define CONC_THREADS 4
#define CONC_MESSAGES 15
#define CONC_OPENS 4

typedef struct {
    pigeon_stream *st;
    pigeon_datagram dg;
    pigeon_session *s;
    int id;
    int rc;
    pigeon_stream *opened[CONC_OPENS];
} conc_arg;

static void *conc_sender(void *p)
{
    conc_arg *a = p;
    for (int i = 0; i < CONC_MESSAGES && a->rc == 0; i++) {
        uint8_t msg[2] = { (uint8_t)a->id, (uint8_t)i };
        if (pigeon_stream_send(a->st, msg, 2) != 0) a->rc = -1;
        if (pigeon_datagram_send(&a->dg, msg, 2) != 0) a->rc = -2;
    }
    for (int i = 0; i < CONC_OPENS && a->rc == 0; i++) {
        if (pigeon_session_open_stream(a->s, "conc", &a->opened[i]) != 0) a->rc = -3;
    }
    return NULL;
}

static void test_concurrent_senders(void)
{
    TEST("concurrency: senders on one stream/datagram/open never share a value");
    fixture f;
    CHECK(fixture_init(&f) == 0, "handshake");
    pigeon_stream *a, *b;
    CHECK(open_pair(&f, "shared", &a, &b) == 0, "open");
    conc_arg args[CONC_THREADS];
    pthread_t tids[CONC_THREADS];
    for (int t = 0; t < CONC_THREADS; t++) {
        memset(&args[t], 0, sizeof(args[t]));
        args[t].st = a;
        args[t].s = f.sa;
        args[t].id = t;
        pigeon_session_get_datagram(f.sa, "ping", &args[t].dg);
        pthread_create(&tids[t], NULL, conc_sender, &args[t]);
    }
    for (int t = 0; t < CONC_THREADS; t++) pthread_join(tids[t], NULL);
    for (int t = 0; t < CONC_THREADS; t++) CHECK(args[t].rc == 0, "sender failed");

    // Every record verifies in order, and each thread's messages arrive
    // in that thread's order.
    int next[CONC_THREADS] = {0};
    uint8_t buf[8];
    for (int i = 0; i < CONC_THREADS * CONC_MESSAGES; i++) {
        CHECK(pigeon_stream_recv(b, buf, sizeof(buf)) == 2, "stream record");
        CHECK(buf[0] < CONC_THREADS && buf[1] == next[buf[0]], "per-thread order");
        next[buf[0]]++;
    }
    pigeon_datagram db;
    pigeon_session_get_datagram(f.sb, "ping", &db);
    pigeon_datagram_part part;
    int dgs = 0;
    while (pigeon_datagram_recv(&db, buf, sizeof(buf), &part) == 2) dgs++;
    CHECK(dgs == CONC_THREADS * CONC_MESSAGES, "every datagram accepted");
    CHECK(pigeon_session_datagrams_dropped(f.sb) == 0, "no sequence was reused");
    for (int i = 0; i < CONC_THREADS * CONC_OPENS; i++) {
        pigeon_stream *in = NULL;
        CHECK(pigeon_session_accept_incoming_stream(f.sb, "conc", &in) == 0, "concurrent open");
        pigeon_stream_free(in);
    }
    CHECK(!pigeon_session_aborted(f.sb), "no number was reused");
    for (int t = 0; t < CONC_THREADS; t++) {
        for (int i = 0; i < CONC_OPENS; i++) pigeon_stream_free(args[t].opened[i]);
    }
    pigeon_stream_free(a);
    pigeon_stream_free(b);
    fixture_free(&f);
    PASS();
}

int main(int argc, char **argv)
{
    if (sodium_init() < 0) return 1;
    bool only_concurrency = argc > 1 && strcmp(argv[1], "--concurrency") == 0;
    printf("pigeon v2 record layer tests\n");
    if (!only_concurrency) {
        test_kdf_matches_rfc5869();
        test_record_format_and_aad();
        test_tags_are_verified();
        test_record_forgery_does_not_disturb_next();
        test_record_counter_exhaustion();
        test_window_cases();
        test_window_edges();
        test_window_matches_model();
        test_names();
        test_session_requires_finished_handshake();
        test_key_confirmation();
        test_key_confirmation_tampered();
        test_same_name_unrelated_keystreams();
        test_open_frame_layout_and_no_plaintext();
        test_seen_stream_number_rejected();
        test_bad_stream_numbers();
        test_forged_open_record();
        test_close_truncation_reset();
        test_close_rules_abort();
        test_forged_stream_record_aborts();
        test_name_errors_send_nothing();
        test_reserved_name_is_reset();
        test_stream_exhaustion();
        test_datagram_roundtrip_and_split();
        test_datagram_replay_and_forgery();
        test_datagram_reordered_and_old();
        test_datagram_plaintext_rules();
        test_datagram_exhaustion();
        test_datagram_channels_interleaved();
        test_datagram_held_queue_bound();
        test_datagram_held_too_large();
        test_datagram_two_receivers_no_lost_wakeup();
        test_datagram_abort_wakes_receivers();
        test_early_datagrams_dropped();
        test_oversized_frame_aborts_session();
        test_empty_open_body();
        test_stream_ending_before_first_frame();
        test_default_max_datagram_payload();
        test_sealed_illegal_names_abort();
        test_session_close();
    }
    for (int i = 0; i < (only_concurrency ? 20 : 1); i++) test_concurrent_senders();
    if (only_concurrency) { // the two-thread datagram receivers, under ThreadSanitizer
        test_datagram_two_receivers_no_lost_wakeup();
        test_datagram_abort_wakes_receivers();
    }
    printf("\n%d/%d tests passed\n", tests_passed, tests_run);
    return tests_passed == tests_run ? 0 : 1;
}
