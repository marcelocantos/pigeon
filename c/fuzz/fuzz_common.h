// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Shared pieces of the libFuzzer harnesses (🎯T73.12): an input cursor,
// fixed keys, and a scripted in-memory transport whose inbound frames
// come from the fuzz input.
//
// Every harness is built from the amalgamation (dist/pigeon.c) with
// -fsanitize=fuzzer,address,undefined, FUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION
// and PIGEON_FUZZ_UNSAFE_ACCEPT_ANY_TAG, so the AEAD is an identity cipher
// that accepts any tag (record.c) and the parsers behind authentication
// are reachable. See `make fuzz`.

#ifndef PIGEON_FUZZ_COMMON_H
#define PIGEON_FUZZ_COMMON_H

#include "pigeon.h"
#include "record_internal.h"
#include "session_internal.h"

#include <sodium.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

// PIGEON_FUZZ_REAL_CIPHER builds the same harnesses against the cipher
// that ships, for scripts/fuzz-coverage.py: the corpus then fails
// authentication, and what it still reaches is the product's own
// pre-authentication coverage. Never a fuzzing build.
#if !defined(PIGEON_FUZZ_UNSAFE_ACCEPT_ANY_TAG) && !defined(PIGEON_FUZZ_REAL_CIPHER)
#error "the harnesses expect the fuzzing-only identity cipher"
#endif

// A finding the sanitizers would not see on their own (a broken
// round trip or invariant): crash so libFuzzer records the input.
#define FUZZ_ASSERT(cond) do { if (!(cond)) __builtin_trap(); } while (0)

// --- Input cursor ---

typedef struct {
    const uint8_t *data;
    size_t         len;
    size_t         pos;
} fuzz_cursor;

static inline size_t fc_left(const fuzz_cursor *c) { return c->len - c->pos; }

static inline uint8_t fc_u8(fuzz_cursor *c)
{
    return c->pos < c->len ? c->data[c->pos++] : 0;
}

static inline uint16_t fc_u16(fuzz_cursor *c)
{
    uint16_t lo = fc_u8(c);
    uint16_t hi = fc_u8(c);
    return (uint16_t)(lo | (uint16_t)(hi << 8));
}

// Takes up to n bytes; *got says how many.
static inline const uint8_t *fc_take(fuzz_cursor *c, size_t n, size_t *got)
{
    size_t k = n < fc_left(c) ? n : fc_left(c);
    const uint8_t *p = c->data + c->pos;
    c->pos += k;
    *got = k;
    return p;
}

// --- Fixed keys ---
//
// Deterministic X25519 key pairs so every run sees the same identities.

static inline void fuzz_keypair(pigeon_keypair *kp, uint8_t seed)
{
    uint8_t priv[32];
    for (size_t i = 0; i < sizeof(priv); i++) priv[i] = (uint8_t)(seed + i);
    if (pigeon_keypair_from_private(kp, priv) != 0) __builtin_trap();
}

// --- Scripted transport ---
//
// The input is a sequence of events, each [tag u8][len u16 LE][len bytes]:
//
//   tag & 3 == 0   a frame on the primary stream
//   tag & 3 == 1   a frame on peer-opened stream (tag >> 2) % FT_PEER_STREAMS;
//                  the first frame of a stream queues it for accept
//   tag & 3 == 2   a datagram
//   tag & 3 == 3   the end of stream (tag >> 2) % (FT_PEER_STREAMS + 1)
//                  (index 0 is the primary); tag bit 0x20 makes it a length
//                  prefix over 1 MiB, else bit 0x10 a reset, else a clean end
//
// Frames are parsed up front into per-stream queues; a read pops the
// next frame and, when the queue is empty, reports the stream's end
// (FIN, reset, or a failure when the script ends without either).
// Everything the code under test sends is discarded.

#define FT_PEER_STREAMS 6
#define FT_LOCAL_STREAMS 8
#define FT_MAX_FRAMES 64
#define FT_MAX_DATAGRAMS 64
#define FT_FRAME_MAX 4096

typedef struct {
    const uint8_t *data;
    size_t         len;
    size_t         after;   // datagrams: primary frames scripted before it
    bool           dropped; // datagrams: discarded at key confirmation
} ft_frame;

