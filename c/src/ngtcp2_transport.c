// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// ngtcp2_transport.c — QUIC transport implementation for pigeon C client.
//
// Linking:
//   Requires libngtcp2, libngtcp2_crypto_ossl, libssl, libcrypto from
//   the vendored build (vendor/build/), and libsodium (the core's).  See
//   vendor/build.sh and the Makefile target build-vendor-deps.
//
// Locking: every vtable call runs under io_mu (io_enter / io_leave). A
// call that must wait for the network releases io_mu while it polls the
// socket (pump), so other calls (a reset, an abort, another stream's
// read) proceed meanwhile; each re-checks its state when it relocks.
//
// Receive path: recv_stream_data_cb appends to the stream's ring and
// returns no credit; the credit is returned (credit()) as the
// application reads, so a stream never holds more than
// PIGEON_NGTCP2_STREAM_WINDOW unread bytes and nothing is dropped.
//
// Send path: ngtcp2 does not copy stream data, so every frame is a heap
// chunk kept on the stream until acked_stream_data_offset_cb (or the
// stream's close) releases it.
//
// Test seam: c/test/test_ngtcp2_fin.c and c/fuzz/fuzz_ngtcp2_recv.c
// #include this file and drive the callbacks and the framed reads with
// t->conn == NULL; every ngtcp2 call below is guarded for that.

#include "pigeon/ngtcp2_transport.h"

#include <errno.h>
#include <netdb.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <sys/socket.h>

// ngtcp2 headers (built from vendor/build/).
#include <ngtcp2/ngtcp2.h>
#include <ngtcp2/ngtcp2_crypto.h>
#include <ngtcp2/ngtcp2_crypto_ossl.h>

// OpenSSL headers (vendored OpenSSL 3.5, whose QUIC TLS API ngtcp2's
// ossl backend drives).
#include <openssl/crypto.h>
#include <openssl/err.h>
#include <openssl/pem.h>
#include <openssl/rand.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

// libsodium's CSPRNG for ngtcp2's rand callback, which cannot fail.
#include <sodium.h>

// ---- Constants ----

// ALPN token for the pigeon raw-QUIC protocol.
// Format: 1-byte length + ASCII bytes (no null terminator).
static const uint8_t PIGEON_ALPN[] = "\x06pigeon";
// ALPN for a direct dial to a backend's LAN server (lan.go).
static const uint8_t PIGEON_LAN_ALPN[] = "\x0apigeon-lan";

#define NS_PER_MS 1000000ull

// Length of the 4-byte big-endian frame header (matches Go writeMessage).
#define FRAME_HEADER_LEN 4

// UDP payload per QUIC packet we write.
#define PKT_BUF_LEN 1452

// A blocked call re-checks shared state (resets, aborts, other threads'
// reads) at least this often while it waits on the socket.
#define IO_POLL_MS 10

// accept_stream with no deadline returns -1 ("no stream yet") after this
// long, as it always has; callers retry.
#define ACCEPT_IDLE_MS 5000

// How long a graceful close waits for the peer's end of the primary
// stream once this side has ended it (pigeon_ngtcp2_transport_close).
#define CLOSE_LINGER_MS 1000

// Default QUIC handshake timeout, and how long a stream open waits for
// the peer's stream credit.
#define HANDSHAKE_DEFAULT_MS 10000
#define STREAM_OPEN_WAIT_MS 5000

// The ring's first allocation; it doubles up to the stream window.
#define RING_INITIAL_CAP 4096

// Application error code for resetting a stream.
#define STREAM_RESET_CODE 0

// Handles: (generation << 8) | (slot + 1), never NULL.
#define HANDLE_SLOT_BITS 8
#define HANDLE_GEN_MASK 0xFFFFFFu

_Static_assert(PIGEON_NGTCP2_MAX_SLOTS < (1 << HANDLE_SLOT_BITS) - 1, "slot index fits a handle");
_Static_assert(PIGEON_NGTCP2_STREAM_WINDOW >= FRAME_HEADER_LEN, "a window holds a frame header");

// The primary stream's slot.
#define PRIMARY_SLOT 0

struct pigeon_ngtcp2_chunk {
    pigeon_ngtcp2_chunk *next;
    uint8_t             *data;      // owned
    size_t               len;
    size_t               submitted; // bytes handed to ngtcp2
    uint64_t             offset;    // stream offset of data[0]
};

// ---- Internal helpers ----

static uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * NGTCP2_SECONDS + (uint64_t)ts.tv_nsec;
}

static void set_error(pigeon_ngtcp2_transport *t, const char *msg)
{
    snprintf(t->last_error, sizeof(t->last_error), "%s", msg);
}

// Marks the connection unusable (a fatal ngtcp2 or socket error, or an
// abort): every later and blocked call fails. Returns -1 for tail calls.
static int set_broken(pigeon_ngtcp2_transport *t, const char *msg)
{
    if (msg) set_error(t, msg);
    t->broken = true;
    return -1;
}

static int set_broken_ngtcp2(pigeon_ngtcp2_transport *t, const char *what, int rv)
{
    char msg[128];
    snprintf(msg, sizeof(msg), "%s: %s", what, ngtcp2_strerror(rv));
    return set_broken(t, msg);
}

static ngtcp2_conn *conn_of(pigeon_ngtcp2_transport *t)
{
    return (ngtcp2_conn *)t->conn;
}

// A stream the peer (the server side of the QUIC connection) opened:
// server-initiated bidirectional IDs end in 0b01 (RFC 9000 section 2.1).
static bool peer_bidi_stream(int64_t stream_id)
{
    return (stream_id & 0x3) == 0x1;
}

// ---- Ring buffer ----

static void ring_free(pigeon_stream_ringbuf *rb)
{
    free(rb->buf);
    memset(rb, 0, sizeof(*rb));
}

// Makes room for len more bytes, growing up to the stream window.
// Returns -1 if that would exceed the window or allocation fails: the
// caller fails loudly rather than drop bytes.
static int ring_reserve(pigeon_stream_ringbuf *rb, size_t len)
{
    if (len > PIGEON_NGTCP2_STREAM_WINDOW - rb->used) return -1;
    size_t need = rb->used + len;
    if (need <= rb->cap) return 0;
    size_t cap = rb->cap ? rb->cap : RING_INITIAL_CAP;
    while (cap < need) cap *= 2;
    if (cap > PIGEON_NGTCP2_STREAM_WINDOW) cap = PIGEON_NGTCP2_STREAM_WINDOW;
    uint8_t *nb = (uint8_t *)malloc(cap);
    if (!nb) return -1;
    // Linearise the old contents at the start of the new buffer.
    size_t first = rb->cap - rb->head < rb->used ? rb->cap - rb->head : rb->used;
    if (first > 0) memcpy(nb, rb->buf + rb->head, first);
    if (rb->used > first) memcpy(nb + first, rb->buf, rb->used - first);
    free(rb->buf);
    rb->buf = nb;
    rb->cap = cap;
    rb->head = 0;
    return 0;
}

static int ring_push(pigeon_stream_ringbuf *rb, const uint8_t *data, size_t len)
{
    if (len == 0) return 0;
    if (ring_reserve(rb, len) != 0) return -1;
    size_t tail = (rb->head + rb->used) % rb->cap;
    size_t first = rb->cap - tail < len ? rb->cap - tail : len;
    memcpy(rb->buf + tail, data, first);
    if (len > first) memcpy(rb->buf, data + first, len - first);
    rb->used += len;
    return 0;
}

static size_t ring_pop(pigeon_stream_ringbuf *rb, uint8_t *out, size_t want)
{
    size_t got = want < rb->used ? want : rb->used;
    if (got == 0) return 0;
    size_t first = rb->cap - rb->head < got ? rb->cap - rb->head : got;
    memcpy(out, rb->buf + rb->head, first);
    if (got > first) memcpy(out + first, rb->buf, got - first);
    rb->head = (rb->head + got) % rb->cap;
    rb->used -= got;
    if (rb->used == 0) rb->head = 0;
    return got;
}

// ---- Flow-control credit ----

// The application consumed n bytes of the stream: return the stream- and
// connection-level credit for them (sent with the next packet).
static void credit(pigeon_ngtcp2_transport *t, int64_t stream_id, size_t n)
{
    if (n == 0 || !t->conn) return;
    (void)ngtcp2_conn_extend_max_stream_offset(conn_of(t), stream_id, n);
    ngtcp2_conn_extend_max_offset(conn_of(t), n);
}

// Bytes that will never be read (a reset stream, a stream with no slot)
// still count against the connection window: return that credit.
static void credit_connection(pigeon_ngtcp2_transport *t, size_t n)
{
    if (n == 0 || !t->conn) return;
    ngtcp2_conn_extend_max_offset(conn_of(t), n);
}

static void drop_received(pigeon_ngtcp2_transport *t, pigeon_ngtcp2_stream_slot *s)
{
    credit_connection(t, s->recv_buf.used);
    s->recv_buf.used = 0;
    s->recv_buf.head = 0;
}

// ---- Datagram queue ----

static void dgram_enqueue(pigeon_ngtcp2_transport *t, const uint8_t *data, size_t len)
{
    uint8_t *copy = (uint8_t *)malloc(len > 0 ? len : 1);
    if (!copy) return; // unreliable by definition: an allocation failure drops it
    if (len > 0) memcpy(copy, data, len);
    if (t->dgram_count >= PIGEON_NGTCP2_DGRAM_QUEUE) {
        // Queue full: drop the oldest.
        free(t->dgram_data[t->dgram_head]);
        t->dgram_data[t->dgram_head] = NULL;
        t->dgram_head = (t->dgram_head + 1) % PIGEON_NGTCP2_DGRAM_QUEUE;
        t->dgram_count--;
        t->dgram_overflows++;
    }
    int tail = (t->dgram_head + t->dgram_count) % PIGEON_NGTCP2_DGRAM_QUEUE;
    t->dgram_data[tail] = copy;
    t->dgram_len[tail] = len;
    t->dgram_seq[tail] = ++t->dgram_arrivals;
    t->dgram_count++;
}

// Delivers the oldest datagram. Returns 0, or -1 (the datagram is
// consumed) when it does not fit the caller's buffer: never truncated.
static int dgram_dequeue(pigeon_ngtcp2_transport *t, uint8_t *out, size_t out_len, size_t *got)
{
    size_t len = t->dgram_len[t->dgram_head];
    int rv = 0;
    if (len > out_len) {
        rv = -1;
    } else {
        if (len > 0) memcpy(out, t->dgram_data[t->dgram_head], len);
        *got = len;
    }
    free(t->dgram_data[t->dgram_head]);
    t->dgram_data[t->dgram_head] = NULL;
    t->dgram_head = (t->dgram_head + 1) % PIGEON_NGTCP2_DGRAM_QUEUE;
    t->dgram_count--;
    return rv;
}

// ---- Slots and handles ----

static void slot_free_chunks(pigeon_ngtcp2_stream_slot *s)
{
    pigeon_ngtcp2_chunk *c = s->send_head;
    while (c) {
        pigeon_ngtcp2_chunk *next = c->next;
        free(c->data);
        free(c);
        c = next;
    }
    s->send_head = s->send_tail = NULL;
}

static pigeon_stream_handle *slot_handle(pigeon_ngtcp2_transport *t, int idx)
{
    uintptr_t v = ((uintptr_t)(t->slots[idx].gen & HANDLE_GEN_MASK) << HANDLE_SLOT_BITS) |
                  (uintptr_t)(idx + 1);
    return (pigeon_stream_handle *)v;
}

