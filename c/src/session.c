// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// The v2 session object: streams and datagrams on the record layer
// (docs/protocol-v2.md sections 7, 11-14). A session is built only from
// a finished Noise handshake (pigeon_session_new) and always encrypts:
// there is no key-less mode.

#include "pigeon/pigeon.h"
#include "pigeon/noise.h"
#include "noise_internal.h"
#include "record_internal.h"
#include "session_internal.h"

#include <sodium.h>
#include <stdlib.h>
#include <string.h>

// MaxDatagramPayload (section 12.6).
#define SESSION_DEFAULT_MAX_DATAGRAM_PAYLOAD 1200

// Message IDs group the parts of a split datagram; 0 marks a whole one.
#define SESSION_FIRST_MSG_ID 1

// The confirm record (section 7) is a data record with an empty body.
#define SESSION_CONFIRM_FRAME_LEN PIGEON_RECORD_OVERHEAD

// Every received stream frame lands in a buffer this size.
#define SESSION_FRAME_CAP PIGEON_MAX_MSG

// Datagrams up to this size are read from the transport.
#define SESSION_DATAGRAM_CAP (PIGEON_MAX_MSG + PIGEON_RECORD_DATAGRAM_OVERHEAD)

// --- Held datagram parts (section 12.5) ---
//
// A receive of one channel that draws another channel's datagram keeps it
// for that channel's receive instead of consuming it. Every function here
// runs with dg_recv_mu held.

static void dg_part_free(pigeon_dg_part *p)
{
    sodium_memzero(p->data, p->len);
    free(p);
}

// Frees every held part. Called with dg_recv_mu held.
static void dg_queue_clear(pigeon_session *s)
{
    pigeon_dg_part *p = s->dg_queue_head;
    while (p) {
        pigeon_dg_part *next = p->next;
        dg_part_free(p);
        p = next;
    }
    s->dg_queue_head = NULL;
    s->dg_queue_tail = NULL;
}

// Unlinks the held part after `prev` (the head when prev is NULL).
static pigeon_dg_part *dg_queue_unlink(pigeon_session *s, pigeon_dg_part *prev)
{
    pigeon_dg_part *p = prev ? prev->next : s->dg_queue_head;
    if (prev) prev->next = p->next;
    else s->dg_queue_head = p->next;
    if (s->dg_queue_tail == p) s->dg_queue_tail = prev;
    p->next = NULL;
    return p;
}

// Holds a verified part of another channel. When that channel already
// holds PIGEON_SESSION_DATAGRAM_QUEUE parts the oldest is dropped, the
// way a full transport queue drops its oldest; a dropped part is counted.
static void dg_queue_put(pigeon_session *s, const pigeon_record_datagram_header *hdr,
                         const uint8_t *chunk, size_t len)
{
    pigeon_dg_part *p = (pigeon_dg_part *)malloc(sizeof(*p) + len);
    if (!p) {
        atomic_fetch_add(&s->dg_dropped, 1);
        return;
    }
    p->next = NULL;
    p->hdr = *hdr;
    p->len = len;
    if (len > 0) memcpy(p->data, chunk, len);

    size_t held = 0;
    pigeon_dg_part *oldest_prev = NULL;
    bool have_oldest = false;
    pigeon_dg_part *prev = NULL;
    for (pigeon_dg_part *q = s->dg_queue_head; q; prev = q, q = q->next) {
        if (q->hdr.channel_id != hdr->channel_id) continue;
        if (!have_oldest) {
            have_oldest = true;
            oldest_prev = prev;
        }
        held++;
    }
    if (held >= PIGEON_SESSION_DATAGRAM_QUEUE) {
        dg_part_free(dg_queue_unlink(s, oldest_prev));
        atomic_fetch_add(&s->dg_dropped, 1);
    }
    if (s->dg_queue_tail) s->dg_queue_tail->next = p;
    else s->dg_queue_head = p;
    s->dg_queue_tail = p;
}

// --- Abort (section 14) ---

// Marks the session aborted, wipes every session-level key and closes
// the connection with application error 0x1 through the transport's
// abort hook. Callers must not hold any session lock. Stream keys are
// wiped by each stream the next time it is used, and by
// pigeon_stream_free.
static void session_abort(pigeon_session *s)
{
    if (atomic_exchange(&s->aborted, true)) return;
    if (s->transport.abort) s->transport.abort(s->transport.userdata, PIGEON_ABORT_ERROR_CODE);
    pthread_mutex_lock(&s->masters_mu);
    sodium_memzero(s->send_master, sizeof(s->send_master));
    sodium_memzero(s->recv_master, sizeof(s->recv_master));
    pthread_mutex_unlock(&s->masters_mu);
    pthread_mutex_lock(&s->primary_send_mu);
    pigeon_record_cipher_wipe(&s->primary_send);
    pthread_mutex_unlock(&s->primary_send_mu);
    pthread_mutex_lock(&s->primary_recv_mu);
    pigeon_record_cipher_wipe(&s->primary_recv);
    pthread_mutex_unlock(&s->primary_recv_mu);
    pthread_mutex_lock(&s->dg_send_mu);
    sodium_memzero(s->dg_send_key, sizeof(s->dg_send_key));
    pthread_mutex_unlock(&s->dg_send_mu);
    pthread_mutex_lock(&s->dg_recv_mu);
    sodium_memzero(s->dg_recv_key, sizeof(s->dg_recv_key));
    dg_queue_clear(s);
    pthread_cond_broadcast(&s->dg_cv); // a receiver waiting for the reader sees the abort
    pthread_mutex_unlock(&s->dg_recv_mu);
}

static bool session_is_aborted(const pigeon_session *s)
{
    return atomic_load(&((pigeon_session *)s)->aborted);
}

// Maps a record-layer failure on a reliable stream to the public code.
// Every such failure aborts the session (sections 11.8 and 14).
static int stream_failure_code(int record_status)
{
    switch (record_status) {
    case PIGEON_RECORD_ERR_AUTH:      return PIGEON_ERR_AUTH;
    case PIGEON_RECORD_ERR_EXHAUSTED: return PIGEON_ERR_EXHAUSTED;
    default:                          return PIGEON_ERR_PROTOCOL;
    }
}

// --- Streams ---