typedef struct {
    ft_frame frames[FT_MAX_FRAMES];
    size_t   count;
    size_t   next;
    int      end; // 0: none scripted (read fails), PIGEON_TRANSPORT_STREAM_END, -1 (reset),
                  // or PIGEON_TRANSPORT_FRAME_TOO_LARGE (a length prefix over 1 MiB)
    bool     seen;
    bool     write_closed;
    bool     reset;
} ft_stream;

typedef struct {
    ft_stream primary;
    ft_stream peer[FT_PEER_STREAMS];
    int       accept_order[FT_PEER_STREAMS];
    size_t    accept_count;
    size_t    accept_next;
    ft_stream local[FT_LOCAL_STREAMS];
    size_t    local_count;
    ft_frame  datagrams[FT_MAX_DATAGRAMS];
    size_t    datagram_count;
    size_t    datagram_next;
    size_t    sent_frames;
    size_t    sent_bytes;
} fuzz_transport;

static inline void ft_push(ft_stream *s, const uint8_t *p, size_t n)
{
    if (s->count < FT_MAX_FRAMES) {
        s->frames[s->count].data = p;
        s->frames[s->count].len = n;
        s->count++;
    }
}

static inline void ft_parse(fuzz_transport *t, fuzz_cursor *c)
{
    memset(t, 0, sizeof(*t));
    while (fc_left(c) >= 3) {
        uint8_t tag = fc_u8(c);
        size_t want = fc_u16(c);
        if (want > FT_FRAME_MAX) want = FT_FRAME_MAX;
        size_t got = 0;
        const uint8_t *p = fc_take(c, want, &got);
        switch (tag & 3) {
        case 0:
            ft_push(&t->primary, p, got);
            break;
        case 1: {
            int k = (tag >> 2) % FT_PEER_STREAMS;
            if (!t->peer[k].seen) {
                t->peer[k].seen = true;
                t->accept_order[t->accept_count++] = k;
            }
            ft_push(&t->peer[k], p, got);
            break;
        }
        case 2:
            if (t->datagram_count < FT_MAX_DATAGRAMS) {
                t->datagrams[t->datagram_count].data = p;
                t->datagrams[t->datagram_count].len = got;
                t->datagrams[t->datagram_count].after = t->primary.count;
                t->datagram_count++;
            }
            break;
        default: {
            int k = (tag >> 2) % (FT_PEER_STREAMS + 1);
            ft_stream *s = k == 0 ? &t->primary : &t->peer[k - 1];
            s->end = (tag & 0x20) ? PIGEON_TRANSPORT_FRAME_TOO_LARGE
                   : (tag & 0x10) ? -1 : PIGEON_TRANSPORT_STREAM_END;
            break;
        }
        }
    }
}

static inline ft_stream *ft_stream_of(pigeon_stream_handle *h) { return (ft_stream *)h; }

static int ft_open_stream(void *ud, pigeon_stream_handle **out)
{
    fuzz_transport *t = (fuzz_transport *)ud;
    if (t->local_count >= FT_LOCAL_STREAMS) return -1;
    ft_stream *s = &t->local[t->local_count++];
    memset(s, 0, sizeof(*s));
    s->end = PIGEON_TRANSPORT_STREAM_END;
    *out = (pigeon_stream_handle *)s;
    return 0;
}

static int ft_accept_stream(void *ud, pigeon_stream_handle **out)
{
    fuzz_transport *t = (fuzz_transport *)ud;
    if (t->accept_next >= t->accept_count) return -1;
    *out = (pigeon_stream_handle *)&t->peer[t->accept_order[t->accept_next++]];
    return 0;
}

static int ft_send_on_stream(void *ud, pigeon_stream_handle *h, const uint8_t *data, size_t len)
{
    fuzz_transport *t = (fuzz_transport *)ud;
    ft_stream *s = ft_stream_of(h);
    if (!s || s->write_closed || s->reset) return -1;
    if (len > PIGEON_MAX_MSG || (len > 0 && !data)) __builtin_trap(); // the core never sends more
    t->sent_frames++;
    t->sent_bytes += len;
    return 0;
}

static int ft_recv_on_stream(void *ud, pigeon_stream_handle *h, uint8_t *buf, size_t cap, size_t *out_len)
{
    (void)ud;
    ft_stream *s = ft_stream_of(h);
    if (!s || s->reset) return -1;
    if (s->next >= s->count) return s->end == 0 ? -1 : s->end;
    ft_frame *f = &s->frames[s->next++];
    if (f->len > cap) return -1; // a real transport refuses a frame over the caller's cap
    if (f->len > 0) memcpy(buf, f->data, f->len);
    *out_len = f->len;
    return 0;
}