// The live slot a handle names, or NULL for a stale or foreign handle.
static pigeon_ngtcp2_stream_slot *slot_of(pigeon_ngtcp2_transport *t, pigeon_stream_handle *h)
{
    uintptr_t v = (uintptr_t)h;
    uintptr_t low = v & ((1u << HANDLE_SLOT_BITS) - 1);
    if (low == 0 || low > PIGEON_NGTCP2_MAX_SLOTS) return NULL;
    int idx = (int)low - 1;
    pigeon_ngtcp2_stream_slot *s = &t->slots[idx];
    if (!s->in_use || (s->gen & HANDLE_GEN_MASK) != (uint32_t)(v >> HANDLE_SLOT_BITS)) return NULL;
    return s;
}

static int find_slot(pigeon_ngtcp2_transport *t, int64_t stream_id)
{
    for (int i = 0; i < PIGEON_NGTCP2_MAX_SLOTS; i++) {
        if (t->slots[i].in_use && t->slots[i].stream_id == stream_id) return i;
    }
    return -1;
}

static void slot_take(pigeon_ngtcp2_transport *t, int idx, int64_t stream_id, bool peer_opened)
{
    pigeon_ngtcp2_stream_slot *s = &t->slots[idx];
    memset(s, 0, sizeof(*s));
    s->stream_id = stream_id;
    s->in_use = true;
    s->peer_opened = peer_opened;
    t->next_gen = (t->next_gen + 1) & HANDLE_GEN_MASK;
    if (t->next_gen == 0) t->next_gen = 1;
    s->gen = t->next_gen;
}

// Takes a free slot (not the primary's) within the opener's budget.
// Returns its index, or -1.
static int slot_alloc(pigeon_ngtcp2_transport *t, int64_t stream_id, bool peer_opened)
{
    if (peer_opened ? t->peer_streams >= PIGEON_NGTCP2_MAX_PEER_STREAMS
                    : t->local_streams >= PIGEON_NGTCP2_MAX_LOCAL_STREAMS) {
        return -1;
    }
    for (int i = PRIMARY_SLOT + 1; i < PIGEON_NGTCP2_MAX_SLOTS; i++) {
        if (!t->slots[i].in_use) {
            slot_take(t, i, stream_id, peer_opened);
            if (peer_opened) t->peer_streams++;
            else t->local_streams++;
            return i;
        }
    }
    return -1;
}

static void bind_primary(pigeon_ngtcp2_transport *t)
{
    if (t->stream_id >= 0 && !t->slots[PRIMARY_SLOT].in_use) {
        slot_take(t, PRIMARY_SLOT, t->stream_id, false);
    }
}

// Releases a slot once nothing can use it again: ngtcp2 has closed the
// stream (so it no longer touches its send data), no call is inside it,
// it is not waiting in the accept queue, and the core gave it up
// (release_stream, a local reset) or saw the end of its read half. A
// freed peer slot returns one stream of credit to the peer. The primary
// is freed only by close. A handle still held after that is refused by
// the generation check, never aliased to a reused slot.
static void slot_try_release(pigeon_ngtcp2_transport *t, pigeon_ngtcp2_stream_slot *s)
{
    int idx = (int)(s - t->slots);
    if (idx == PRIMARY_SLOT || !s->in_use || !s->quic_closed) return;
    if (s->readers || s->senders || s->queued) return;
    if (!s->released && !s->closing && !s->read_done) return;
    drop_received(t, s);
    ring_free(&s->recv_buf);
    slot_free_chunks(s);
    bool peer = s->peer_opened;
    uint32_t gen = s->gen;
    memset(s, 0, sizeof(*s));
    s->stream_id = -1;
    s->gen = gen; // stale handles keep failing the generation check
    if (peer) {
        t->peer_streams--;
        if (t->conn) ngtcp2_conn_extend_max_streams_bidi(conn_of(t), 1);
    } else {
        t->local_streams--;
    }
}

// ---- ngtcp2 callback: get_conn (for crypto conn_ref) ----

static ngtcp2_conn *get_conn_cb(ngtcp2_crypto_conn_ref *ref)
{
    pigeon_ngtcp2_transport *t = ref->user_data;
    return (ngtcp2_conn *)t->conn;
}

// ---- ngtcp2 callbacks: streams ----

// A peer-opened stream we will not serve (no budget left, which honest
// flow control rules out): reset it rather than ignore it.
static void refuse_stream(pigeon_ngtcp2_transport *t, int64_t stream_id)
{
    if (t->conn) (void)ngtcp2_conn_shutdown_stream(conn_of(t), 0, stream_id, STREAM_RESET_CODE);
}

static int queue_peer_stream(pigeon_ngtcp2_transport *t, int64_t stream_id)
{
    int idx = slot_alloc(t, stream_id, true);
    if (idx < 0) return -1;
    int tail = (t->accept_head + t->accept_count) % PIGEON_NGTCP2_MAX_PEER_STREAMS;
    t->accept_queue[tail] = (uintptr_t)slot_handle(t, idx);
    t->accept_count++;
    t->slots[idx].queued = true;
    return idx;
}

static int stream_open_cb(ngtcp2_conn *conn, int64_t stream_id, void *user_data)
{
    (void)conn;
    pigeon_ngtcp2_transport *t = user_data;
    if (stream_id == t->stream_id || find_slot(t, stream_id) >= 0) return 0;
    if (!peer_bidi_stream(stream_id)) return 0; // uni streams carry nothing here
    if (queue_peer_stream(t, stream_id) < 0) refuse_stream(t, stream_id);
    return 0;
}

static int recv_stream_data_cb(ngtcp2_conn *conn, uint32_t flags,
                               int64_t stream_id, uint64_t offset,
                               const uint8_t *data, size_t datalen,
                               void *user_data, void *stream_user_data)
{
    (void)stream_user_data;
    (void)offset;
    pigeon_ngtcp2_transport *t = user_data;
    bool fin = (flags & NGTCP2_STREAM_DATA_FLAG_FIN) != 0;

    int idx = find_slot(t, stream_id);
    if (idx < 0 && peer_bidi_stream(stream_id)) {
        (void)stream_open_cb(conn, stream_id, t);
        idx = find_slot(t, stream_id);
    }
    if (idx < 0) {
        // Nobody will read these bytes: keep the connection window open.
        credit_connection(t, datalen);
        return 0;
    }
    pigeon_ngtcp2_stream_slot *s = &t->slots[idx];
    if (s->closing || s->peer_reset) {
        credit_connection(t, datalen);
        return 0;
    }
    if (ring_push(&s->recv_buf, data, datalen) != 0) {
        // Flow control bounds the ring, so this is an allocation failure
        // or a peer exceeding its credit: fail the connection, never drop.
        set_broken(t, "stream receive buffer exhausted");
        return NGTCP2_ERR_CALLBACK_FAILURE;
    }
    if (fin) s->fin_received = true;
    s->rx_total += datalen;
    s->data_mark = t->dgram_arrivals;
    // A FROM_FIRST_BYTE deadline starts with the first byte that arrives.
    if (datalen > 0 && t->deadline_pending_ns != 0) {
        t->read_deadline_ns = now_ns() + t->deadline_pending_ns;
        t->deadline_pending_ns = 0;
    }
    return 0;
}

static int stream_reset_cb(ngtcp2_conn *conn, int64_t stream_id, uint64_t final_size,
                           uint64_t app_error_code, void *user_data, void *stream_user_data)
{
    (void)conn; (void)final_size; (void)app_error_code; (void)stream_user_data;
    pigeon_ngtcp2_transport *t = user_data;
    int idx = find_slot(t, stream_id);
    if (idx < 0) return 0;
    pigeon_ngtcp2_stream_slot *s = &t->slots[idx];
    // RESET_STREAM aborts the read half, buffered bytes included.
    s->peer_reset = true;
    drop_received(t, s);
    return 0;
}

static int stream_stop_sending_cb(ngtcp2_conn *conn, int64_t stream_id, uint64_t app_error_code,
                                  void *user_data, void *stream_user_data)
{
    (void)conn; (void)app_error_code; (void)stream_user_data;
    pigeon_ngtcp2_transport *t = user_data;
    int idx = find_slot(t, stream_id);
    if (idx >= 0) t->slots[idx].write_broken = true; // the peer reads no more
    return 0;
}

static int stream_close_cb(ngtcp2_conn *conn, uint32_t flags, int64_t stream_id,
                           uint64_t app_error_code, void *user_data,
                           void *stream_user_data)
{
    (void)conn; (void)app_error_code; (void)stream_user_data;
    pigeon_ngtcp2_transport *t = user_data;
    int idx = find_slot(t, stream_id);
    if (idx < 0) {
        // A peer stream we never held a slot for still used one stream of
        // the peer's credit: return it.
        if (peer_bidi_stream(stream_id) && t->conn) ngtcp2_conn_extend_max_streams_bidi(conn_of(t), 1);
        return 0;
    }
    pigeon_ngtcp2_stream_slot *s = &t->slots[idx];
    s->quic_closed = true;
    // ngtcp2 no longer touches the stream's data (ngtcp2.h,
    // acked_stream_data_offset): the retained chunks can go, unless a
    // sender is inside the stream (it frees them on its way out).
    if (s->senders == 0) slot_free_chunks(s);
    // A close with an application error code (a reset either way) aborts
    // even previously queued bytes. A clean close (both FINs) keeps them
    // so an RPC-shaped CloseWrite can still read the reply.
    //
    // Not when the peer's direction ended cleanly (its FIN arrived): the
    // error code is then the write half's (the peer, or the relay for it,
    // sent STOP_SENDING: it stopped reading while it was still answering),
    // and the bytes it sent before its FIN are a valid, complete message
    // stream to read. Dropping them made a receiver's early Close look to
    // the sender as a reset of the whole stream (🎯T97.12).
    if ((flags & NGTCP2_STREAM_CLOSE_FLAG_APP_ERROR_CODE_SET) && !s->fin_received) {
        s->peer_reset = true;
        drop_received(t, s);
    }
    slot_try_release(t, s);
    return 0;
}

static int acked_stream_data_offset_cb(ngtcp2_conn *conn, int64_t stream_id, uint64_t offset,
                                       uint64_t datalen, void *user_data, void *stream_user_data)
{
    (void)conn; (void)stream_user_data;
    pigeon_ngtcp2_transport *t = user_data;
    int idx = find_slot(t, stream_id);
    if (idx < 0) return 0;
    pigeon_ngtcp2_stream_slot *s = &t->slots[idx];
    uint64_t acked_to = offset + datalen;
    // Acks arrive in increasing offset order; free each chunk once all of
    // it is covered.
    while (s->send_head && s->send_head->submitted == s->send_head->len &&
           s->send_head->offset + s->send_head->len <= acked_to) {
        pigeon_ngtcp2_chunk *c = s->send_head;
        s->send_head = c->next;
        if (!s->send_head) s->send_tail = NULL;
        free(c->data);
        free(c);
    }
    return 0;
}

// ---- ngtcp2 callback: datagram receive ----

static int recv_datagram_cb(ngtcp2_conn *conn, uint32_t flags,
                            const uint8_t *data, size_t datalen,
                            void *user_data)
{
    (void)conn;
    (void)flags;
    dgram_enqueue((pigeon_ngtcp2_transport *)user_data, data, datalen);
    return 0;
}

// ---- ngtcp2 callback: new bidi stream available ----

static int extend_max_local_streams_bidi_cb(ngtcp2_conn *conn,
                                            uint64_t max_streams,
                                            void *user_data)
{
    (void)max_streams;
    pigeon_ngtcp2_transport *t = user_data;
    if (t->stream_id != -1) return 0;   // already have one

    int rv = ngtcp2_conn_open_bidi_stream(conn, &t->stream_id, NULL);
    if (rv != 0 && rv != NGTCP2_ERR_STREAM_ID_BLOCKED) {
        return NGTCP2_ERR_CALLBACK_FAILURE;
    }
    bind_primary(t);
    return 0;
}