static pigeon_stream *stream_alloc(pigeon_session *s, pigeon_stream_handle *handle,
                                   uint8_t opener_role, uint64_t number)
{
    pigeon_stream *st = (pigeon_stream *)calloc(1, sizeof(*st));
    if (!st) return NULL;
    st->session = s;
    st->handle = handle;
    st->opener_role = opener_role;
    st->number = number;
    atomic_init(&st->reset, false);
    pthread_mutex_init(&st->send_mu, NULL);
    pthread_mutex_init(&st->recv_mu, NULL);
    return st;
}

static void stream_destroy(pigeon_stream *st)
{
    pigeon_record_cipher_wipe(&st->send);
    pigeon_record_cipher_wipe(&st->recv);
    pthread_mutex_destroy(&st->send_mu);
    pthread_mutex_destroy(&st->recv_mu);
    sodium_memzero(st, sizeof(*st));
    free(st);
}

// Derives both directions of stream (opener_role, number) from the
// session masters.
static int stream_derive(pigeon_session *s, pigeon_stream *st)
{
    int rv = PIGEON_ERR_ABORTED;
    pthread_mutex_lock(&s->masters_mu);
    if (!session_is_aborted(s)) {
        rv = pigeon_record_stream_ciphers(s->send_master, s->recv_master,
                                          st->opener_role, st->number,
                                          &st->send, &st->recv) == PIGEON_RECORD_OK
                 ? PIGEON_OK : PIGEON_ERR;
    }
    pthread_mutex_unlock(&s->masters_mu);
    return rv;
}

static void transport_reset(pigeon_session *s, pigeon_stream_handle *h)
{
    if (s->transport.reset_stream) {
        (void)s->transport.reset_stream(s->transport.userdata, h);
    } else if (s->transport.close_stream) {
        (void)s->transport.close_stream(s->transport.userdata, h);
    }
}

// The core is done with h: let the transport recycle it.
static void transport_release(pigeon_session *s, pigeon_stream_handle *h)
{
    if (s->transport.release_stream && h) s->transport.release_stream(s->transport.userdata, h);
}

// Resets a peer stream the session will not deliver, and releases it.
static void transport_discard(pigeon_session *s, pigeon_stream_handle *h)
{
    transport_reset(s, h);
    transport_release(s, h);
}

static size_t bounded_name_len(const char *name)
{
    size_t n = 0;
    while (n <= PIGEON_MAX_STREAM_NAME_LEN && name[n] != '\0') n++;
    return n;
}

const char *pigeon_stream_name(const pigeon_stream *st)
{
    return st ? st->name : NULL;
}

// Opens stream N = the next number with the given (already validated)
// name and writes its first frame (section 11.5).
static int session_open(pigeon_session *s, const uint8_t *name, size_t name_len,
                        pigeon_stream **out_stream)
{
    if (!s->transport.open_stream || !s->transport.send_on_stream) return PIGEON_ERR;
    if (session_is_aborted(s)) return PIGEON_ERR_ABORTED;

    pthread_mutex_lock(&s->open_mu);
    if (s->next_stream_number == PIGEON_RECORD_COUNTER_RESERVED) {
        pthread_mutex_unlock(&s->open_mu);
        return PIGEON_ERR_EXHAUSTED;
    }
    pigeon_stream_handle *h = NULL;
    if (s->transport.open_stream(s->transport.userdata, &h) != 0) {
        pthread_mutex_unlock(&s->open_mu);
        return PIGEON_ERR;
    }
    pigeon_stream *st = stream_alloc(s, h, s->role, s->next_stream_number);
    if (!st) {
        transport_discard(s, h);
        pthread_mutex_unlock(&s->open_mu);
        return PIGEON_ERR;
    }
    s->next_stream_number++;
    memcpy(st->name, name, name_len);
    st->name[name_len] = '\0';
    st->name_len = name_len;

    int rv = stream_derive(s, st);
    uint8_t frame[PIGEON_RECORD_OPEN_FRAME_MAX];
    size_t frame_len = 0;
    if (rv == PIGEON_OK &&
        pigeon_record_open_frame_seal(&st->send, st->number, name, name_len,
                                      frame, sizeof(frame), &frame_len) != PIGEON_RECORD_OK) {
        rv = PIGEON_ERR;
    }
    if (rv == PIGEON_OK &&
        s->transport.send_on_stream(s->transport.userdata, h, frame, frame_len) != 0) {
        rv = PIGEON_ERR;
    }
    pthread_mutex_unlock(&s->open_mu);

    if (rv != PIGEON_OK) {
        transport_discard(s, h);
        stream_destroy(st);
        return rv;
    }
    *out_stream = st;
    return PIGEON_OK;
}

int pigeon_session_open_stream(pigeon_session *s, const char *name,
                               pigeon_stream **out_stream)
{
    if (!s || !name || !out_stream) return PIGEON_ERR;
    *out_stream = NULL;
    size_t name_len = bounded_name_len(name);
    if (!pigeon_record_app_name_valid((const uint8_t *)name, name_len)) return PIGEON_ERR_NAME;
    return session_open(s, (const uint8_t *)name, name_len, out_stream);
}

int pigeon_session_open_library_stream(pigeon_session *s,
                                       const uint8_t *name, size_t name_len,
                                       pigeon_stream **out_stream)
{
    if (!s || !name || !out_stream) return PIGEON_ERR;
    *out_stream = NULL;
    if (!pigeon_record_reserved_name(name, name_len)) return PIGEON_ERR_NAME;
    return session_open(s, name, name_len, out_stream);
}

const uint8_t *pigeon_stream_name_bytes(const pigeon_stream *st, size_t *out_len)
{
    if (!st) {
        if (out_len) *out_len = 0;
        return NULL;
    }
    if (out_len) *out_len = st->name_len;
    return (const uint8_t *)st->name;
}

pigeon_stream_handle *pigeon_stream_transport_handle(const pigeon_stream *st)
{
    return st ? st->handle : NULL;
}

void pigeon_session_set_deliver_library_streams(pigeon_session *s, bool deliver)
{
    if (s) s->deliver_library_streams = deliver;
}

// Outcome of reading one peer-opened stream's first frame.
typedef enum {
    FIRST_FRAME_OK,
    FIRST_FRAME_DISCARD, // ended early or reserved name: reset, no abort
} first_frame_outcome;