static int ft_close_stream(void *ud, pigeon_stream_handle *h)
{
    (void)ud;
    ft_stream *s = ft_stream_of(h);
    if (!s) return -1;
    s->write_closed = true;
    return 0;
}

static int ft_reset_stream(void *ud, pigeon_stream_handle *h)
{
    (void)ud;
    ft_stream *s = ft_stream_of(h);
    if (!s) return -1;
    s->reset = true;
    return 0;
}

static int ft_send_datagram(void *ud, const uint8_t *data, size_t len)
{
    fuzz_transport *t = (fuzz_transport *)ud;
    if (len > 0 && !data) __builtin_trap();
    t->sent_frames++;
    t->sent_bytes += len;
    return 0;
}

static int ft_recv_datagram(void *ud, uint8_t *buf, size_t cap, size_t *out_len)
{
    fuzz_transport *t = (fuzz_transport *)ud;
    while (t->datagram_next < t->datagram_count && t->datagrams[t->datagram_next].dropped) {
        t->datagram_next++;
    }
    if (t->datagram_next >= t->datagram_count) return -1;
    ft_frame *f = &t->datagrams[t->datagram_next++];
    if (f->len > cap) return -1;
    if (f->len > 0) memcpy(buf, f->data, f->len);
    *out_len = f->len;
    return 0;
}

// The responder's key confirmation (section 7): datagrams scripted before
// the primary frame it has just read (the confirm record) are dropped;
// those scripted after it arrive once the session exists.
static void ft_discard_datagrams(void *ud)
{
    fuzz_transport *t = (fuzz_transport *)ud;
    for (size_t i = t->datagram_next; i < t->datagram_count; i++) {
        if (t->datagrams[i].after < t->primary.next) t->datagrams[i].dropped = true;
    }
}

// The pairing responder's expiry bound (section 8.3): the scripted
// transport never blocks, so the bound is accepted and never fires.
static int ft_set_read_cap(void *ud, uint32_t timeout_ms)
{
    (void)ud;
    (void)timeout_ms;
    return 0;
}

static inline void ft_vtable(pigeon_transport *vt, fuzz_transport *t)
{
    memset(vt, 0, sizeof(*vt));
    vt->userdata = t;
    vt->open_stream = ft_open_stream;
    vt->accept_stream = ft_accept_stream;
    vt->send_on_stream = ft_send_on_stream;
    vt->recv_on_stream = ft_recv_on_stream;
    vt->close_stream = ft_close_stream;
    vt->reset_stream = ft_reset_stream;
    vt->send_datagram = ft_send_datagram;
    vt->recv_datagram = ft_recv_datagram;
    vt->discard_datagrams = ft_discard_datagrams;
    vt->set_read_cap = ft_set_read_cap;
}

// --- After a handshake: drive the session's record layer ---
//
// Accepts every peer-opened stream the script carries and reads each to
// its end, opens and writes a stream, reads datagrams until the script
// runs out, then waits for the primary close record.

#define FUZZ_DG_CHANNEL_A 1
#define FUZZ_DG_CHANNEL_B 7

static const pigeon_dgchannel_def k_fuzz_datagrams[] = {
    {.name = "a", .channel_id = FUZZ_DG_CHANNEL_A},
    {.name = "b", .channel_id = FUZZ_DG_CHANNEL_B},
};
#define FUZZ_DG_COUNT (sizeof(k_fuzz_datagrams) / sizeof(k_fuzz_datagrams[0]))