// ---- ngtcp2 callback: rand ----

static void rand_cb(uint8_t *dest, size_t destlen,
                    const ngtcp2_rand_ctx *rand_ctx)
{
    (void)rand_ctx;
    randombytes_buf(dest, destlen); // libsodium's CSPRNG never fails
}

// ---- ngtcp2 callback: get_new_connection_id ----

static int get_new_connection_id_cb(ngtcp2_conn *conn, ngtcp2_cid *cid,
                                    ngtcp2_stateless_reset_token *token,
                                    size_t cidlen, void *user_data)
{
    (void)conn;
    (void)user_data;
    if (RAND_bytes(cid->data, (int)cidlen) != 1 ||
        RAND_bytes(token->data, (int)sizeof(token->data)) != 1) {
        return NGTCP2_ERR_CALLBACK_FAILURE;
    }
    cid->datalen = cidlen;
    return 0;
}

// ---- Packet I/O ----

// Sends one packet. A transient failure (buffers full, interrupted) drops
// it, which QUIC's loss recovery repairs; a dead socket is fatal.
static int send_packet(pigeon_ngtcp2_transport *t, const uint8_t *data, size_t len)
{
    ssize_t n;
    do {
        n = send(t->fd, data, len, 0);
    } while (n == -1 && errno == EINTR);
    if (n == (ssize_t)len) return 0;
    if (n == -1 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOBUFS)) return 0;
    return set_broken(t, "send failed");
}

// Flush outgoing QUIC packets (stream data, acks, credit, timers).
static int write_quic(pigeon_ngtcp2_transport *t)
{
    if (!t->conn) return -1;
    uint8_t buf[PKT_BUF_LEN];
    ngtcp2_path_storage ps;
    ngtcp2_pkt_info pi;
    ngtcp2_path_storage_zero(&ps);
    for (;;) {
        ngtcp2_ssize nwrite = ngtcp2_conn_write_pkt(conn_of(t), &ps.path, &pi,
                                                   buf, sizeof(buf), now_ns());
        if (nwrite < 0) return set_broken_ngtcp2(t, "ngtcp2_conn_write_pkt", (int)nwrite);
        if (nwrite == 0) return 0;
        if (send_packet(t, buf, (size_t)nwrite) != 0) return -1;
    }
}

// Read and process every queued UDP packet (non-blocking).
static int read_quic(pigeon_ngtcp2_transport *t)
{
    uint8_t buf[PIGEON_NGTCP2_MAX_PKT];
    struct sockaddr_storage addr;
    ngtcp2_path path;
    ngtcp2_pkt_info pi = {0};
    for (;;) {
        socklen_t addrlen = sizeof(addr);
        ssize_t nread = recvfrom(t->fd, buf, sizeof(buf), MSG_DONTWAIT,
                                 (struct sockaddr *)&addr, &addrlen);
        if (nread < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) return 0;
            if (errno == EINTR) continue;
            return set_broken(t, "recvfrom failed");
        }
        path.local.addr     = (struct sockaddr *)&t->local_addr;
        path.local.addrlen  = t->local_addrlen;
        path.remote.addr    = (struct sockaddr *)&addr;
        path.remote.addrlen = addrlen;
        int rv = ngtcp2_conn_read_pkt(conn_of(t), &path, &pi, buf, (size_t)nread, now_ns());
        if (rv != 0) return set_broken_ngtcp2(t, "ngtcp2_conn_read_pkt", rv);
        if (t->broken) return -1; // a callback failed the connection
    }
}

// Waits up to timeout_ms for the socket to become readable (poll, so any
// fd value works). Returns 1 readable, 0 timeout, -1 error.
static int wait_readable(int fd, int timeout_ms)
{
    struct pollfd pfd = {.fd = fd, .events = POLLIN};
    int r;
    do {
        r = poll(&pfd, 1, timeout_ms);
    } while (r < 0 && errno == EINTR);
    if (r > 0 && (pfd.revents & POLLNVAL)) return -1;
    return r;
}

static int run_expiry(pigeon_ngtcp2_transport *t)
{
    uint64_t ts = now_ns();
    if (ngtcp2_conn_get_expiry2(conn_of(t)) > ts) return 0;
    int rv = ngtcp2_conn_handle_expiry(conn_of(t), ts);
    if (rv != 0) return set_broken_ngtcp2(t, "ngtcp2_conn_handle_expiry", rv);
    return 0;
}

// One I/O step, called with io_mu held: flush, wait on the socket with
// io_mu released (until the next timer, limit_ns if nonzero, and at most
// IO_POLL_MS), then read what arrived and run expired timers. Returns 0,
// or -1 when the connection is unusable or being torn down.
static int pump(pigeon_ngtcp2_transport *t, uint64_t limit_ns)
{
    if (!t->conn || t->closed || t->broken) return -1;
    if (write_quic(t) != 0) return -1;
    uint64_t ts = now_ns();
    uint64_t until = ts + IO_POLL_MS * NS_PER_MS;
    uint64_t expiry = ngtcp2_conn_get_expiry2(conn_of(t));
    if (expiry < until) until = expiry;
    if (limit_ns != 0 && limit_ns < until) until = limit_ns;
    int wait_ms = until <= ts ? 0 : (int)((until - ts + NS_PER_MS - 1) / NS_PER_MS);
    int fd = t->fd;
    pthread_mutex_unlock(&t->io_mu);
    int r = wait_readable(fd, wait_ms);
    pthread_mutex_lock(&t->io_mu);
    if (!t->conn || t->closed || t->broken) return -1;
    if (r < 0) return set_broken(t, "poll failed");
    if (r > 0 && read_quic(t) != 0) return -1;
    return run_expiry(t);
}

// The earlier of the read deadline and the read cap, 0 when neither is set.
static uint64_t wait_bound_ns(const pigeon_ngtcp2_transport *t)
{
    uint64_t d = t->read_deadline_ns;
    uint64_t c = t->read_cap_ns;
    if (d == 0) return c;
    return c != 0 && c < d ? c : d;
}

static bool deadline_passed(const pigeon_ngtcp2_transport *t)
{
    uint64_t limit = wait_bound_ns(t);
    return limit != 0 && now_ns() >= limit;
}

// ---- Sending ----

// Removes chunk c (the stream's last) when none of it reached ngtcp2.
static void unlink_unsent_tail(pigeon_ngtcp2_stream_slot *s, pigeon_ngtcp2_chunk *c)
{
    pigeon_ngtcp2_chunk **pp = &s->send_head;
    while (*pp && *pp != c) pp = &(*pp)->next;
    if (!*pp) return;
    *pp = NULL;
    s->send_tail = NULL;
    for (pigeon_ngtcp2_chunk *q = s->send_head; q; q = q->next) s->send_tail = q;
    s->send_next -= c->len;
    free(c->data);
    free(c);
}

// This side ended its direction of the stream (its FIN went out).
static void note_write_closed(pigeon_ngtcp2_stream_slot *s)
{
    s->write_closed = true;
    s->fin_first = s->fin_received;
    s->rx_at_close = s->rx_total;
}

// Whether this side answered the peer's close rather than opened it
// (docs/protocol-v2.md section 13), once the peer's FIN has arrived. The
// peer's FIN may reach this side after its own FIN left (the relay forwards
// a close record and the FIN as separate packets), so the order of the two
// FINs does not say who closed first. What does: a peer that answered this
// side's close sent something after it (its own close record); a peer whose
// FIN follows no bytes since this side closed had already sent its close
// record, and this side's is the answer.
static bool close_answered(const pigeon_ngtcp2_stream_slot *s)
{
    return s->fin_first || (s->fin_received && s->rx_total == s->rx_at_close);
}

// Queues len bytes (owned: freed by this function or kept until acked)
// on the stream and hands them to ngtcp2, waiting for credit as needed;
// fin ends the stream after them. Returns 0 or -1. A failure after part
// of the bytes went out breaks the stream's write side and resets it, so
// no later frame can follow a partial one; a failure before any went out
// leaves the stream's framing intact.
static int slot_send(pigeon_ngtcp2_transport *t, pigeon_ngtcp2_stream_slot *s,
                     uint8_t *owned, size_t len, bool fin)
{
    if (!t->conn || t->broken || s->write_closed || s->write_broken || s->closing) {
        free(owned);
        return -1;
    }
    pigeon_ngtcp2_chunk *c = NULL;
    if (len > 0) {
        c = (pigeon_ngtcp2_chunk *)calloc(1, sizeof(*c));
        if (!c) {
            free(owned);
            return -1;
        }
        c->data = owned;
        c->len = len;
        c->offset = s->send_next;
        s->send_next += len;
        if (s->send_tail) s->send_tail->next = c;
        else s->send_head = c;
        s->send_tail = c;
    } else {
        free(owned);
    }

    // While this call is inside the stream (senders > 0) stream_close_cb
    // keeps the chunks. An ack may free c once all of it is submitted, so
    // c is touched only while submitted < len.
    s->senders++;
    int rv = -1;
    bool fin_done = !fin;
    size_t submitted = 0;
    uint8_t buf[PKT_BUF_LEN];
    ngtcp2_path_storage ps;
    ngtcp2_pkt_info pi;
    ngtcp2_path_storage_zero(&ps);
    for (;;) {
        if (t->closed || t->broken || s->closing || s->write_broken || s->quic_closed) break;
        if (submitted == len && fin_done) {
            rv = 0;
            break;
        }
        ngtcp2_vec v = {.base = submitted < len ? c->data + submitted : NULL, .len = len - submitted};
        uint32_t flags = fin ? NGTCP2_WRITE_STREAM_FLAG_FIN : NGTCP2_WRITE_STREAM_FLAG_NONE;
        ngtcp2_ssize wdatalen = -1;
        ngtcp2_ssize nwrite = ngtcp2_conn_writev_stream(conn_of(t), &ps.path, &pi, buf, sizeof(buf),
                                                       &wdatalen, flags, s->stream_id,
                                                       v.len > 0 ? &v : NULL, v.len > 0 ? 1 : 0,
                                                       now_ns());
        bool blocked = false;
        if (nwrite == NGTCP2_ERR_STREAM_DATA_BLOCKED) {
            blocked = true;
        } else if (nwrite == NGTCP2_ERR_STREAM_SHUT_WR || nwrite == NGTCP2_ERR_STREAM_NOT_FOUND) {
            set_error(t, "stream closed for writing");
            s->write_broken = true;
            break;
        } else if (nwrite < 0) {
            set_broken_ngtcp2(t, "ngtcp2_conn_writev_stream", (int)nwrite);
            break;
        } else {
            if (wdatalen > 0) {
                submitted += (size_t)wdatalen;
                c->submitted = submitted; // c is alive: this call just covered it
            }
            // FIN goes with the frame that carries the last byte, or as an
            // empty STREAM frame (wdatalen == 0) once all bytes are out.
            if (fin && wdatalen >= 0 && submitted == len) fin_done = true;
            if (nwrite > 0 && send_packet(t, buf, (size_t)nwrite) != 0) break;
            if (nwrite == 0 && wdatalen <= 0) blocked = true; // congestion or flow control
        }
        // Wait for acks or credit with io_mu released, so a reset or an
        // abort can interrupt this send.
        if (blocked && pump(t, 0) != 0) break;
    }
    s->senders--;
    if (rv != 0 && len > 0) {
        if (submitted == 0) {
            unlink_unsent_tail(s, c); // nothing went out: framing intact
        } else if (submitted < len && !s->write_broken) {
            s->write_broken = true;
            if (t->conn && !t->broken && !s->quic_closed) {
                (void)ngtcp2_conn_shutdown_stream_write(conn_of(t), 0, s->stream_id, STREAM_RESET_CODE);
            }
        }
    }
    // stream_close_cb left the chunks to us while we were inside.
    if (s->quic_closed && s->senders == 0) slot_free_chunks(s);
    if (rv == 0 && fin) note_write_closed(s);
    return rv;
}