// Checks the stream number against the seen window, decrypts the open
// record and marks the number seen (section 11.6). Returns PIGEON_OK
// with *out set, FIRST_FRAME_DISCARD via *outcome, or an aborting code.
static int accept_first_frame(pigeon_session *s, pigeon_stream_handle *h,
                              const uint8_t *frame, size_t frame_len,
                              first_frame_outcome *outcome, pigeon_stream **out)
{
    *outcome = FIRST_FRAME_DISCARD;
    uint64_t number = 0;
    if (pigeon_record_open_frame_number(frame, frame_len, &number) != PIGEON_RECORD_OK) {
        return PIGEON_ERR_PROTOCOL;
    }
    if (number == PIGEON_RECORD_PRIMARY_STREAM_NUMBER || number == PIGEON_RECORD_COUNTER_RESERVED) {
        return PIGEON_ERR_PROTOCOL;
    }
    pigeon_stream *st = stream_alloc(s, h, s->peer_role, number);
    if (!st) return PIGEON_ERR;
    int rv = stream_derive(s, st);
    if (rv != PIGEON_OK) {
        stream_destroy(st);
        return rv;
    }

    uint8_t name[PIGEON_RECORD_NAME_MAX];
    size_t name_len = 0;
    pthread_mutex_lock(&s->accept_mu);
    int rec = PIGEON_RECORD_ERR_REPLAY;
    if (pigeon_record_window_check(&s->seen, number)) {
        rec = pigeon_record_open_frame_open(&st->recv, frame, frame_len, name, &name_len);
        if (rec == PIGEON_RECORD_OK) (void)pigeon_record_window_commit(&s->seen, number);
    }
    pthread_mutex_unlock(&s->accept_mu);

    if (rec != PIGEON_RECORD_OK) {
        stream_destroy(st);
        return stream_failure_code(rec);
    }
    if (pigeon_record_reserved_name(name, name_len) && !s->deliver_library_streams) {
        // A valid library name with no handler here: refused by local
        // stream policy with a reset (section 11.5).
        stream_destroy(st);
        return PIGEON_OK;
    }
    memcpy(st->name, name, name_len);
    st->name[name_len] = '\0';
    st->name_len = name_len;
    *outcome = FIRST_FRAME_OK;
    *out = st;
    return PIGEON_OK;
}

// Whether a stream carries exactly this name (name_len bytes; a library
// name starts with 0x00, which no application name does).
static bool stream_named(const pigeon_stream *st, const uint8_t *name, size_t name_len)
{
    return st->name_len == name_len && memcmp(st->name, name, name_len) == 0;
}

// Takes a buffered stream with this name (any name when name is NULL).
static pigeon_stream *take_buffered(pigeon_session *s, const uint8_t *name, size_t name_len)
{
    pigeon_stream *found = NULL;
    pthread_mutex_lock(&s->accept_mu);
    for (size_t i = 0; i < PIGEON_SESSION_MAX_INCOMING; i++) {
        if (s->incoming[i] && (!name || stream_named(s->incoming[i], name, name_len))) {
            found = s->incoming[i];
            s->incoming[i] = NULL;
            break;
        }
    }
    pthread_mutex_unlock(&s->accept_mu);
    return found;
}

static bool put_buffered(pigeon_session *s, pigeon_stream *st)
{
    bool stored = false;
    pthread_mutex_lock(&s->accept_mu);
    for (size_t i = 0; i < PIGEON_SESSION_MAX_INCOMING && !stored; i++) {
        if (!s->incoming[i]) {
            s->incoming[i] = st;
            stored = true;
        }
    }
    pthread_mutex_unlock(&s->accept_mu);
    return stored;
}

// Accepts the next peer-opened stream named `name` (name_len bytes), or
// any stream when name is NULL.
static int session_accept(pigeon_session *s, const uint8_t *name, size_t name_len,
                          pigeon_stream **out_stream)
{
    if (session_is_aborted(s)) return PIGEON_ERR_ABORTED;

    pigeon_stream *st = take_buffered(s, name, name_len);
    if (st) {
        *out_stream = st;
        return PIGEON_OK;
    }
    if (!s->transport.accept_stream || !s->transport.recv_on_stream) return PIGEON_ERR;

    uint8_t *frame = (uint8_t *)malloc(SESSION_FRAME_CAP);
    if (!frame) return PIGEON_ERR;
    int rv = PIGEON_ERR;
    for (;;) {
        if (session_is_aborted(s)) { rv = PIGEON_ERR_ABORTED; break; }
        pigeon_stream_handle *h = NULL;
        if (s->transport.accept_stream(s->transport.userdata, &h) != 0) { rv = PIGEON_ERR; break; }
        size_t got = 0;
        int t = s->transport.recv_on_stream(s->transport.userdata, h, frame,
                                            SESSION_FRAME_CAP, &got);
        if (t == PIGEON_TRANSPORT_FRAME_TOO_LARGE) {
            // A length over 1 MiB (section 4) aborts the session, whatever
            // stream carries it.
            transport_discard(s, h);
            session_abort(s);
            rv = PIGEON_ERR_PROTOCOL;
            break;
        }
        if (t != 0) {
            // The stream ended before its first frame was complete:
            // discard it without touching the seen-number state.
            transport_discard(s, h);
            continue;
        }
        first_frame_outcome outcome = FIRST_FRAME_DISCARD;
        pigeon_stream *in = NULL;
        rv = accept_first_frame(s, h, frame, got, &outcome, &in);
        if (rv != PIGEON_OK) {
            transport_discard(s, h);
            if (rv != PIGEON_ERR) session_abort(s);
            break;
        }
        if (outcome == FIRST_FRAME_DISCARD) {
            transport_discard(s, h);
            continue;
        }
        if (!name || stream_named(in, name, name_len)) {
            *out_stream = in;
            break;
        }
        if (!put_buffered(s, in)) {
            transport_discard(s, h);
            stream_destroy(in);
        }
    }
    free(frame);
    return rv;
}

int pigeon_session_accept_incoming_stream(pigeon_session *s, const char *name,
                                          pigeon_stream **out_stream)
{
    if (!s || !name || !out_stream) return PIGEON_ERR;
    *out_stream = NULL;
    size_t name_len = bounded_name_len(name);
    if (!pigeon_record_app_name_valid((const uint8_t *)name, name_len)) return PIGEON_ERR_NAME;
    return session_accept(s, (const uint8_t *)name, name_len, out_stream);
}

int pigeon_session_accept_next_stream(pigeon_session *s, pigeon_stream **out_stream)
{
    if (!s || !out_stream) return PIGEON_ERR;
    *out_stream = NULL;
    return session_accept(s, NULL, 0, out_stream);
}