static inline void fuzz_drive_session(pigeon_session *s, uint8_t knobs)
{
    // A small receive buffer now and then exercises PIGEON_ERR_TOO_LARGE.
    size_t cap = (knobs & 1) ? 8 : FT_FRAME_MAX;
    uint8_t *buf = (uint8_t *)malloc(FT_FRAME_MAX);
    if (!buf) return;
    // Library streams (reserved 0x00 names, section 11.5): a binding that
    // opts in sees them from accept_next_stream and accept_library_stream.
    if (knobs & 8) pigeon_session_set_deliver_library_streams(s, true);
    for (int i = 0; i < FT_PEER_STREAMS + 1; i++) {
        pigeon_stream *st = NULL;
        int rv = (knobs & 2) && i == 0 ? pigeon_session_accept_incoming_stream(s, "chat", &st)
                                       : pigeon_session_accept_next_stream(s, &st);
        if (rv != PIGEON_OK || !st) break;
        FUZZ_ASSERT(pigeon_stream_name(st) != NULL);
        for (int k = 0; k < FT_MAX_FRAMES + 1; k++) {
            int n = pigeon_stream_recv(st, buf, cap);
            if (n < 0) break;
            FUZZ_ASSERT((size_t)n <= cap);
        }
        if (knobs & 4) (void)pigeon_stream_close_write(st);
        else (void)pigeon_stream_reset(st);
        pigeon_stream_free(st);
    }
    if (knobs & 8) {
        static const uint8_t k_lan[] = "\0pigeon.lan";
        pigeon_stream *lib = NULL;
        if (pigeon_session_accept_library_stream(s, k_lan, sizeof(k_lan) - 1, &lib) == PIGEON_OK && lib) {
            size_t nl = 0;
            const uint8_t *nb = pigeon_stream_name_bytes(lib, &nl);
            FUZZ_ASSERT(nb != NULL && nl == sizeof(k_lan) - 1 && memcmp(nb, k_lan, nl) == 0);
            for (int k = 0; k < FT_MAX_FRAMES + 1; k++) {
                int n = pigeon_stream_recv(lib, buf, cap);
                if (n < 0) break;
            }
            pigeon_stream_free(lib);
        }
        static const uint8_t k_goaway[] = "\0pigeon.goaway";
        if (pigeon_session_open_library_stream(s, k_goaway, sizeof(k_goaway) - 1, &lib) == PIGEON_OK && lib) {
            pigeon_stream_free(lib);
        }
        FUZZ_ASSERT(pigeon_session_open_library_stream(s, (const uint8_t *)"chat", 4, &lib) ==
                    PIGEON_ERR_NAME);
    }
    pigeon_stream *mine = NULL;
    if (pigeon_session_open_stream(s, "mine", &mine) == PIGEON_OK) {
        (void)pigeon_stream_send(mine, (const uint8_t *)"hello", 5);
        (void)pigeon_stream_close_write(mine);
        pigeon_stream_free(mine);
    }
    pigeon_datagram dg;
    if (knobs & 16) {
        // Any declared channel (the bindings' receive path).
        for (int k = 0; k < FT_MAX_DATAGRAMS + 1; k++) {
            uint64_t channel = 0;
            pigeon_datagram_part part;
            int n = pigeon_session_datagram_recv_any(s, buf, cap, &channel, &part);
            if (n < 0 && n != PIGEON_ERR_TOO_LARGE) break;
            if (n >= 0) {
                FUZZ_ASSERT((size_t)n <= cap);
                FUZZ_ASSERT(channel == FUZZ_DG_CHANNEL_A || channel == FUZZ_DG_CHANNEL_B);
                FUZZ_ASSERT(part.total >= 1 && part.index < part.total);
            }
        }
    } else if (pigeon_session_get_datagram(s, "a", &dg) == PIGEON_OK) {
        (void)pigeon_datagram_send(&dg, (const uint8_t *)"x", 1);
        // Channel a, then channel b: the receive of one never consumes the
        // other's datagrams, so b still finds what a drew past (🎯T97.14).
        static const char *const k_channels[] = {"a", "b"};
        for (size_t c = 0; c < 2; c++) {
            if (pigeon_session_get_datagram(s, k_channels[c], &dg) != PIGEON_OK) break;
            for (int k = 0; k < FT_MAX_DATAGRAMS + 1; k++) {
                pigeon_datagram_part part;
                int n = pigeon_datagram_recv(&dg, buf, cap, &part);
                FUZZ_ASSERT(n != PIGEON_ERR_WRONG_CHANNEL); // never returned any more
                if (n < 0 && n != PIGEON_ERR_TOO_LARGE) break;
                if (n >= 0) {
                    FUZZ_ASSERT((size_t)n <= cap);
                    FUZZ_ASSERT(part.total >= 1 && part.index < part.total);
                }
            }
        }
    }
    (void)pigeon_session_datagrams_dropped(s);
    (void)pigeon_session_await_close(s);
    (void)pigeon_session_close(s);
    free(buf);
}

#endif // PIGEON_FUZZ_COMMON_H