// Writes one frame (4-byte big-endian length, then the payload).
static int send_frame_on(pigeon_ngtcp2_transport *t, pigeon_ngtcp2_stream_slot *s,
                         const uint8_t *payload, size_t len)
{
    if (len > PIGEON_MAX_MSG || (len > 0 && !payload)) return -1;
    uint8_t *frame = (uint8_t *)malloc(FRAME_HEADER_LEN + len);
    if (!frame) return -1;
    frame[0] = (uint8_t)(len >> 24);
    frame[1] = (uint8_t)(len >> 16);
    frame[2] = (uint8_t)(len >> 8);
    frame[3] = (uint8_t)(len);
    if (len > 0) memcpy(frame + FRAME_HEADER_LEN, payload, len);
    if (slot_send(t, s, frame, FRAME_HEADER_LEN + len, false) != 0) return -1;
    return write_quic(t);
}

// ---- Receiving ----

// Reads exactly want bytes from s, waiting as needed; *got says how many
// were consumed. Returns 0, PIGEON_TRANSPORT_STREAM_END (the FIN came
// before the first byte), PIGEON_TRANSPORT_TIMEOUT (the read deadline
// passed) or -1.
static int slot_read_n(pigeon_ngtcp2_transport *t, pigeon_ngtcp2_stream_slot *s,
                       uint8_t *buf, size_t want, size_t *got)
{
    size_t total = 0;
    int rv = 0;
    while (total < want) {
        if (t->closed || s->closing || s->peer_reset) { rv = -1; break; }
        size_t n = ring_pop(&s->recv_buf, buf + total, want - total);
        if (n > 0) {
            credit(t, s->stream_id, n);
            total += n;
            continue;
        }
        // The connection's end fails the read only once the buffer is
        // empty. Bytes the peer sent before it closed the connection are
        // still delivered: its close record is the last thing it sends
        // (section 13), and dropping it here turned a clean close into a
        // lost session whenever the CONNECTION_CLOSE was processed first.
        if (t->broken) { rv = -1; break; }
        // Never wait for more once the read half ended. A FIN before any
        // byte of the read is a clean end of stream; one inside it is a
        // truncated length prefix or payload.
        if (s->fin_received) { rv = total == 0 ? PIGEON_TRANSPORT_STREAM_END : -1; break; }
        if (deadline_passed(t)) { rv = PIGEON_TRANSPORT_TIMEOUT; break; }
        if (pump(t, wait_bound_ns(t)) != 0) { rv = -1; break; }
    }
    *got = total;
    return rv;
}

// Reads one frame into buf. A failure after any byte of the frame was
// consumed (truncation, an oversized frame, the deadline mid-frame)
// leaves the stream unreadable: it cannot resynchronise.
static int read_frame_on(pigeon_ngtcp2_transport *t, pigeon_ngtcp2_stream_slot *s,
                         uint8_t *buf, size_t buf_len, size_t *out_len)
{
    uint8_t hdr[FRAME_HEADER_LEN];
    size_t got = 0;
    int rv = slot_read_n(t, s, hdr, FRAME_HEADER_LEN, &got);
    if (rv == 0) {
        uint32_t payload_len = ((uint32_t)hdr[0] << 24) | ((uint32_t)hdr[1] << 16) |
                               ((uint32_t)hdr[2] << 8)  |  (uint32_t)hdr[3];
        if (payload_len > PIGEON_MAX_MSG) {
            // Section 4: refuse it without reading or allocating it. The
            // session aborts on this (section 14); a handshake fails.
            rv = PIGEON_TRANSPORT_FRAME_TOO_LARGE;
        } else if ((size_t)payload_len > buf_len) {
            // Within the protocol but over this caller's cap (a handshake
            // or pairing frame): a failure of that read, not a protocol
            // abort on its own.
            rv = -1;
        } else {
            rv = payload_len > 0 ? slot_read_n(t, s, buf, payload_len, &got) : 0;
            if (rv == PIGEON_TRANSPORT_STREAM_END) rv = -1; // FIN inside the frame
            if (rv == 0) *out_len = payload_len;
        }
        got = FRAME_HEADER_LEN; // the header is gone either way
    }
    if (rv != 0 && got > 0 && !s->peer_reset) {
        s->peer_reset = true;
        drop_received(t, s);
    }
    // The datagrams that arrived before this frame's bytes did (section 7).
    if (rv == 0) t->read_mark = s->data_mark;
    return rv;
}

// ---- Multi-stream vtable functions (io_mu held) ----

static int raw_open_stream(pigeon_ngtcp2_transport *t, pigeon_stream_handle **out_handle)
{
    if (!t->conn || t->broken) return -1;
    if (t->local_streams >= PIGEON_NGTCP2_MAX_LOCAL_STREAMS) {
        set_error(t, "no free stream slot");
        return -1;
    }
    int64_t sid = -1;
    uint64_t deadline = now_ns() + STREAM_OPEN_WAIT_MS * NS_PER_MS;
    int rv;
    while ((rv = ngtcp2_conn_open_bidi_stream(conn_of(t), &sid, NULL)) == NGTCP2_ERR_STREAM_ID_BLOCKED) {
        // Wait for the peer's MAX_STREAMS.
        if (now_ns() >= deadline || pump(t, deadline) != 0) {
            set_error(t, "no stream credit from the peer");
            return -1;
        }
    }
    if (rv != 0) return set_broken_ngtcp2(t, "ngtcp2_conn_open_bidi_stream", rv);
    int idx = slot_alloc(t, sid, false);
    if (idx < 0) {
        (void)ngtcp2_conn_shutdown_stream(conn_of(t), 0, sid, STREAM_RESET_CODE);
        set_error(t, "no free stream slot");
        return -1;
    }
    *out_handle = slot_handle(t, idx);
    return 0;
}

static int raw_accept_stream(pigeon_ngtcp2_transport *t, pigeon_stream_handle **out_handle)
{
    uint64_t idle_until = now_ns() + ACCEPT_IDLE_MS * NS_PER_MS;
    for (;;) {
        if (t->closed || t->broken) return -1;
        while (t->accept_count > 0) {
            pigeon_stream_handle *h = (pigeon_stream_handle *)t->accept_queue[t->accept_head];
            t->accept_head = (t->accept_head + 1) % PIGEON_NGTCP2_MAX_PEER_STREAMS;
            t->accept_count--;
            pigeon_ngtcp2_stream_slot *s = slot_of(t, h);
            if (!s) continue; // defensive: a queued slot is never released
            s->queued = false;
            *out_handle = h;
            return 0;
        }
        if (deadline_passed(t)) return PIGEON_TRANSPORT_TIMEOUT;
        uint64_t limit = wait_bound_ns(t);
        if (limit == 0 && now_ns() >= idle_until) {
            set_error(t, "no stream to accept");
            return -1;
        }
        if (pump(t, limit != 0 ? limit : idle_until) != 0) return -1;
    }
}

// Waits until no other send is inside the stream: frames are never
// interleaved (the session serialises its senders anyway).
static pigeon_ngtcp2_stream_slot *await_sender(pigeon_ngtcp2_transport *t, pigeon_stream_handle *h)
{
    pigeon_ngtcp2_stream_slot *s = slot_of(t, h);
    while (s && s->senders > 0) {
        if (pump(t, 0) != 0) return NULL;
        s = slot_of(t, h);
    }
    return s;
}

static int raw_send_on_stream(pigeon_ngtcp2_transport *t, pigeon_stream_handle *h,
                              const uint8_t *data, size_t len)
{
    if (t->broken) return -1;
    pigeon_ngtcp2_stream_slot *s = await_sender(t, h);
    if (!s) return -1;
    int rv = send_frame_on(t, s, data, len);
    slot_try_release(t, s);
    return rv;
}

static int raw_recv_on_stream(pigeon_ngtcp2_transport *t, pigeon_stream_handle *h,
                              uint8_t *buf, size_t buf_len, size_t *out_len)
{
    pigeon_ngtcp2_stream_slot *s = slot_of(t, h);
    if (!s || s->readers) return -1;
    s->readers++;
    size_t unread = s->recv_buf.used;
    int rv = read_frame_on(t, s, buf, buf_len, out_len);
    s->readers--;
    if (rv != 0 && rv != PIGEON_TRANSPORT_TIMEOUT) s->read_done = true;
    // Send the credit the read returned now, not at the next call.
    if (unread != s->recv_buf.used && t->conn && !t->broken) (void)write_quic(t);
    slot_try_release(t, s);
    return rv;
}

static int raw_close_stream(pigeon_ngtcp2_transport *t, pigeon_stream_handle *h)
{
    if (t->broken) return -1;
    pigeon_ngtcp2_stream_slot *s = await_sender(t, h);
    // Write-side FIN (🎯T63.3); reset is raw_reset_stream.
    if (!s || s->write_closed || s->closing) return -1;
    if (slot_send(t, s, NULL, 0, true) != 0) return -1;
    int rv = write_quic(t);
    slot_try_release(t, s);
    return rv;
}

static int raw_reset_stream(pigeon_ngtcp2_transport *t, pigeon_stream_handle *h)
{
    pigeon_ngtcp2_stream_slot *s = slot_of(t, h);
    if (!s) return -1;
    // A sender blocked in slot_send waits with io_mu released; it sees
    // closing when it wakes and fails, so the reset never waits for it.
    s->closing = true;
    drop_received(t, s);
    if (t->conn && !t->broken) {
        (void)ngtcp2_conn_shutdown_stream(conn_of(t), 0, s->stream_id, STREAM_RESET_CODE);
        (void)write_quic(t);
    }
    slot_try_release(t, s);
    return 0;
}

static int raw_send_datagram(pigeon_ngtcp2_transport *t, const uint8_t *data, size_t len)
{
    if (!t->conn || t->broken) return -1;
    uint8_t buf[PKT_BUF_LEN];
    ngtcp2_path_storage ps;
    ngtcp2_pkt_info pi;
    ngtcp2_path_storage_zero(&ps);
    ngtcp2_vec datav = {.base = (uint8_t *)data, .len = len};
    int accepted = 0;
    ngtcp2_ssize nwrite = ngtcp2_conn_writev_datagram(conn_of(t), &ps.path, &pi,
                                                      buf, sizeof(buf), &accepted,
                                                      NGTCP2_WRITE_DATAGRAM_FLAG_NONE,
                                                      0, &datav, 1, now_ns());
    if (nwrite < 0) {
        if (ngtcp2_err_is_fatal((int)nwrite)) {
            return set_broken_ngtcp2(t, "ngtcp2_conn_writev_datagram", (int)nwrite);
        }
        set_error(t, "datagram refused");
        return -1;
    }
    if (nwrite > 0 && send_packet(t, buf, (size_t)nwrite) != 0) return -1;
    // A datagram is copied into the packet: nothing is retained.
    return accepted ? 0 : -1;
}

// Drops every queued datagram (io_mu held).
static void dgram_clear(pigeon_ngtcp2_transport *t)
{
    while (t->dgram_count > 0) {
        free(t->dgram_data[t->dgram_head]);
        t->dgram_data[t->dgram_head] = NULL;
        t->dgram_head = (t->dgram_head + 1) % PIGEON_NGTCP2_DGRAM_QUEUE;
        t->dgram_count--;
    }
}

