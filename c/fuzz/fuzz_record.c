// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// The v2 record layer (docs/protocol-v2.md sections 11 and 12) with a
// fixed key: stream records, the stream-open frame with the
// seen-stream-number window, and datagrams with the 64-entry replay
// window. Built with the fuzzing-only identity cipher (fuzz_common.h),
// so mutated records get past the tag into the type, body, name and
// datagram-header checks.
//
// Input: [mode u8] then chunks [len u16 LE][bytes]. Mode % 4: 0 = stream
// records, 1 = first frames, 2 = datagrams, 3 = name and UTF-8 checks
// against an independent reference. Beyond memory safety each
// mode checks the layer's invariants against a reference: counters move
// by one per accepted record, and a number or sequence is never accepted
// twice (models of sections 11.6 and 12.4).

#include "fuzz_common.h"

#define FUZZ_CHUNK_MAX 2048
#define FUZZ_MODEL_MAX 4096

static uint8_t g_key[PIGEON_RECORD_KEY_LEN];

int LLVMFuzzerInitialize(int *argc, char ***argv)
{
    (void)argc; (void)argv;
    if (sodium_init() < 0) abort();
    memset(g_key, 0x42, sizeof(g_key));
    return 0;
}

// Copies the next chunk to the heap so ASan sees reads past its end.
static uint8_t *next_chunk(fuzz_cursor *c, size_t *len)
{
    if (fc_left(c) < 2) return NULL;
    size_t want = fc_u16(c);
    if (want > FUZZ_CHUNK_MAX) want = FUZZ_CHUNK_MAX;
    size_t got = 0;
    const uint8_t *p = fc_take(c, want, &got);
    uint8_t *b = (uint8_t *)malloc(got > 0 ? got : 1);
    if (!b) abort();
    if (got > 0) memcpy(b, p, got);
    *len = got;
    return b;
}

// A reference set of accepted numbers.
typedef struct {
    uint64_t v[FUZZ_MODEL_MAX];
    size_t   n;
} model_set;

static bool model_has(const model_set *m, uint64_t q)
{
    for (size_t i = 0; i < m->n; i++) if (m->v[i] == q) return true;
    return false;
}

static void model_add(model_set *m, uint64_t q)
{
    if (m->n < FUZZ_MODEL_MAX) m->v[m->n++] = q;
}

static void streams(fuzz_cursor *c)
{
    pigeon_record_cipher rc;
    memcpy(rc.key, g_key, sizeof(g_key));
    rc.counter = fc_u8(c) == 0xff ? PIGEON_RECORD_COUNTER_RESERVED - 2 : 0;
    uint8_t out[FUZZ_CHUNK_MAX];
    size_t len = 0;
    uint8_t *rec;
    while ((rec = next_chunk(c, &len)) != NULL) {
        size_t cap = len > 8 && (rec[len - 1] & 1) ? 4 : sizeof(out);
        uint64_t before = rc.counter;
        uint8_t type = 0;
        size_t pl = 0;
        int rv = pigeon_record_open(&rc, rec, len, &type, out, cap, &pl);
        if (rv == PIGEON_RECORD_OK) {
            FUZZ_ASSERT(rc.counter == before + 1);
            FUZZ_ASSERT(type == PIGEON_RECORD_TYPE_DATA || type == PIGEON_RECORD_TYPE_CLOSE);
            FUZZ_ASSERT(pl == len - PIGEON_RECORD_OVERHEAD && pl <= cap);
            // Seal it back: the identity cipher must reproduce the record.
            pigeon_record_cipher sc = {.counter = before};
            memcpy(sc.key, g_key, sizeof(g_key));
            uint8_t again[FUZZ_CHUNK_MAX + PIGEON_RECORD_OVERHEAD];
            size_t n = 0;
            FUZZ_ASSERT(pigeon_record_seal(&sc, type, out, pl, again, sizeof(again), &n) == PIGEON_RECORD_OK);
            FUZZ_ASSERT(n == len && memcmp(again + 1, rec + 1, pl) == 0);
        } else {
            FUZZ_ASSERT(rc.counter == before);
        }
        free(rec);
    }
}