int pigeon_session_accept_library_stream(pigeon_session *s,
                                         const uint8_t *name, size_t name_len,
                                         pigeon_stream **out_stream)
{
    if (!s || !name || !out_stream) return PIGEON_ERR;
    *out_stream = NULL;
    if (!pigeon_record_reserved_name(name, name_len)) return PIGEON_ERR_NAME;
    return session_accept(s, name, name_len, out_stream);
}

int pigeon_stream_send(pigeon_stream *st, const uint8_t *msg, size_t msg_len)
{
    if (!st || !st->session || (msg_len > 0 && !msg)) return PIGEON_ERR;
    if (msg_len > PIGEON_MAX_RECORD_PLAINTEXT) return PIGEON_ERR_TOO_LARGE;
    pigeon_session *s = st->session;
    if (!s->transport.send_on_stream) return PIGEON_ERR;

    size_t cap = msg_len + PIGEON_RECORD_OVERHEAD;
    uint8_t *rec = (uint8_t *)malloc(cap);
    if (!rec) return PIGEON_ERR;

    int rv = PIGEON_OK;
    pthread_mutex_lock(&st->send_mu);
    if (session_is_aborted(s)) {
        pigeon_record_cipher_wipe(&st->send);
        rv = PIGEON_ERR_ABORTED;
    } else if (st->send_closed || atomic_load(&st->reset)) {
        rv = PIGEON_ERR;
    } else {
        size_t rec_len = 0;
        int r = pigeon_record_seal(&st->send, PIGEON_RECORD_TYPE_DATA, msg, msg_len,
                                   rec, cap, &rec_len);
        if (r == PIGEON_RECORD_ERR_EXHAUSTED) {
            rv = PIGEON_ERR_EXHAUSTED;
        } else if (r != PIGEON_RECORD_OK ||
                   s->transport.send_on_stream(s->transport.userdata, st->handle,
                                               rec, rec_len) != 0) {
            rv = PIGEON_ERR;
        }
    }
    pthread_mutex_unlock(&st->send_mu);
    free(rec); // ciphertext only
    return rv;
}

int pigeon_stream_recv(pigeon_stream *st, uint8_t *buf, size_t buf_len)
{
    if (!st || !st->session || (buf_len > 0 && !buf)) return PIGEON_ERR;
    pigeon_session *s = st->session;
    if (!s->transport.recv_on_stream) return PIGEON_ERR;

    uint8_t *frame = (uint8_t *)malloc(SESSION_FRAME_CAP);
    if (!frame) return PIGEON_ERR;

    int rv = PIGEON_ERR;
    bool abort_session = false;
    pthread_mutex_lock(&st->recv_mu);
    if (session_is_aborted(s)) {
        pigeon_record_cipher_wipe(&st->recv);
        rv = PIGEON_ERR_ABORTED;
    } else if (st->recv_error != 0) {
        rv = st->recv_error;
    } else {
        size_t got = 0;
        int t = s->transport.recv_on_stream(s->transport.userdata, st->handle,
                                            frame, SESSION_FRAME_CAP, &got);
        if (t == PIGEON_TRANSPORT_FRAME_TOO_LARGE) {
            // A length over 1 MiB (section 4): an abort, not a reset of
            // this stream (section 14).
            rv = PIGEON_ERR_PROTOCOL;
            abort_session = true;
        } else if (t != 0) {
            // The transport ended the stream. Only a verified close
            // record makes that a clean end (section 11.7).
            if (st->recv_closed) {
                rv = PIGEON_ERR_EOF;
            } else {
                rv = t == PIGEON_TRANSPORT_STREAM_END ? PIGEON_ERR_TRUNCATED : PIGEON_ERR_RESET;
            }
        } else if (st->recv_closed || got < PIGEON_RECORD_OVERHEAD) {
            // Bytes after a close record, or a frame too short to be a
            // record, abort the session.
            rv = PIGEON_ERR_PROTOCOL;
            abort_session = true;
        } else if (got - PIGEON_RECORD_OVERHEAD > buf_len) {
            // The caller's buffer cannot hold the message. The stream
            // cannot resynchronise past an unread record, so it stops.
            st->recv_error = PIGEON_ERR_TOO_LARGE;
            rv = PIGEON_ERR_TOO_LARGE;
        } else {
            uint8_t type = 0;
            size_t p_len = 0;
            int r = pigeon_record_open(&st->recv, frame, got, &type, buf, buf_len, &p_len);
            if (r != PIGEON_RECORD_OK) {
                rv = stream_failure_code(r);
                abort_session = true;
            } else if (type == PIGEON_RECORD_TYPE_CLOSE) {
                if (p_len != 0) {
                    rv = PIGEON_ERR_PROTOCOL;
                    abort_session = true;
                } else {
                    st->recv_closed = true;
                    rv = PIGEON_ERR_EOF;
                }
            } else {
                rv = (int)p_len;
            }
        }
    }
    pthread_mutex_unlock(&st->recv_mu);
    free(frame); // ciphertext only
    if (abort_session) session_abort(s);
    return rv;
}

int pigeon_stream_close_write(pigeon_stream *st)
{
    if (!st || !st->session) return PIGEON_ERR;
    pigeon_session *s = st->session;
    if (!s->transport.send_on_stream) return PIGEON_ERR;

    int rv = PIGEON_OK;
    pthread_mutex_lock(&st->send_mu);
    if (session_is_aborted(s)) {
        pigeon_record_cipher_wipe(&st->send);
        rv = PIGEON_ERR_ABORTED;
    } else if (atomic_load(&st->reset)) {
        rv = PIGEON_ERR;
    } else if (!st->send_closed) {
        uint8_t rec[PIGEON_RECORD_OVERHEAD];
        size_t rec_len = 0;
        int r = pigeon_record_seal(&st->send, PIGEON_RECORD_TYPE_CLOSE, NULL, 0,
                                   rec, sizeof(rec), &rec_len);
        if (r == PIGEON_RECORD_ERR_EXHAUSTED) {
            rv = PIGEON_ERR_EXHAUSTED;
        } else if (r != PIGEON_RECORD_OK ||
                   s->transport.send_on_stream(s->transport.userdata, st->handle,
                                               rec, rec_len) != 0) {
            rv = PIGEON_ERR;
        }
        st->send_closed = true;
        if (s->transport.close_stream &&
            s->transport.close_stream(s->transport.userdata, st->handle) != 0 &&
            rv == PIGEON_OK) {
            rv = PIGEON_ERR;
        }
    }
    pthread_mutex_unlock(&st->send_mu);
    return rv;
}