static int raw_recv_datagram(pigeon_ngtcp2_transport *t, uint8_t *buf, size_t buf_len, size_t *out_len)
{
    for (;;) {
        if (t->closed || t->broken) return -1;
        if (t->dgram_count > 0) return dgram_dequeue(t, buf, buf_len, out_len);
        if (deadline_passed(t)) return PIGEON_TRANSPORT_TIMEOUT;
        if (pump(t, wait_bound_ns(t)) != 0) return -1;
    }
}

// ---- Init ----

static int make_udp_socket(pigeon_ngtcp2_transport *t,
                           const char *host, const char *port)
{
    struct addrinfo hints = {0};
    struct addrinfo *res = NULL, *rp;
    int fd = -1;

    hints.ai_family   = AF_UNSPEC;
    hints.ai_socktype = SOCK_DGRAM;

    if (getaddrinfo(host, port, &hints, &res) != 0) {
        set_error(t, "getaddrinfo failed");
        return -1;
    }

    for (rp = res; rp; rp = rp->ai_next) {
        fd = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
        if (fd == -1) continue;

        if (connect(fd, rp->ai_addr, rp->ai_addrlen) == 0) {
            t->remote_addrlen = rp->ai_addrlen;
            memcpy(&t->remote_addr, rp->ai_addr, rp->ai_addrlen);
            break;
        }
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);

    if (fd == -1) {
        set_error(t, "could not connect UDP socket to relay");
        return -1;
    }

    // Get local address.
    t->local_addrlen = sizeof(t->local_addr);
    if (getsockname(fd, (struct sockaddr *)&t->local_addr,
                    &t->local_addrlen) != 0) {
        close(fd);
        set_error(t, "getsockname failed");
        return -1;
    }

    t->fd = fd;
    return 0;
}

// ---- Relay certificate verification (🎯T72.2) ----
//
// Unless cfg->tls.insecure_skip_verify, the client requires the relay's
// certificate (SSL_VERIFY_PEER): its chain must reach a trusted root and
// it must name the host dialled. OpenSSL aborts the QUIC handshake when
// either check fails, and run_handshake confirms the result once more
// before the greeting (which carries the bearer token) can be written.
// Trusted roots come from cfg->tls.ca_file / ca_pem when either is set,
// otherwise from the platform (platform_trust_configure, in one of the
// tls_trust_*.c files below).

// Adds every certificate in a PEM stream to store. Returns how many were
// added, or -1 on a parse error.
static int store_add_pem(X509_STORE *store, BIO *bio)
{
    int added = 0;
    for (;;) {
        X509 *x = PEM_read_bio_X509(bio, NULL, NULL, NULL);
        if (!x) break;
        int ok = X509_STORE_add_cert(store, x);
        X509_free(x);
        // A duplicate is not an error: bundles repeat roots.
        if (!ok) {
            unsigned long e = ERR_peek_last_error();
            if (ERR_GET_REASON(e) != X509_R_CERT_ALREADY_IN_HASH_TABLE) {
                ERR_clear_error();
                return -1;
            }
        }
        added++;
        ERR_clear_error();
    }
    // The loop ends at the stream's end (PEM_R_NO_START_LINE) or on a
    // malformed block.
    unsigned long e = ERR_peek_last_error();
    ERR_clear_error();
    if (e != 0 && !(ERR_GET_LIB(e) == ERR_LIB_PEM && ERR_GET_REASON(e) == PEM_R_NO_START_LINE)) {
        return -1;
    }
    return added;
}

// Adds every certificate in the PEM file at path. Returns how many, or
// -1 if the file cannot be read or parsed.
static int store_add_pem_file(X509_STORE *store, const char *path)
{
    BIO *bio = BIO_new_file(path, "r");
    if (!bio) {
        ERR_clear_error();
        return -1;
    }
    int n = store_add_pem(store, bio);
    BIO_free(bio);
    return n;
}

// Whether host is an IPv4 or IPv6 literal (checked against an IP
// address SAN, and sent without SNI).
static bool host_is_ip(const char *host)
{
    struct in_addr a4;
    struct in6_addr a6;
    return inet_pton(AF_INET, host, &a4) == 1 || inet_pton(AF_INET6, host, &a6) == 1;
}

// The caller's trust anchors replace the platform's. A certificate given
// here is trusted as an anchor even if it is not a CA (a self-signed
// development relay, or a pinned intermediate): X509_V_FLAG_PARTIAL_CHAIN.
static int configure_explicit_trust(pigeon_ngtcp2_transport *t, SSL_CTX *ctx,
                                    const pigeon_tls_config *tls)
{
    X509_STORE *store = SSL_CTX_get_cert_store(ctx);
    int total = 0;
    if (tls->ca_file) {
        int n = store_add_pem_file(store, tls->ca_file);
        if (n < 0) {
            set_error(t, "relay TLS: cannot read the CA file");
            return -1;
        }
        total += n;
    }
    if (tls->ca_pem) {
        BIO *bio = BIO_new_mem_buf(tls->ca_pem, -1);
        int n = bio ? store_add_pem(store, bio) : -1;
        BIO_free(bio);
        if (n < 0) {
            set_error(t, "relay TLS: cannot parse the CA PEM");
            return -1;
        }
        total += n;
    }
    if (total == 0) {
        set_error(t, "relay TLS: the CA file / PEM holds no certificate");
        return -1;
    }
    X509_VERIFY_PARAM_set_flags(SSL_CTX_get0_param(ctx), X509_V_FLAG_PARTIAL_CHAIN);
    return 0;
}

static int platform_trust_configure(pigeon_ngtcp2_transport *t, SSL_CTX *ctx);
// Called after configure_explicit_trust: a platform whose verifier
// replaces OpenSSL's (Apple) points it at the caller's roots.
static int platform_explicit_trust_configure(pigeon_ngtcp2_transport *t, SSL_CTX *ctx);

// The platform's root store, one implementation per platform, each in
// its own file (#included here so every build unit that compiles this
// transport gets the right one with no build change).
// PIGEON_TLS_TRUST_OPENSSL forces the generic OpenSSL bundle search on
// any platform (it is how the generic path is exercised on macOS).
#if defined(PIGEON_TLS_TRUST_OPENSSL)
#include "tls_trust_openssl.c"
#elif defined(__APPLE__)
#include "tls_trust_apple.c"
#elif defined(__ANDROID__)
#include "tls_trust_android.c"
#else
#include "tls_trust_openssl.c"
#endif

// ngtcp2_crypto_ossl_init is optional but recommended (it avoids a
// per-handshake cost in OpenSSL's QUIC TLS path); once per process.
static pthread_once_t ossl_init_once = PTHREAD_ONCE_INIT;
static void ossl_init(void) { (void)ngtcp2_crypto_ossl_init(); }

static int init_ssl(pigeon_ngtcp2_transport *t, const pigeon_ngtcp2_config *cfg)
{
    pthread_once(&ossl_init_once, ossl_init);
    SSL_CTX *ssl_ctx = SSL_CTX_new(TLS_client_method());
    if (!ssl_ctx) {
        set_error(t, "SSL_CTX_new failed");
        return -1;
    }

    const pigeon_tls_config *tls = &cfg->tls;
    bool ip_host = host_is_ip(cfg->host);
    // A LAN server's certificate is self-signed: it is pinned by hash
    // once the handshake completes (check_peer_verified), not chained.
    bool lan = cfg->role == PIGEON_ROLE_LAN;
    if (lan || tls->insecure_skip_verify) {
        SSL_CTX_set_verify(ssl_ctx, SSL_VERIFY_NONE, NULL);
    } else {
        SSL_CTX_set_verify(ssl_ctx, SSL_VERIFY_PEER, NULL);
        int rv = (tls->ca_file || tls->ca_pem)
            ? (configure_explicit_trust(t, ssl_ctx, tls) != 0 ? -1
                   : platform_explicit_trust_configure(t, ssl_ctx))
            : platform_trust_configure(t, ssl_ctx);
        if (rv != 0) {
            SSL_CTX_free(ssl_ctx);
            return -1;
        }
    }

    SSL *ssl = SSL_new(ssl_ctx);
    if (!ssl) {
        SSL_CTX_free(ssl_ctx);
        set_error(t, "SSL_new failed");
        return -1;
    }
    ngtcp2_crypto_ossl_ctx *ossl_ctx = NULL;
    if (ngtcp2_crypto_ossl_ctx_new(&ossl_ctx, ssl) != 0) {
        SSL_free(ssl);
        SSL_CTX_free(ssl_ctx);
        set_error(t, "ngtcp2_crypto_ossl_ctx_new failed");
        return -1;
    }
    if (ngtcp2_crypto_ossl_configure_client_session(ssl) != 0) {
        ngtcp2_crypto_ossl_ctx_del(ossl_ctx);
        SSL_free(ssl);
        SSL_CTX_free(ssl_ctx);
        set_error(t, "ngtcp2_crypto_ossl_configure_client_session failed");
        return -1;
    }

    // The certificate must name the host dialled: a DNS name (no partial
    // wildcards), or an IP address SAN for an IP literal. A platform
    // verifier that replaces OpenSSL's (Apple) checks the name itself
    // instead.
    if (!lan && !tls->insecure_skip_verify) {
        X509_VERIFY_PARAM *param = SSL_get0_param(ssl);
        int ok;
        if (ip_host) {
            ok = X509_VERIFY_PARAM_set1_ip_asc(param, cfg->host);
        } else {
            X509_VERIFY_PARAM_set_hostflags(param, X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS);
            ok = X509_VERIFY_PARAM_set1_host(param, cfg->host, 0);
        }
        if (ok != 1) {
            ngtcp2_crypto_ossl_ctx_del(ossl_ctx);
            SSL_free(ssl);
            SSL_CTX_free(ssl_ctx);
            set_error(t, "relay TLS: cannot set the host to verify");
            return -1;
        }
    }

    // Wire up the ngtcp2 conn_ref so TLS callbacks can reach our conn.
    ngtcp2_crypto_conn_ref *ref = (ngtcp2_crypto_conn_ref *)t->conn_ref;
    ref->get_conn  = get_conn_cb;
    ref->user_data = t;
    SSL_set_app_data(ssl, ref);

    SSL_set_connect_state(ssl);

    // Set ALPN: 1-byte length prefix + "pigeon" (or "pigeon-lan").
    if (lan) {
        SSL_set_alpn_protos(ssl, PIGEON_LAN_ALPN, sizeof(PIGEON_LAN_ALPN) - 1);
    } else {
        SSL_set_alpn_protos(ssl, PIGEON_ALPN, sizeof(PIGEON_ALPN) - 1);
    }

    // SNI for DNS names only (RFC 6066 forbids IP literals).
    if (!lan && !ip_host) {
        SSL_set_tlsext_host_name(ssl, cfg->host);
    }

    t->ssl_ctx  = ssl_ctx;
    t->ssl      = ssl;
    t->ossl_ctx = ossl_ctx;
    return 0;
}

// Names a refused relay certificate in last_error. Returns -1 if the
// certificate was refused, 0 otherwise (verification off, passed, or
// not reached).
static int note_cert_refused(pigeon_ngtcp2_transport *t)
{
    if (t->role == PIGEON_ROLE_LAN || t->insecure_skip_verify || !t->ssl) return 0;
    long vr = SSL_get_verify_result((SSL *)t->ssl);
    if (vr == X509_V_OK) return 0;
    snprintf(t->last_error, sizeof(t->last_error),
             "relay certificate verification failed: %s",
             X509_verify_cert_error_string(vr));
    return -1;
}