static void first_frames(fuzz_cursor *c)
{
    static model_set seen;
    seen.n = 0;
    pigeon_record_window w;
    pigeon_record_window_init(&w, PIGEON_RECORD_STREAM_NUMBER_WINDOW);
    size_t len = 0;
    uint8_t *frame;
    while ((frame = next_chunk(c, &len)) != NULL) {
        uint64_t number = 0;
        if (pigeon_record_open_frame_number(frame, len, &number) == PIGEON_RECORD_OK) {
            pigeon_record_cipher rc = {.counter = 0};
            memcpy(rc.key, g_key, sizeof(g_key));
            uint8_t name[PIGEON_RECORD_NAME_MAX];
            size_t name_len = 0;
            bool fresh = pigeon_record_window_check(&w, number);
            if (fresh) {
                int rv = pigeon_record_open_frame_open(&rc, frame, len, name, &name_len);
                if (rv == PIGEON_RECORD_OK) {
                    FUZZ_ASSERT(name_len >= 1 && name_len <= PIGEON_RECORD_NAME_MAX);
                    FUZZ_ASSERT(pigeon_record_app_name_valid(name, name_len) ||
                                pigeon_record_reserved_name(name, name_len));
                    FUZZ_ASSERT(pigeon_record_window_commit(&w, number));
                    FUZZ_ASSERT(!model_has(&seen, number)); // never accepted twice
                    model_add(&seen, number);
                    FUZZ_ASSERT(!pigeon_record_window_check(&w, number));
                }
            } else if (number != PIGEON_RECORD_COUNTER_RESERVED && number <= w.top &&
                       w.top - number < PIGEON_RECORD_STREAM_NUMBER_WINDOW) {
                // Inside the window and refused: it was accepted before.
                FUZZ_ASSERT(model_has(&seen, number) || seen.n == FUZZ_MODEL_MAX);
            }
        }
        free(frame);
    }
}

static void datagrams(fuzz_cursor *c)
{
    static model_set accepted;
    accepted.n = 0;
    pigeon_record_window w;
    pigeon_record_window_init(&w, PIGEON_RECORD_DATAGRAM_WINDOW);
    uint8_t out[FUZZ_CHUNK_MAX];
    size_t len = 0;
    uint8_t *dg;
    while ((dg = next_chunk(c, &len)) != NULL) {
        size_t cap = len > 8 && (dg[len - 1] & 1) ? 4 : sizeof(out);
        pigeon_record_window before = w;
        pigeon_record_datagram_header h;
        size_t cl = 0;
        int rv = pigeon_record_datagram_open(g_key, &w, dg, len, &h, out, cap, &cl);
        if (rv == PIGEON_RECORD_OK) {
            uint64_t q = pigeon_record_get_le64(dg);
            FUZZ_ASSERT(!model_has(&accepted, q)); // the replay window's one job
            model_add(&accepted, q);
            FUZZ_ASSERT(h.channel_id != 0 && h.total >= 1 && h.index < h.total);
            FUZZ_ASSERT(h.total != 1 || (h.index == 0 && h.msg_id == 0));
            FUZZ_ASSERT(cl == len - PIGEON_RECORD_DATAGRAM_OVERHEAD && cl <= cap);
        } else if (rv == PIGEON_RECORD_ERR_REPLAY || rv == PIGEON_RECORD_ERR_AUTH ||
                   rv == PIGEON_RECORD_ERR_ARGUMENT) {
            // Rejected before the tag verified: the window is unchanged.
            FUZZ_ASSERT(memcmp(&before, &w, sizeof(w)) == 0);
        }
        free(dg);
    }
}

// An independent strict UTF-8 check (RFC 3629, Table 3-7 of the Unicode
// standard), written differently from record.c: by byte-range tables.
static bool ref_utf8(const uint8_t *s, size_t n)
{
    size_t i = 0;
    while (i < n) {
        uint8_t b = s[i];
        size_t need;
        uint8_t lo = 0x80, hi = 0xBF; // range of the first continuation byte
        if (b <= 0x7F) { i++; continue; }
        else if (b >= 0xC2 && b <= 0xDF) need = 1;
        else if (b == 0xE0) { need = 2; lo = 0xA0; }
        else if (b == 0xED) { need = 2; hi = 0x9F; }
        else if (b >= 0xE1 && b <= 0xEF) need = 2;
        else if (b == 0xF0) { need = 3; lo = 0x90; }
        else if (b == 0xF4) { need = 3; hi = 0x8F; }
        else if (b >= 0xF1 && b <= 0xF3) need = 3;
        else return false;
        if (n - i <= need) return false;
        if (s[i + 1] < lo || s[i + 1] > hi) return false;
        for (size_t k = 2; k <= need; k++) {
            if (s[i + k] < 0x80 || s[i + k] > 0xBF) return false;
        }
        i += need + 1;
    }
    return true;
}

static void names(fuzz_cursor *c)
{
    size_t len = 0;
    uint8_t *b;
    while ((b = next_chunk(c, &len)) != NULL) {
        bool ref = ref_utf8(b, len);
        FUZZ_ASSERT(pigeon_record_utf8_valid(b, len) == ref);
        bool app = len >= PIGEON_RECORD_NAME_MIN && len <= PIGEON_RECORD_NAME_MAX && ref &&
                   memchr(b, 0, len) == NULL;
        FUZZ_ASSERT(pigeon_record_app_name_valid(b, len) == app);
        // A reserved name starts with 0x00, an application name never does.
        FUZZ_ASSERT(!(app && pigeon_record_reserved_name(b, len)));
        free(b);
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    fuzz_cursor c = {data, size, 0};
    switch (fc_u8(&c) % 4) {
    case 0: streams(&c); break;
    case 1: first_frames(&c); break;
    case 2: datagrams(&c); break;
    default: names(&c); break;
    }
    return 0;
}