int pigeon_stream_close(pigeon_stream *st)
{
    return pigeon_stream_close_write(st);
}

int pigeon_stream_reset(pigeon_stream *st)
{
    if (!st || !st->session) return PIGEON_ERR;
    pigeon_session *s = st->session;
    // No send_mu here: a sender may hold it while blocked in the
    // transport, and the reset is what unblocks it. The flag stops every
    // later send and close; the transport's reset fails the blocked one.
    atomic_store(&st->reset, true);
    int rv = PIGEON_OK;
    if (s->transport.reset_stream) {
        rv = s->transport.reset_stream(s->transport.userdata, st->handle) == 0 ? PIGEON_OK : PIGEON_ERR;
    } else if (s->transport.close_stream) {
        rv = s->transport.close_stream(s->transport.userdata, st->handle) == 0 ? PIGEON_OK : PIGEON_ERR;
    }
    return rv;
}

void pigeon_stream_free(pigeon_stream *st)
{
    if (!st) return;
    if (st->session) transport_release(st->session, st->handle);
    stream_destroy(st);
}

// --- The primary stream (section 11.4) ---

static int primary_send(pigeon_session *s, uint8_t type)
{
    int rv = PIGEON_OK;
    uint8_t rec[PIGEON_RECORD_OVERHEAD];
    size_t rec_len = 0;
    pthread_mutex_lock(&s->primary_send_mu);
    if (session_is_aborted(s)) {
        rv = PIGEON_ERR_ABORTED;
    } else if (pigeon_record_seal(&s->primary_send, type, NULL, 0,
                                  rec, sizeof(rec), &rec_len) != PIGEON_RECORD_OK ||
               s->transport.send_on_stream(s->transport.userdata, s->primary,
                                           rec, rec_len) != 0) {
        rv = PIGEON_ERR;
    }
    pthread_mutex_unlock(&s->primary_send_mu);
    return rv;
}

// Reads one primary record, which must have the given type and an empty
// body. Returns PIGEON_OK, PIGEON_ERR_SESSION_LOST if the stream ended,
// or an aborting code (the caller aborts).
static int primary_recv_empty(pigeon_session *s, uint8_t want_type)
{
    uint8_t *frame = (uint8_t *)malloc(SESSION_FRAME_CAP);
    if (!frame) return PIGEON_ERR;
    int rv = PIGEON_ERR_PROTOCOL;
    int t = 0;
    pthread_mutex_lock(&s->primary_recv_mu);
    size_t got = 0;
    if (session_is_aborted(s)) {
        rv = PIGEON_ERR_ABORTED;
    } else if ((t = s->transport.recv_on_stream(s->transport.userdata, s->primary,
                                                frame, SESSION_FRAME_CAP, &got)) != 0) {
        if (t == PIGEON_TRANSPORT_FRAME_TOO_LARGE) rv = PIGEON_ERR_PROTOCOL; // section 4: abort
        else rv = t == PIGEON_TRANSPORT_TIMEOUT ? PIGEON_ERR_TIMEOUT : PIGEON_ERR_SESSION_LOST;
    } else if (got == SESSION_CONFIRM_FRAME_LEN) {
        uint8_t type = 0;
        size_t p_len = 0;
        uint8_t none[1];
        int r = pigeon_record_open(&s->primary_recv, frame, got, &type, none, 0, &p_len);
        if (r != PIGEON_RECORD_OK) {
            rv = stream_failure_code(r);
        } else if (type == want_type && p_len == 0) {
            rv = PIGEON_OK;
        }
    }
    pthread_mutex_unlock(&s->primary_recv_mu);
    free(frame);
    return rv;
}

int pigeon_session_close(pigeon_session *s)
{
    if (!s) return PIGEON_ERR;
    int rv = PIGEON_OK;
    bool sent_now = false;
    pthread_mutex_lock(&s->primary_send_mu);
    if (session_is_aborted(s)) {
        rv = PIGEON_ERR_ABORTED;
    } else if (!s->primary_close_sent) {
        uint8_t rec[PIGEON_RECORD_OVERHEAD];
        size_t rec_len = 0;
        if (pigeon_record_seal(&s->primary_send, PIGEON_RECORD_TYPE_CLOSE, NULL, 0,
                               rec, sizeof(rec), &rec_len) != PIGEON_RECORD_OK ||
            s->transport.send_on_stream(s->transport.userdata, s->primary,
                                        rec, rec_len) != 0) {
            rv = PIGEON_ERR;
        }
        s->primary_close_sent = true;
        sent_now = true;
    }
    pthread_mutex_unlock(&s->primary_send_mu);
    if (sent_now && s->transport.close_stream) {
        (void)s->transport.close_stream(s->transport.userdata, s->primary);
    }
    return rv;
}

int pigeon_session_await_close(pigeon_session *s)
{
    if (!s) return PIGEON_ERR;
    int rv = primary_recv_empty(s, PIGEON_RECORD_TYPE_CLOSE);
    if (rv == PIGEON_ERR_AUTH || rv == PIGEON_ERR_PROTOCOL || rv == PIGEON_ERR_EXHAUSTED) {
        session_abort(s);
    }
    return rv;
}

// --- Construction and teardown ---

static bool datagram_defs_valid(const pigeon_dgchannel_def *defs, size_t count)
{
    if (count > PIGEON_MAX_DATAGRAM_CHANNELS || (count > 0 && !defs)) return false;
    for (size_t i = 0; i < count; i++) {
        if (defs[i].channel_id == 0) return false; // reserved
        size_t nl = 0;
        while (nl < PIGEON_MAX_NAME_LEN && defs[i].name[nl] != '\0') nl++;
        if (nl == 0 || nl == PIGEON_MAX_NAME_LEN) return false;
        for (size_t j = 0; j < i; j++) {
            if (defs[j].channel_id == defs[i].channel_id) return false;
        }
    }
    return true;
}

static void session_destroy(pigeon_session *s)
{
    dg_queue_clear(s);
    pthread_mutex_destroy(&s->masters_mu);
    pthread_mutex_destroy(&s->primary_send_mu);
    pthread_mutex_destroy(&s->primary_recv_mu);
    pthread_mutex_destroy(&s->open_mu);
    pthread_mutex_destroy(&s->accept_mu);
    pthread_mutex_destroy(&s->dg_send_mu);
    pthread_mutex_destroy(&s->dg_recv_mu);
    pthread_cond_destroy(&s->dg_cv);
    sodium_memzero(s, sizeof(*s));
    free(s);
}