// The verdict on the relay's certificate once the handshake completed.
// Returns 0 when verification is off or passed, -1 with last_error
// naming the failure otherwise.
// A LAN server's leaf certificate must hash (SHA-256 of its DER) to the
// value pinned from the backend's sealed offer, as in Go's lanTLSConfig.
static int check_lan_pin(pigeon_ngtcp2_transport *t)
{
    X509 *leaf = SSL_get0_peer_certificate((SSL *)t->ssl);
    if (!leaf) {
        set_error(t, "LAN server sent no certificate");
        return -1;
    }
    int der_len = i2d_X509(leaf, NULL);
    if (der_len <= 0) {
        set_error(t, "LAN server certificate cannot be encoded");
        return -1;
    }
    unsigned char *der = (unsigned char *)malloc((size_t)der_len);
    if (!der) {
        set_error(t, "out of memory");
        return -1;
    }
    unsigned char *p = der;
    uint8_t got[crypto_hash_sha256_BYTES];
    int ok = i2d_X509(leaf, &p) == der_len &&
             crypto_hash_sha256(got, der, (unsigned long long)der_len) == 0 &&
             sodium_memcmp(got, t->lan_cert_hash, sizeof(got)) == 0;
    free(der);
    if (!ok) {
        set_error(t, "LAN server certificate does not match the offer");
        return -1;
    }
    return 0;
}

static int check_peer_verified(pigeon_ngtcp2_transport *t)
{
    if (t->role == PIGEON_ROLE_LAN && t->ssl) return check_lan_pin(t);
    if (t->insecure_skip_verify || !t->ssl) return 0;
    if (note_cert_refused(t) != 0) return -1;
    if (!SSL_get0_peer_certificate((SSL *)t->ssl)) {
        set_error(t, "relay certificate verification failed: no certificate");
        return -1;
    }
    return 0;
}

static int init_quic(pigeon_ngtcp2_transport *t)
{
    ngtcp2_path path = {
        .local = {
            .addr    = (struct sockaddr *)&t->local_addr,
            .addrlen = t->local_addrlen,
        },
        .remote = {
            .addr    = (struct sockaddr *)&t->remote_addr,
            .addrlen = t->remote_addrlen,
        },
    };

    ngtcp2_callbacks callbacks = {
        .client_initial              = ngtcp2_crypto_client_initial_cb,
        .recv_crypto_data            = ngtcp2_crypto_recv_crypto_data_cb,
        .encrypt                     = ngtcp2_crypto_encrypt_cb,
        .decrypt                     = ngtcp2_crypto_decrypt_cb,
        .hp_mask                     = ngtcp2_crypto_hp_mask_cb,
        .recv_retry                  = ngtcp2_crypto_recv_retry_cb,
        .rand                        = rand_cb,
        .get_new_connection_id2      = get_new_connection_id_cb,
        .update_key                  = ngtcp2_crypto_update_key_cb,
        .delete_crypto_aead_ctx      = ngtcp2_crypto_delete_crypto_aead_ctx_cb,
        .delete_crypto_cipher_ctx    = ngtcp2_crypto_delete_crypto_cipher_ctx_cb,
        .version_negotiation         = ngtcp2_crypto_version_negotiation_cb,
        .get_path_challenge_data2    = ngtcp2_crypto_get_path_challenge_data2_cb,
        .recv_stream_data            = recv_stream_data_cb,
        .acked_stream_data_offset    = acked_stream_data_offset_cb,
        .recv_datagram               = recv_datagram_cb,
        .extend_max_local_streams_bidi = extend_max_local_streams_bidi_cb,
        .stream_open                 = stream_open_cb,
        .stream_close                = stream_close_cb,
        .stream_reset                = stream_reset_cb,
        .stream_stop_sending         = stream_stop_sending_cb,
    };

    ngtcp2_cid dcid, scid;
    dcid.datalen = NGTCP2_MIN_INITIAL_DCIDLEN;
    scid.datalen = 8;
    if (RAND_bytes(dcid.data, (int)dcid.datalen) != 1 ||
        RAND_bytes(scid.data, (int)scid.datalen) != 1) {
        set_error(t, "RAND_bytes failed");
        return -1;
    }

    ngtcp2_settings settings;
    ngtcp2_settings_default(&settings);
    settings.initial_ts     = now_ns();
    settings.max_tx_udp_payload_size = PKT_BUF_LEN;
    // No receive-window auto-tuning: the stream and connection windows
    // below are the bounds the receive buffers are sized to.
    settings.max_window = 0;
    settings.max_stream_window = 0;

    ngtcp2_transport_params params;
    ngtcp2_transport_params_default(&params);
    // initial_max_streams_bidi tells the PEER how many bidi streams it
    // may open toward us: exactly the slots reserved for it. Each slot
    // freed returns one (slot_try_release), so the peer can never open a
    // stream we have no slot for.
    params.initial_max_streams_bidi      = PIGEON_NGTCP2_MAX_PEER_STREAMS;
    params.initial_max_streams_uni       = 0;
    params.initial_max_stream_data_bidi_local  = PIGEON_NGTCP2_STREAM_WINDOW;
    params.initial_max_stream_data_bidi_remote = PIGEON_NGTCP2_STREAM_WINDOW;
    params.initial_max_data              = PIGEON_NGTCP2_CONN_WINDOW;
    params.max_datagram_frame_size       = 1200;   // enable datagrams
    // A peer or relay that goes silent ends the connection after this
    // long, so a blocked read fails with session lost instead of waiting
    // for ever (docs/protocol-v2.md section 14). ngtcp2 uses the smaller
    // non-zero of the two endpoints' values, so a peer that advertises 0
    // (no timeout) still leaves this one in force.
    params.max_idle_timeout = (t->idle_timeout_ms != 0 ? t->idle_timeout_ms
                                                       : PIGEON_NGTCP2_IDLE_TIMEOUT_MS) *
                              NGTCP2_MILLISECONDS;

    ngtcp2_conn *conn = NULL;
    int rv = ngtcp2_conn_client_new(&conn, &dcid, &scid, &path,
                                    NGTCP2_PROTO_VER_V1,
                                    &callbacks, &settings, &params,
                                    NULL, t);
    if (rv != 0) {
        char msg[128];
        snprintf(msg, sizeof(msg),
                 "ngtcp2_conn_client_new: %s", ngtcp2_strerror(rv));
        set_error(t, msg);
        return -1;
    }

    ngtcp2_conn_set_tls_native_handle(conn, t->ossl_ctx);
    t->conn = conn;
    return 0;
}

// Runs the QUIC handshake (io_mu held), then makes sure the primary
// stream is open (the extend_max_local_streams callback usually opens it
// as soon as the server grants streams).
static int run_handshake(pigeon_ngtcp2_transport *t, int timeout_ms)
{
    uint64_t deadline = now_ns() + (uint64_t)timeout_ms * NS_PER_MS;
    while (!ngtcp2_conn_get_handshake_completed(conn_of(t))) {
        if (now_ns() >= deadline) {
            set_error(t, "QUIC handshake timeout");
            return -1;
        }
        if (pump(t, deadline) != 0) {
            // A refused certificate surfaces as a TLS alert; name it.
            (void)note_cert_refused(t);
            return -1;
        }
    }
    // Belt and braces: never write the greeting on an unverified
    // connection (🎯T72.2).
    if (check_peer_verified(t) != 0) {
        set_broken(t, NULL);
        return -1;
    }
    uint64_t open_deadline = now_ns() + STREAM_OPEN_WAIT_MS * NS_PER_MS;
    while (t->stream_id == -1) {
        int rv = ngtcp2_conn_open_bidi_stream(conn_of(t), &t->stream_id, NULL);
        if (rv == 0) break;
        if (rv != NGTCP2_ERR_STREAM_ID_BLOCKED) {
            return set_broken_ngtcp2(t, "ngtcp2_conn_open_bidi_stream", rv);
        }
        if (now_ns() >= open_deadline) {
            set_error(t, "timeout waiting for bidi stream");
            return -1;
        }
        if (pump(t, open_deadline) != 0) return -1;
    }
    bind_primary(t);
    return 0;
}

// Build the pigeon greeting for this transport's role using the
// protogen-generated relay_greeting encoders (T45 remote-Listen L1).
//
// CONNECT:   "connect:<instance_id>"
// REGISTER:  "register[:<token>[:<instance_id>]]"
// LISTEN:    "listen[:<token>[:<instance_id>]]"
//
// The register/listen encoders collapse the optional token/instance_id
// suffix exactly as the Go EncodeRelayGreeting{Register,Listen} do.
// Returns the message length on success, or -1 on overflow / bad role.
static int build_handshake(const pigeon_ngtcp2_transport *t,
                           char *out, size_t out_len)
{
    const char *token = (t->token[0] != '\0') ? t->token : NULL;
    const char *id    = (t->instance_id[0] != '\0') ? t->instance_id : NULL;
    int n;

    switch (t->role) {
    case PIGEON_ROLE_CONNECT:
        n = pigeon_wire_relay_greeting_encode_connect(
                t->instance_id, strlen(t->instance_id),
                (uint8_t *)out, out_len);
        break;
    case PIGEON_ROLE_REGISTER:
        n = pigeon_wire_relay_greeting_encode_register(
                token, id, (uint8_t *)out, out_len);
        break;
    case PIGEON_ROLE_LISTEN:
        n = pigeon_wire_relay_greeting_encode_listen(
                token, id, (uint8_t *)out, out_len);
        break;
    case PIGEON_ROLE_LAN:
        if (t->lan_greeting_len >= out_len) return -1;
        memcpy(out, t->lan_greeting, t->lan_greeting_len);
        n = (int)t->lan_greeting_len;
        break;
    default:
        return -1;
    }

    if (n < 0 || (size_t)n >= out_len) return -1;
    return n;
}

// Write one length-prefixed message on the primary stream and flush it.
static int send_frame(pigeon_ngtcp2_transport *t,
                      const uint8_t *payload, size_t payload_len)
{
    if (send_frame_on(t, &t->slots[PRIMARY_SLOT], payload, payload_len) != 0) {
        if (t->last_error[0] == '\0') set_error(t, "send on the primary stream failed");
        return -1;
    }
    return 0;
}

// Read one length-prefixed message from the primary stream. Fails if the
// payload exceeds cap.
static int read_frame(pigeon_ngtcp2_transport *t,
                      uint8_t *buf, size_t cap, size_t *out_len,
                      const char *what)
{
    char msg[96];
    if (read_frame_on(t, &t->slots[PRIMARY_SLOT], buf, cap, out_len) != 0) {
        snprintf(msg, sizeof(msg), "read %s", what);
        set_error(t, msg);
        return -1;
    }
    return 0;
}

// Send the pigeon handshake as a length-prefixed message on the established
// bidi stream.
static int send_pigeon_handshake(pigeon_ngtcp2_transport *t)
{
    char msg[PIGEON_LAN_GREETING_MAX + 64];
    int msg_len = build_handshake(t, msg, sizeof(msg));
    if (msg_len < 0) {
        set_error(t, "handshake too long");
        return -1;
    }
    return send_frame(t, (const uint8_t *)msg, (size_t)msg_len);
}

// The channel binding E of the connection to the relay (🎯T97.15,
// docs/protocol-v2.md section 5.3): the TLS 1.3 exporter with
// PIGEON_RELAY_AUTH_EXPORTER_LABEL and an empty context. The relay
// computes the same value from its side of this connection, so a proof
// that covers it is accepted on this connection only.
static int relay_auth_binding(pigeon_ngtcp2_transport *t, uint8_t *out)
{
    static const char label[] = PIGEON_RELAY_AUTH_EXPORTER_LABEL;
    SSL *ssl = (SSL *)t->ssl;
    if (!ssl || SSL_version(ssl) != TLS1_3_VERSION ||
        SSL_export_keying_material(ssl, out, PIGEON_RELAY_AUTH_BINDING_LEN,
                                   label, sizeof(label) - 1,
                                   NULL, 0, 0) != 1) {
        set_error(t, "relay auth: cannot export the TLS channel binding");
        return -1;
    }
    return 0;
}