int pigeon_session_new_from_masters(const pigeon_session_masters_args *a,
                                    pigeon_session **out)
{
    if (!a || !out) return PIGEON_ERR;
    *out = NULL;
    if (a->role != PIGEON_RECORD_ROLE_INITIATOR && a->role != PIGEON_RECORD_ROLE_RESPONDER) {
        return PIGEON_ERR;
    }
    if (!a->send_master || !a->recv_master || !a->transport || !a->primary) return PIGEON_ERR;
    if (!a->transport->send_on_stream || !a->transport->recv_on_stream) return PIGEON_ERR;
    if (!datagram_defs_valid(a->datagrams, a->datagram_count)) return PIGEON_ERR;
    if (sodium_init() < 0) return PIGEON_ERR;

    pigeon_session *s = (pigeon_session *)calloc(1, sizeof(*s));
    if (!s) return PIGEON_ERR;
    pthread_mutex_init(&s->masters_mu, NULL);
    pthread_mutex_init(&s->primary_send_mu, NULL);
    pthread_mutex_init(&s->primary_recv_mu, NULL);
    pthread_mutex_init(&s->open_mu, NULL);
    pthread_mutex_init(&s->accept_mu, NULL);
    pthread_mutex_init(&s->dg_send_mu, NULL);
    pthread_mutex_init(&s->dg_recv_mu, NULL);
    pthread_cond_init(&s->dg_cv, NULL);
    atomic_init(&s->aborted, false);
    atomic_init(&s->dg_dropped, 0);

    s->role = a->role;
    s->peer_role = a->role == PIGEON_RECORD_ROLE_INITIATOR ? PIGEON_RECORD_ROLE_RESPONDER
                                                           : PIGEON_RECORD_ROLE_INITIATOR;
    memcpy(s->send_master, a->send_master, PIGEON_RECORD_KEY_LEN);
    memcpy(s->recv_master, a->recv_master, PIGEON_RECORD_KEY_LEN);
    s->transport = *a->transport;
    s->primary = a->primary;
    s->next_stream_number = PIGEON_RECORD_FIRST_STREAM_NUMBER;
    pigeon_record_window_init(&s->seen, PIGEON_RECORD_STREAM_NUMBER_WINDOW);
    pigeon_record_window_init(&s->dg_window, PIGEON_RECORD_DATAGRAM_WINDOW);
    s->dg_next_seq = 0;
    s->dg_next_msg_id = SESSION_FIRST_MSG_ID;
    s->max_dg_payload = SESSION_DEFAULT_MAX_DATAGRAM_PAYLOAD;
    for (size_t i = 0; i < a->datagram_count; i++) s->datagrams[i] = a->datagrams[i];
    s->datagram_count = a->datagram_count;

    // The primary stream is O = initiator, N = 0 on both sides.
    if (pigeon_record_stream_ciphers(s->send_master, s->recv_master,
                                     PIGEON_RECORD_ROLE_INITIATOR,
                                     PIGEON_RECORD_PRIMARY_STREAM_NUMBER,
                                     &s->primary_send, &s->primary_recv) != PIGEON_RECORD_OK ||
        pigeon_record_datagram_key(s->send_master, s->dg_send_key) != PIGEON_RECORD_OK ||
        pigeon_record_datagram_key(s->recv_master, s->dg_recv_key) != PIGEON_RECORD_OK) {
        session_destroy(s);
        return PIGEON_ERR;
    }

    // Key confirmation (section 7). The initiator's first record on the
    // primary stream is the confirm record. The responder reads nothing
    // else until it verifies, and builds no session if it does not.
    int rv;
    if (s->role == PIGEON_RECORD_ROLE_INITIATOR) {
        rv = primary_send(s, PIGEON_RECORD_TYPE_DATA);
    } else {
        rv = primary_recv_empty(s, PIGEON_RECORD_TYPE_DATA);
        if (rv != PIGEON_OK && rv != PIGEON_ERR_TIMEOUT) rv = PIGEON_ERR_HANDSHAKE;
    }
    if (rv != PIGEON_OK) {
        session_destroy(s);
        return rv;
    }
    if (s->role == PIGEON_RECORD_ROLE_RESPONDER && s->transport.discard_datagrams) {
        // Every datagram that arrived before the confirm record verified
        // is dropped (section 7), not delivered once the session exists.
        s->transport.discard_datagrams(s->transport.userdata);
    }
    *out = s;
    return PIGEON_OK;
}

int pigeon_session_new(const pigeon_session_args *args, pigeon_session **out)
{
    if (!args || !args->handshake || !out) return PIGEON_ERR;
    *out = NULL;
    bool initiator = false;
    if (pigeon_noise_result_is_initiator(args->handshake, &initiator) != PIGEON_NOISE_OK) {
        return PIGEON_ERR;
    }
    uint8_t send_master[PIGEON_RECORD_KEY_LEN];
    uint8_t recv_master[PIGEON_RECORD_KEY_LEN];
    if (pigeon_noise_result_take_split_keys(args->handshake, send_master, recv_master) !=
        PIGEON_NOISE_OK) {
        // A handshake result builds at most one session. Nothing was
        // taken, but the buffers are wiped on this path as on every other.
        sodium_memzero(send_master, sizeof(send_master));
        sodium_memzero(recv_master, sizeof(recv_master));
        return PIGEON_ERR;
    }
    pigeon_session_masters_args m = {
        .role = initiator ? PIGEON_RECORD_ROLE_INITIATOR : PIGEON_RECORD_ROLE_RESPONDER,
        .send_master = send_master,
        .recv_master = recv_master,
        .transport = args->transport,
        .primary = args->primary,
        .datagrams = args->datagrams,
        .datagram_count = args->datagram_count,
    };
    uint8_t peer_static[PIGEON_RECORD_STATIC_KEY_LEN];
    char peer_id[PIGEON_INSTANCE_ID_LEN + 1];
    int rv = PIGEON_ERR;
    if (pigeon_noise_result_remote_static(args->handshake, peer_static) == PIGEON_NOISE_OK &&
        pigeon_instance_id_from_public_key(peer_static, peer_id, sizeof(peer_id)) == 0) {
        rv = pigeon_session_new_from_masters(&m, out);
    }
    if (rv == PIGEON_OK) {
        // Computed from the authenticated static key (section 3).
        memcpy((*out)->peer_static, peer_static, sizeof(peer_static));
        memcpy((*out)->peer_instance_id, peer_id, sizeof(peer_id));
    }
    sodium_memzero(send_master, sizeof(send_master));
    sodium_memzero(recv_master, sizeof(recv_master));
    return rv;
}

void pigeon_session_free(pigeon_session *s)
{
    if (!s) return;
    for (size_t i = 0; i < PIGEON_SESSION_MAX_INCOMING; i++) {
        if (s->incoming[i]) {
            transport_discard(s, s->incoming[i]->handle);
            stream_destroy(s->incoming[i]);
            s->incoming[i] = NULL;
        }
    }
    if (s->owner) {
        if (s->owner_close) s->owner_close(s->owner);
        if (s->owner_free) s->owner_free(s->owner);
        s->owner = NULL;
    }
    session_destroy(s); // wipes every key with the struct
}

bool pigeon_session_aborted(const pigeon_session *s)
{
    return s ? session_is_aborted(s) : true;
}

int pigeon_session_peer_static(const pigeon_session *s, uint8_t out[32])
{
    if (!s || !out) return PIGEON_ERR;
    memcpy(out, s->peer_static, sizeof(s->peer_static));
    return PIGEON_OK;
}

const char *pigeon_session_peer_instance_id(const pigeon_session *s)
{
    return s ? s->peer_instance_id : NULL;
}

const char *pigeon_session_route(const pigeon_session *s)
{
    return s ? s->route : NULL;
}

void pigeon_session_set_route(pigeon_session *s, const char *route, size_t route_len)
{
    if (!s || route_len > PIGEON_RECORD_ROUTE_MAX || (route_len > 0 && !route)) return;
    if (route_len > 0) memcpy(s->route, route, route_len);
    s->route[route_len] = '\0';
}

uint64_t pigeon_session_datagrams_dropped(const pigeon_session *s)
{
    return s ? (uint64_t)atomic_load(&((pigeon_session *)s)->dg_dropped) : 0;
}

int pigeon_session_set_max_datagram_payload(pigeon_session *s, size_t max)
{
    if (!s || max <= PIGEON_RECORD_DATAGRAM_OVERHEAD) return PIGEON_ERR;
    pthread_mutex_lock(&s->dg_send_mu);
    s->max_dg_payload = max;
    pthread_mutex_unlock(&s->dg_send_mu);
    return PIGEON_OK;
}

// --- Datagrams (section 12) ---

int pigeon_session_get_datagram(pigeon_session *s, const char *name, pigeon_datagram *out)
{
    if (!s || !name || !out) return PIGEON_ERR;
    for (size_t i = 0; i < s->datagram_count; i++) {
        if (strcmp(s->datagrams[i].name, name) == 0) {
            memset(out, 0, sizeof(*out));
            out->session = s;
            out->channel_id = s->datagrams[i].channel_id;
            memcpy(out->name, s->datagrams[i].name, sizeof(out->name));
            return PIGEON_OK;
        }
    }
    return PIGEON_ERR;
}

static bool datagram_channel_declared(const pigeon_session *s, uint64_t channel_id)
{
    for (size_t i = 0; i < s->datagram_count; i++) {
        if (s->datagrams[i].channel_id == channel_id) return true;
    }
    return false;
}

int pigeon_datagram_send(pigeon_datagram *d, const uint8_t *payload, size_t payload_len)
{
    if (!d || !d->session || (payload_len > 0 && !payload)) return PIGEON_ERR;
    pigeon_session *s = d->session;
    if (!s->transport.send_datagram) return PIGEON_ERR;

    // Reserve a contiguous run of sequence numbers (and a message ID for
    // a split message) under the lock, then seal and send without it.
    uint8_t key[PIGEON_RECORD_KEY_LEN];
    uint64_t first_seq = 0;
    uint32_t msg_id = 0;
    size_t chunk_max = 0;
    size_t total = 0;
    int rv = PIGEON_OK;
    pthread_mutex_lock(&s->dg_send_mu);
    chunk_max = s->max_dg_payload - PIGEON_RECORD_DATAGRAM_OVERHEAD;
    total = payload_len <= chunk_max ? 1 : (payload_len + chunk_max - 1) / chunk_max;
    if (session_is_aborted(s)) {
        rv = PIGEON_ERR_ABORTED;
    } else if (total > PIGEON_RECORD_DATAGRAM_MAX_PARTS) {
        rv = PIGEON_ERR_TOO_LARGE;
    } else if ((uint64_t)total > PIGEON_RECORD_COUNTER_RESERVED - s->dg_next_seq) {
        rv = PIGEON_ERR_EXHAUSTED; // a part would need sequence 2^64-1
    } else {
        first_seq = s->dg_next_seq;
        s->dg_next_seq += total;
        if (total > 1) {
            msg_id = s->dg_next_msg_id++;
            if (s->dg_next_msg_id == 0) s->dg_next_msg_id = SESSION_FIRST_MSG_ID;
        }
        memcpy(key, s->dg_send_key, sizeof(key));
    }
    pthread_mutex_unlock(&s->dg_send_mu);
    if (rv != PIGEON_OK) {
        sodium_memzero(key, sizeof(key)); // never filled on this path; wiped like every other
        return rv;
    }

    size_t cap = chunk_max + PIGEON_RECORD_DATAGRAM_OVERHEAD;
    uint8_t *wire = (uint8_t *)malloc(cap);
    if (!wire) {
        sodium_memzero(key, sizeof(key));
        return PIGEON_ERR;
    }
    for (size_t i = 0; i < total && rv == PIGEON_OK; i++) {
        size_t start = i * chunk_max;
        size_t len = payload_len - start < chunk_max ? payload_len - start : chunk_max;
        pigeon_record_datagram_header hdr = {
            .channel_id = d->channel_id,
            .msg_id = msg_id,
            .index = (uint16_t)i,
            .total = (uint16_t)total,
        };
        size_t wire_len = 0;
        if (pigeon_record_datagram_seal(key, first_seq + i, &hdr,
                                        len > 0 ? payload + start : NULL, len,
                                        wire, cap, &wire_len) != PIGEON_RECORD_OK ||
            s->transport.send_datagram(s->transport.userdata, wire, wire_len) != 0) {
            rv = PIGEON_ERR;
        }
    }
    sodium_memzero(key, sizeof(key));
    free(wire); // ciphertext only
    return rv;
}