// Answer the relay's ownership challenge (🎯T73.10) for a REGISTER with
// a requested instance ID or any LISTEN. Reads the relay's ephemeral
// public key and replies with the listen capability (LISTEN on a
// relay-assigned ID) or a key proof from cfg->identity, bound to this
// connection (relay_auth_binding).
static int answer_relay_challenge(pigeon_ngtcp2_transport *t,
                                  const pigeon_ngtcp2_config *cfg)
{
    uint8_t challenge[PIGEON_RELAY_AUTH_CHALLENGE_LEN];
    size_t len = 0;
    if (read_frame(t, challenge, sizeof(challenge), &len, "relay challenge") != 0) {
        return -1;
    }
    if (len != sizeof(challenge)) {
        set_error(t, "relay challenge has the wrong length");
        return -1;
    }

    if (t->role == PIGEON_ROLE_LISTEN && cfg->listen_capability != NULL) {
        return send_frame(t, cfg->listen_capability, PIGEON_LISTEN_CAPABILITY_LEN);
    }
    if (cfg->identity == NULL) {
        set_error(t, "relay challenge needs an identity or listen capability");
        return -1;
    }
    uint8_t role = (t->role == PIGEON_ROLE_REGISTER)
                 ? PIGEON_RELAY_AUTH_ROLE_REGISTER
                 : PIGEON_RELAY_AUTH_ROLE_LISTEN;
    uint8_t binding[PIGEON_RELAY_AUTH_BINDING_LEN];
    if (relay_auth_binding(t, binding) != 0) return -1;
    uint8_t proof[PIGEON_RELAY_AUTH_PROOF_LEN];
    if (pigeon_relay_auth_proof(cfg->identity, role,
                                t->instance_id, strlen(t->instance_id),
                                challenge, binding, proof) != 0) {
        set_error(t, "relay auth proof failed");
        return -1;
    }
    return send_frame(t, proof, sizeof(proof));
}

// Read the relay's framed greeting ack. Under T45 every role gets a reply:
//   REGISTER → the assigned instance ID (stored into t->instance_id),
//              followed by the listen capability when the relay
//              assigned the ID (stored into t->listen_capability),
//   LISTEN   → the instance-ID ack (consumed),
//   CONNECT  → the relay's admission challenge R (stored into
//              t->admit_challenge; docs/protocol-v2.md section 5.5).
//              The bridge is not live yet: the relay matches a listen
//              only once the backend has admitted message 1.
// Returns 0 on success, -1 on overflow / transport error.
static int read_greeting_ack(pigeon_ngtcp2_transport *t)
{
    uint8_t payload[sizeof(t->instance_id) + PIGEON_LISTEN_CAPABILITY_LEN];
    size_t plen = 0;
    if (read_frame(t, payload, sizeof(payload), &plen, "greeting ack") != 0) {
        return -1;
    }
    if (t->role == PIGEON_ROLE_REGISTER) {
        // The relay assigns (or echoes) the instance ID; adopt it so
        // the listener and listen dials use the canonical value. A
        // relay-assigned ID carries the listen capability after it.
        size_t id_len = plen;
        if (t->instance_id[0] != '\0') {
            // An ID was asked for: the relay must name exactly that one.
            // Adopting another would have this backend believe it holds an
            // identity it did not ask for (scan 2026-12-23, P2).
            if (plen != strlen(t->instance_id) ||
                sodium_memcmp(payload, t->instance_id, plen) != 0) {
                set_error(t, "register ack names a different instance ID");
                return -1;
            }
        } else {
            if (plen <= PIGEON_LISTEN_CAPABILITY_LEN) {
                set_error(t, "register ack lacks a listen capability");
                return -1;
            }
            id_len = plen - PIGEON_LISTEN_CAPABILITY_LEN;
            memcpy(t->listen_capability, payload + id_len,
                   PIGEON_LISTEN_CAPABILITY_LEN);
            t->has_listen_capability = true;
        }
        if (id_len >= sizeof(t->instance_id)) {
            set_error(t, "greeting ack too long");
            return -1;
        }
        memcpy(t->instance_id, payload, id_len);
        t->instance_id[id_len] = '\0';
    }
    // A LAN server answers a matching challenge with "ok" and closes the
    // connection otherwise.
    if (t->role == PIGEON_ROLE_LAN && (plen != 2 || memcmp(payload, "ok", 2) != 0)) {
        set_error(t, "LAN server refused the challenge");
        return -1;
    }
    if (t->role == PIGEON_ROLE_CONNECT) {
        if (plen != PIGEON_ADMIT_CHALLENGE_LEN) {
            set_error(t, "relay admission challenge has the wrong length");
            return -1;
        }
        memcpy(t->admit_challenge, payload, PIGEON_ADMIT_CHALLENGE_LEN);
        t->has_admit_challenge = true;
    }
    if (t->role == PIGEON_ROLE_LISTEN &&
        (plen != strlen(t->instance_id) ||
         sodium_memcmp(payload, t->instance_id, plen) != 0)) {
        // The relay echoes the ID the listen asked for, and only that.
        set_error(t, "listen ack names a different instance ID");
        return -1;
    }
    return 0;
}

const uint8_t *
pigeon_ngtcp2_transport_admit_challenge(const pigeon_ngtcp2_transport *t)
{
    return (t && t->has_admit_challenge) ? t->admit_challenge : NULL;
}

// ---- Vtable entry points ----
//
// io_users counts calls even while their lock is released in pump;
// close waits for every active caller before deleting ngtcp2.

static int io_enter(pigeon_ngtcp2_transport *t)
{
    pthread_mutex_lock(&t->io_mu);
    if (t->closed) { pthread_mutex_unlock(&t->io_mu); return -1; }
    t->io_users++;
    return 0;
}

static void io_leave(pigeon_ngtcp2_transport *t)
{
    if (--t->io_users == 0) pthread_cond_broadcast(&t->io_idle);
    pthread_mutex_unlock(&t->io_mu);
}

static int transport_send_datagram(void *userdata, const uint8_t *data, size_t len)
{
    pigeon_ngtcp2_transport *t = userdata;
    if (io_enter(t) != 0) return -1;
    int rv = raw_send_datagram(t, data, len);
    io_leave(t);
    return rv;
}

static int transport_recv_datagram(void *userdata, uint8_t *buf, size_t len, size_t *out)
{
    pigeon_ngtcp2_transport *t = userdata;
    if (io_enter(t) != 0) return -1;
    int rv = raw_recv_datagram(t, buf, len, out);
    io_leave(t);
    return rv;
}

// Drops the datagrams that arrived before key confirmation (section 7).
static void transport_discard_datagrams(void *userdata)
{
    pigeon_ngtcp2_transport *t = userdata;
    if (io_enter(t) != 0) return;
    // Drop what arrived before the last frame read (the confirm record):
    // the rest, which the initiator sent after it, is delivered.
    int kept = 0;
    for (int i = 0; i < t->dgram_count; i++) {
        int from = (t->dgram_head + i) % PIGEON_NGTCP2_DGRAM_QUEUE;
        if (t->dgram_seq[from] > t->read_mark) {
            int to = (t->dgram_head + kept) % PIGEON_NGTCP2_DGRAM_QUEUE;
            t->dgram_data[to] = t->dgram_data[from];
            t->dgram_len[to] = t->dgram_len[from];
            t->dgram_seq[to] = t->dgram_seq[from];
            kept++;
        } else {
            free(t->dgram_data[from]);
        }
    }
    for (int i = kept; i < t->dgram_count; i++) {
        t->dgram_data[(t->dgram_head + i) % PIGEON_NGTCP2_DGRAM_QUEUE] = NULL;
    }
    t->dgram_count = kept;
    io_leave(t);
}

static int transport_open_stream(void *userdata, pigeon_stream_handle **out)
{
    pigeon_ngtcp2_transport *t = userdata;
    if (io_enter(t) != 0) return -1;
    int rv = raw_open_stream(t, out);
    io_leave(t);
    return rv;
}

static int transport_accept_stream(void *userdata, pigeon_stream_handle **out)
{
    pigeon_ngtcp2_transport *t = userdata;
    if (io_enter(t) != 0) return -1;
    int rv = raw_accept_stream(t, out);
    io_leave(t);
    return rv;
}

static int transport_send_on_stream(void *userdata, pigeon_stream_handle *h, const uint8_t *data, size_t len)
{
    pigeon_ngtcp2_transport *t = userdata;
    if (io_enter(t) != 0) return -1;
    int rv = raw_send_on_stream(t, h, data, len);
    io_leave(t);
    return rv;
}

static int transport_recv_on_stream(void *userdata, pigeon_stream_handle *h, uint8_t *buf, size_t len, size_t *out)
{
    pigeon_ngtcp2_transport *t = userdata;
    if (io_enter(t) != 0) return -1;
    int rv = raw_recv_on_stream(t, h, buf, len, out);
    io_leave(t);
    return rv;
}

static int transport_close_stream(void *userdata, pigeon_stream_handle *h)
{
    pigeon_ngtcp2_transport *t = userdata;
    if (io_enter(t) != 0) return -1;
    int rv = raw_close_stream(t, h);
    io_leave(t);
    return rv;
}

static int transport_reset_stream(void *userdata, pigeon_stream_handle *h)
{
    pigeon_ngtcp2_transport *t = userdata;
    if (io_enter(t) != 0) return -1;
    int rv = raw_reset_stream(t, h);
    io_leave(t);
    return rv;
}

// The core is done with the handle. A stream QUIC has not finished yet is
// stopped (STOP_SENDING for an unfinished read half, RESET_STREAM for an
// unclosed write half), so ngtcp2 closes it and the slot recycles.
static void transport_release_stream(void *userdata, pigeon_stream_handle *h)
{
    pigeon_ngtcp2_transport *t = userdata;
    if (io_enter(t) != 0) return;
    pigeon_ngtcp2_stream_slot *s = slot_of(t, h);
    if (s && s != &t->slots[PRIMARY_SLOT]) {
        s->released = true;
        if (!s->quic_closed && t->conn && !t->broken) {
            if (!s->fin_received && !s->peer_reset) {
                (void)ngtcp2_conn_shutdown_stream_read(conn_of(t), 0, s->stream_id, STREAM_RESET_CODE);
            }
            if (!s->write_closed) {
                (void)ngtcp2_conn_shutdown_stream_write(conn_of(t), 0, s->stream_id, STREAM_RESET_CODE);
            }
            (void)write_quic(t);
        }
        drop_received(t, s);
        slot_try_release(t, s);
    }
    io_leave(t);
}

static bool any_unread(const pigeon_ngtcp2_transport *t)
{
    for (int i = 0; i < PIGEON_NGTCP2_MAX_SLOTS; i++) {
        if (t->slots[i].in_use && t->slots[i].recv_buf.used > 0) return true;
    }
    return false;
}

static int transport_set_read_deadline(void *userdata, uint32_t timeout_ms, unsigned flags)
{
    pigeon_ngtcp2_transport *t = userdata;
    if (io_enter(t) != 0) return -1;
    t->read_deadline_ns = 0;
    t->deadline_pending_ns = 0;
    if (timeout_ms > 0) {
        uint64_t d = (uint64_t)timeout_ms * NS_PER_MS;
        if ((flags & PIGEON_TRANSPORT_DEADLINE_FROM_FIRST_BYTE) && !any_unread(t)) {
            t->deadline_pending_ns = d;
        } else {
            t->read_deadline_ns = now_ns() + d;
        }
    }
    io_leave(t);
    return 0;
}