// Takes the oldest held part of this channel (of any channel when `any`).
// Called with dg_recv_mu held. Returns false when none is held; otherwise
// *rv is the chunk length, or PIGEON_ERR_TOO_LARGE when buf cannot hold it
// (the part is consumed).
static bool dg_take_held(pigeon_session *s, bool any, uint64_t channel,
                         uint8_t *buf, size_t buf_len,
                         pigeon_record_datagram_header *hdr, int *rv)
{
    pigeon_dg_part *prev = NULL;
    pigeon_dg_part *p = s->dg_queue_head;
    while (p && !any && p->hdr.channel_id != channel) {
        prev = p;
        p = p->next;
    }
    if (!p) return false;
    p = dg_queue_unlink(s, prev);
    if (p->len > buf_len) {
        *rv = PIGEON_ERR_TOO_LARGE;
    } else {
        if (p->len > 0) memcpy(buf, p->data, p->len);
        *hdr = p->hdr;
        *rv = (int)p->len;
    }
    dg_part_free(p);
    return true;
}

// Reads datagrams until one for this channel (any channel when `any`)
// passes every check (section 12.5), then returns its chunk length and
// header. A valid datagram of another declared channel is held for that
// channel's receive, not consumed.
//
// One reader at a time reads the transport (dg_reading). A receiver that
// finds a reader at work waits on dg_cv instead of entering the transport
// behind it, and re-checks the held parts every time the reader holds one
// for another channel or finishes: it never blocks in the transport with
// its own part already held. An abort wakes every waiter (session_abort).
static int session_datagram_recv(pigeon_session *s, bool any, uint64_t channel,
                                 uint8_t *buf, size_t buf_len,
                                 pigeon_record_datagram_header *hdr)
{
    if (!s->transport.recv_datagram) return PIGEON_ERR;
    int rv = PIGEON_ERR;
    pthread_mutex_lock(&s->dg_recv_mu);
    for (;;) {
        if (session_is_aborted(s)) {
            rv = PIGEON_ERR_ABORTED;
            pthread_mutex_unlock(&s->dg_recv_mu);
            return rv;
        }
        if (dg_take_held(s, any, channel, buf, buf_len, hdr, &rv)) {
            pthread_mutex_unlock(&s->dg_recv_mu);
            return rv;
        }
        if (!s->dg_reading) break;
        pthread_cond_wait(&s->dg_cv, &s->dg_recv_mu);
    }
    s->dg_reading = true;
    pthread_mutex_unlock(&s->dg_recv_mu);

    rv = PIGEON_ERR;
    uint8_t *in = (uint8_t *)malloc(SESSION_DATAGRAM_CAP);
    bool done = in == NULL;
    while (!done) {
        size_t got = 0;
        if (s->transport.recv_datagram(s->transport.userdata, in, SESSION_DATAGRAM_CAP, &got) != 0) {
            break;
        }
        // The plaintext cannot be longer than the datagram, so a scratch
        // of `got` bytes always holds the chunk; it is checked against the
        // caller's buffer only once the datagram is known to be theirs.
        uint8_t *chunk = (uint8_t *)malloc(got > 0 ? got : 1);
        if (!chunk) break;
        size_t chunk_len = 0;
        pthread_mutex_lock(&s->dg_recv_mu);
        bool aborted = session_is_aborted(s);
        int r = aborted ? PIGEON_RECORD_ERR_ARGUMENT
                        : pigeon_record_datagram_open(s->dg_recv_key, &s->dg_window, in, got,
                                                      hdr, chunk, got, &chunk_len);
        if (aborted) {
            rv = PIGEON_ERR_ABORTED;
            done = true;
        } else if (r == PIGEON_RECORD_ERR_ARGUMENT) {
            rv = PIGEON_ERR; // an allocation failed inside the record layer
            done = true;
        } else if (r != PIGEON_RECORD_OK || !datagram_channel_declared(s, hdr->channel_id)) {
            atomic_fetch_add(&s->dg_dropped, 1); // dropped silently and counted (section 12.5)
        } else if (any || hdr->channel_id == channel) {
            if (chunk_len > buf_len) {
                rv = PIGEON_ERR_TOO_LARGE; // consumed: it was this receiver's
            } else {
                if (chunk_len > 0) memcpy(buf, chunk, chunk_len);
                rv = (int)chunk_len;
            }
            done = true;
        } else {
            // Another channel's: keep it for its receive, and wake a
            // receiver that is waiting for exactly this.
            dg_queue_put(s, hdr, chunk, chunk_len);
            pthread_cond_broadcast(&s->dg_cv);
        }
        pthread_mutex_unlock(&s->dg_recv_mu);
        sodium_memzero(chunk, got > 0 ? got : 1);
        free(chunk);
    }
    free(in);

    pthread_mutex_lock(&s->dg_recv_mu);
    s->dg_reading = false;
    pthread_cond_broadcast(&s->dg_cv);
    pthread_mutex_unlock(&s->dg_recv_mu);
    return rv;
}

int pigeon_datagram_recv(pigeon_datagram *d, uint8_t *buf, size_t buf_len,
                         pigeon_datagram_part *part)
{
    if (!d || !d->session || !part || (buf_len > 0 && !buf)) return PIGEON_ERR;
    pigeon_record_datagram_header hdr;
    int rv = session_datagram_recv(d->session, false, d->channel_id, buf, buf_len, &hdr);
    if (rv < 0) return rv;
    part->msg_id = hdr.msg_id;
    part->index = hdr.index;
    part->total = hdr.total;
    return rv;
}

int pigeon_session_datagram_recv_any(pigeon_session *s,
                                     uint8_t *buf, size_t buf_len,
                                     uint64_t *channel_id,
                                     pigeon_datagram_part *part)
{
    if (!s || !channel_id || !part || (buf_len > 0 && !buf)) return PIGEON_ERR;
    pigeon_record_datagram_header hdr;
    int rv = session_datagram_recv(s, true, 0, buf, buf_len, &hdr);
    if (rv < 0) return rv;
    *channel_id = hdr.channel_id;
    part->msg_id = hdr.msg_id;
    part->index = hdr.index;
    part->total = hdr.total;
    return rv;
}