static int transport_set_read_cap(void *userdata, uint32_t timeout_ms)
{
    pigeon_ngtcp2_transport *t = userdata;
    if (io_enter(t) != 0) return -1;
    t->read_cap_ns = timeout_ms > 0 ? now_ns() + (uint64_t)timeout_ms * NS_PER_MS : 0;
    io_leave(t);
    return 0;
}

// Writes CONNECTION_CLOSE with an application error code, once.
static void send_connection_close(pigeon_ngtcp2_transport *t, uint64_t app_error_code)
{
    if (!t->conn || t->close_sent) return;
    t->close_sent = true;
    uint8_t buf[PKT_BUF_LEN];
    ngtcp2_path_storage ps;
    ngtcp2_pkt_info pi;
    ngtcp2_ccerr ccerr;
    ngtcp2_ccerr_default(&ccerr);
    ngtcp2_ccerr_set_application_error(&ccerr, app_error_code, NULL, 0);
    ngtcp2_path_storage_zero(&ps);
    ngtcp2_ssize n = ngtcp2_conn_write_connection_close(conn_of(t), &ps.path, &pi,
                                                        buf, sizeof(buf), &ccerr, now_ns());
    if (n > 0 && t->fd >= 0) (void)send(t->fd, buf, (size_t)n, 0);
}

// Abort (docs/protocol-v2.md section 14): close the connection with the
// application error code and fail every call, blocked ones included
// (they see broken within IO_POLL_MS). The memory is freed by close.
static void transport_abort(void *userdata, uint64_t app_error_code)
{
    pigeon_ngtcp2_transport *t = userdata;
    if (io_enter(t) != 0) return;
    send_connection_close(t, app_error_code);
    set_broken(t, "aborted");
    io_leave(t);
}

// ---- Public API ----

int pigeon_ngtcp2_transport_init(pigeon_ngtcp2_transport *t,
                                 const pigeon_ngtcp2_config *cfg)
{
    if (!t || !cfg || !cfg->host || !cfg->port) {
        if (t) set_error(t, "invalid arguments");
        return -1;
    }
    // CONNECT and LISTEN require an instance_id (the peer / backend to
    // reach); REGISTER accepts NULL/"" (the relay assigns one).
    if ((cfg->role == PIGEON_ROLE_CONNECT || cfg->role == PIGEON_ROLE_LISTEN) &&
        (!cfg->instance_id || cfg->instance_id[0] == '\0')) {
        set_error(t, "instance_id required for CONNECT/LISTEN role");
        return -1;
    }
    if (cfg->role == PIGEON_ROLE_LAN &&
        (!cfg->lan_cert_hash || !cfg->greeting || cfg->greeting_len == 0 ||
         cfg->greeting_len > PIGEON_LAN_GREETING_MAX)) {
        set_error(t, "LAN dial needs a certificate hash and a greeting");
        return -1;
    }
    if (sodium_init() < 0) {
        set_error(t, "sodium_init failed");
        return -1;
    }

    memset(t, 0, sizeof(*t));
    t->fd        = -1;
    t->stream_id = -1;
    // Every slot starts free, before any callback can allocate one.
    for (int i = 0; i < PIGEON_NGTCP2_MAX_SLOTS; i++) t->slots[i].stream_id = -1;
    pthread_mutex_init(&t->io_mu, NULL);
    pthread_cond_init(&t->io_idle, NULL);
    t->io_ready = true;

    // Retain config strings.
    snprintf(t->host, sizeof(t->host), "%s", cfg->host);
    snprintf(t->port, sizeof(t->port), "%s", cfg->port);
    if (cfg->instance_id) {
        snprintf(t->instance_id, sizeof(t->instance_id), "%s", cfg->instance_id);
    }
    if (cfg->token) {
        snprintf(t->token, sizeof(t->token), "%s", cfg->token);
    }
    t->insecure_skip_verify = cfg->tls.insecure_skip_verify;
    t->role        = cfg->role;
    t->idle_timeout_ms = cfg->idle_timeout_ms;
    if (cfg->role == PIGEON_ROLE_LAN) {
        memcpy(t->lan_cert_hash, cfg->lan_cert_hash, PIGEON_LAN_CERT_HASH_LEN);
        memcpy(t->lan_greeting, cfg->greeting, cfg->greeting_len);
        t->lan_greeting_len = cfg->greeting_len;
    }

    // 1. UDP socket, 2. TLS, 3. the QUIC connection object.
    if (make_udp_socket(t, cfg->host, cfg->port) != 0 ||
        init_ssl(t, cfg) != 0 || init_quic(t) != 0) {
        pigeon_ngtcp2_transport_close(t);
        return -1;
    }

    // The bring-up runs under io_mu, like every later call, so pump can
    // release it while it waits.
    pthread_mutex_lock(&t->io_mu);
    int timeout_ms = cfg->timeout_ms > 0 ? cfg->timeout_ms : HANDSHAKE_DEFAULT_MS;
    // A LAN dial is optional: a server that completes TLS and then
    // stalls must not hold the caller past the timeout, so the timeout
    // also bounds the challenge and its ack.
    if (t->role == PIGEON_ROLE_LAN) {
        t->read_deadline_ns = now_ns() + (uint64_t)timeout_ms * NS_PER_MS;
    }
    // 4. The QUIC handshake and the primary stream; 5. the greeting.
    bool ok = run_handshake(t, timeout_ms) == 0 && send_pigeon_handshake(t) == 0;
    // 6. Ownership proof (🎯T73.10): REGISTER with a requested ID and
    //    every LISTEN answer the relay's challenge before the ack.
    bool needs_proof = t->role == PIGEON_ROLE_LISTEN ||
        (t->role == PIGEON_ROLE_REGISTER && t->instance_id[0] != '\0');
    if (ok && needs_proof) ok = answer_relay_challenge(t, cfg) == 0;
    // 7. The relay's framed ack: REGISTER → assigned instance ID,
    //    LISTEN → ack, CONNECT → the admission challenge.
    if (ok) ok = read_greeting_ack(t) == 0;
    t->read_deadline_ns = 0;
    pthread_mutex_unlock(&t->io_mu);
    if (!ok) {
        pigeon_ngtcp2_transport_close(t);
        return -1;
    }

    // 8. Wire up the vtable.
    t->transport.userdata          = t;
    t->transport.send_datagram     = transport_send_datagram;
    t->transport.recv_datagram     = transport_recv_datagram;
    t->transport.open_stream       = transport_open_stream;
    t->transport.accept_stream     = transport_accept_stream;
    t->transport.send_on_stream    = transport_send_on_stream;
    t->transport.recv_on_stream    = transport_recv_on_stream;
    t->transport.close_stream      = transport_close_stream;
    t->transport.reset_stream      = transport_reset_stream;
    t->transport.set_read_deadline = transport_set_read_deadline;
    t->transport.abort             = transport_abort;
    t->transport.release_stream    = transport_release_stream;
    t->transport.discard_datagrams = transport_discard_datagrams;
    t->transport.set_read_cap      = transport_set_read_cap;
    return 0;
}

// A graceful close lingers (docs/protocol-v2.md section 13). Once this
// side has ended its primary stream (the session's close record, then
// FIN), the relay and the peer still have to read what it sent, and a
// CONNECTION_CLOSE makes the relay's QUIC stack discard stream data its
// application has not read yet: a clean close would reach the peer as a
// lost session. So wait, at most CLOSE_LINGER_MS:
//   - the side that ended its primary first waits for the other end of
//     it (the peer's answering close record and FIN, which the relay
//     forwards once the peer has read ours);
//   - the side that answered (the peer's close record was already in,
//     whatever order the two FINs arrive in: close_answered) waits for
//     the relay to close the connection, which the relay does once the
//     first side has gone and it has read this side's primary to the
//     end.
// This is where every graceful close ends, whether the application
// frees a session, closes a connection or stops a listener, so a caller
// that closes and frees gets the wait without knowing about it. An abort
// (broken) never waits.
// Called with io_mu held, before teardown starts.
static void linger_for_primary_end(pigeon_ngtcp2_transport *t)
{
    if (!t->conn || t->broken || t->stream_id < 0) return;
    int idx = find_slot(t, t->stream_id);
    if (idx < 0) return;
    const pigeon_ngtcp2_stream_slot *s = &t->slots[idx];
    if (!s->write_closed || s->peer_reset) return;
    uint64_t until = now_ns() + CLOSE_LINGER_MS * NS_PER_MS;
    for (;;) {
        s = &t->slots[idx];
        if (!s->in_use || s->stream_id != t->stream_id || s->peer_reset) return;
        // The peer's FIN after an answer to our close: it read our record.
        // The peer's FIN with nothing since our close: we answered it, and
        // only the relay closing the connection says it read ours.
        if (s->fin_received && !close_answered(s)) return;
        if (now_ns() >= until) return;
        // Fails once the relay has closed the connection (or it broke).
        if (pump(t, until) != 0) return;
    }
}

void pigeon_ngtcp2_transport_close(pigeon_ngtcp2_transport *t)
{
    if (!t) return;
    if (t->io_ready) {
        pthread_mutex_lock(&t->io_mu);
        if (t->closed) { pthread_mutex_unlock(&t->io_mu); return; }
        linger_for_primary_end(t);
        if (t->closed) { pthread_mutex_unlock(&t->io_mu); return; }
        t->closed = 1;
        while (t->io_users) pthread_cond_wait(&t->io_idle, &t->io_mu);
    } else {
        if (t->closed) return;
        t->closed = 1;
    }

    if (t->conn) {
        // A graceful close is application error 0x0 (section 13); an
        // abort already sent its own CONNECTION_CLOSE.
        send_connection_close(t, 0);
        ngtcp2_conn_del((ngtcp2_conn *)t->conn);
        t->conn = NULL;
    }

    if (t->ssl) {
        // The conn is gone; detach it from the TLS callbacks first.
        SSL_set_app_data((SSL *)t->ssl, NULL);
        SSL_free((SSL *)t->ssl);
        t->ssl = NULL;
    }
    if (t->ossl_ctx) {
        ngtcp2_crypto_ossl_ctx_del((ngtcp2_crypto_ossl_ctx *)t->ossl_ctx);
        t->ossl_ctx = NULL;
    }
    if (t->ssl_ctx) {
        SSL_CTX_free((SSL_CTX *)t->ssl_ctx);
        t->ssl_ctx = NULL;
    }
    if (t->fd >= 0) {
        close(t->fd);
        t->fd = -1;
    }

    // ngtcp2 is gone, so nothing references the retained send data.
    for (int i = 0; i < PIGEON_NGTCP2_MAX_SLOTS; i++) {
        pigeon_ngtcp2_stream_slot *s = &t->slots[i];
        ring_free(&s->recv_buf);
        slot_free_chunks(s);
        s->in_use = false;
    }
    t->accept_count = 0;
    dgram_clear(t);
    sodium_memzero(t->listen_capability, sizeof(t->listen_capability));
    t->has_listen_capability = false;
    // The relay bearer token is a credential: it lives in the struct for
    // the connection's life and not a moment past its close (a failed
    // init closes too, so no path leaves it behind).
    sodium_memzero(t->token, sizeof(t->token));
    if (t->io_ready) pthread_mutex_unlock(&t->io_mu);
}

pigeon_stream_handle *
pigeon_ngtcp2_transport_primary_handle(pigeon_ngtcp2_transport *t)
{
    if (!t || !t->io_ready) return NULL;
    pthread_mutex_lock(&t->io_mu);
    pigeon_stream_handle *h = NULL;
    if (!t->closed && t->slots[PRIMARY_SLOT].in_use) h = slot_handle(t, PRIMARY_SLOT);
    pthread_mutex_unlock(&t->io_mu);
    return h;
}
