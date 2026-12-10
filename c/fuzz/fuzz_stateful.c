// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Two real sessions with the attacker in the middle (🎯T97.5).
//
// The other harnesses run the record layer under the fuzzing-only
// identity cipher, where every tag verifies, so what they show is the
// parsers' memory safety. This one is built with the cipher that ships
// (it refuses to compile otherwise): pigeon_test_session_pair runs the
// real Noise_IKpsk2 handshake and key confirmation between an initiator
// and a responder in-process, and from then on every frame and datagram
// either side sends goes into a wire the fuzz input controls. The input
// decides what happens to each: deliver it, drop it, deliver it twice,
// deliver it late or early (out of order), flip a bit, truncate it,
// splice the tail of another frame onto it (across streams, directions,
// and between streams and datagrams), deliver it on a different stream
// or in the other direction, or end a stream with a bare FIN.
//
// The attacker holds no key, so it can never produce a record the core
// should deliver as something that was not sent. What it can do is
// everything else, and these are the properties docs/protocol-v2.md
// sections 11 and 12 promise, asserted on what each side delivers:
//
//   - nothing is delivered that was not sent: every message names its
//     sender, stream or channel and sequence number, carries a filler
//     fixed by them, and must match a message that really was sent;
//   - stream messages arrive in order, with no gap and no repeat: the
//     n-th message delivered on a stream is the n-th sent on it;
//   - no datagram part is delivered twice, and not after its replay
//     window has passed it by;
//   - nothing arrives on the wrong stream or the wrong channel, from the
//     wrong sender, or as the wrong kind (a datagram cannot surface as a
//     stream message or the reverse);
//   - a clean end of stream (PIGEON_ERR_EOF) only follows a close the
//     peer really sent and every message it sent before it; a FIN
//     without a close record is a truncation, never a clean end;
//   - once a side aborts, it delivers nothing more.
//
// Input: a sequence of operations [op u8][a u8][b u8] (OP_NET reads a fourth
// byte). `a` bit 0 is the acting side (0 initiator, 1 responder); for
// stream operations bit 1 is the stream's opener and bits 2+ its slot; for
// datagram operations bit 1 is the channel. See OP_* below.

#include "fuzz_common.h"

#include "loopback.h"

#ifdef PIGEON_FUZZ_UNSAFE_ACCEPT_ANY_TAG
#error "the stateful harness exists to run the real cipher"
#endif

#define SIDES 2
#define SIDE_A 0 // initiator
#define SIDE_B 1 // responder
#define APP_STREAMS 3          // per opener
#define KEYS (SIDES * APP_STREAMS)
#define WIRE_STREAMS 16        // the primary and every opened stream
#define WIRE_PENDING 48
#define MAX_OPS 160
#define DG_CHANNELS 2
#define MSG_MAGIC 0xA5
#define HDR 10                 // magic, kind, sender, slot, seq u32, len u16
#define KIND_STREAM 1
#define KIND_DATAGRAM 2
#define MAX_SEQ 255
#define PART_LOG 512
#define BUF 4096

typedef struct frame {
    struct frame *next;
    size_t        len;
    uint8_t      *data;
} frame;

typedef struct {
    frame *head, *tail;
} queue;

enum { W_STREAM, W_DATAGRAM, W_FIN, W_RESET };

typedef struct {
    int      dir;   // sender side
    int      kind;  // W_*
    int      stream;
    size_t   len;
    uint8_t *data;
} wire_item;

typedef struct {
    bool  exists[SIDES];        // this side holds a handle for the wire stream
    int   opener;
    queue inbox[SIDES];
    bool  fin_in[SIDES];
    bool  reset_in[SIDES];
    bool  queued_accept[SIDES]; // already offered to accept_stream
} wire_stream;

typedef struct {
    int stream;
    int side;
} handle_ref;

typedef struct {
    wire_stream ws[WIRE_STREAMS];
    int         nws;
    handle_ref  handles[SIDES][WIRE_STREAMS];
    int         accept_q[SIDES][WIRE_STREAMS];
    int         accept_head[SIDES], accept_tail[SIDES];
    queue       dg_in[SIDES];
    wire_item   pending[WIRE_PENDING];
    int         npending;
    bool        auto_deliver; // handshake: deliver at once, untouched
    bool        aborted[SIDES];
} net;

typedef struct {
    net *n;
    int  side;
} endpoint;

static net g_net;
static endpoint g_ep[SIDES];

// --- Queues ---

static void q_push(queue *q, const uint8_t *p, size_t n)
{
    frame *f = (frame *)calloc(1, sizeof(*f));
    if (!f) abort();
    f->data = (uint8_t *)malloc(n > 0 ? n : 1);
    if (!f->data) abort();
    if (n > 0) memcpy(f->data, p, n);
    f->len = n;
    if (q->tail) q->tail->next = f;
    else q->head = f;
    q->tail = f;
}

static frame *q_pop(queue *q)
{
    frame *f = q->head;
    if (f) {
        q->head = f->next;
        if (!q->head) q->tail = NULL;
    }
    return f;
}

static void q_clear(queue *q)
{
    frame *f;
    while ((f = q_pop(q)) != NULL) {
        free(f->data);
        free(f);
    }
}

static void net_reset(net *n)
{
    for (int i = 0; i < WIRE_STREAMS; i++) {
        q_clear(&n->ws[i].inbox[SIDE_A]);
        q_clear(&n->ws[i].inbox[SIDE_B]);
    }
    q_clear(&n->dg_in[SIDE_A]);
    q_clear(&n->dg_in[SIDE_B]);
    for (int i = 0; i < n->npending; i++) free(n->pending[i].data);
    memset(n, 0, sizeof(*n));
    n->auto_deliver = true;
}

// --- Delivery: what the wire does with an item ---

static void deliver_to(net *n, int recv_side, int kind, int stream, const uint8_t *p, size_t len)
{
    if (kind == W_DATAGRAM) {
        q_push(&n->dg_in[recv_side], p, len);
        return;
    }
    if (stream < 0 || stream >= n->nws) return;
    wire_stream *w = &n->ws[stream];
    if (!w->exists[recv_side]) {
        // A stream the receiver has not seen: it is the peer's, and it
        // joins the accept queue when its first frame arrives.
        w->exists[recv_side] = true;
    }
    if (w->opener != recv_side && !w->queued_accept[recv_side]) {
        w->queued_accept[recv_side] = true;
        n->accept_q[recv_side][n->accept_tail[recv_side]++ % WIRE_STREAMS] = stream;
    }
    switch (kind) {
    case W_STREAM: q_push(&w->inbox[recv_side], p, len); break;
    case W_FIN: w->fin_in[recv_side] = true; break;
    default: w->reset_in[recv_side] = true; break;
    }
}

static void wire_put(net *n, int dir, int kind, int stream, const uint8_t *p, size_t len)
{
    if (n->auto_deliver) {
        deliver_to(n, 1 - dir, kind, stream, p, len);
        return;
    }
    if (n->npending == WIRE_PENDING) { // the oldest is lost
        free(n->pending[0].data);
        memmove(&n->pending[0], &n->pending[1], sizeof(wire_item) * (WIRE_PENDING - 1));
        n->npending--;
    }
    wire_item *it = &n->pending[n->npending++];
    it->dir = dir;
    it->kind = kind;
    it->stream = stream;
    it->len = len;
    it->data = (uint8_t *)malloc(len > 0 ? len : 1);
    if (!it->data) abort();
    if (len > 0) memcpy(it->data, p, len);
}

// --- The transport the sessions run on ---

static pigeon_stream_handle *handle_of(net *n, int side, int stream)
{
    n->handles[side][stream].stream = stream;
    n->handles[side][stream].side = side;
    return (pigeon_stream_handle *)&n->handles[side][stream];
}

static handle_ref *ref_of(pigeon_stream_handle *h) { return (handle_ref *)h; }

static int t_open_stream(void *ud, pigeon_stream_handle **out)
{
    endpoint *e = (endpoint *)ud;
    net *n = e->n;
    if (n->aborted[e->side] || n->nws >= WIRE_STREAMS) return -1;
    int id = n->nws++;
    n->ws[id].opener = e->side;
    n->ws[id].exists[e->side] = true;
    *out = handle_of(n, e->side, id);
    return 0;
}

static int t_accept_stream(void *ud, pigeon_stream_handle **out)
{
    endpoint *e = (endpoint *)ud;
    net *n = e->n;
    if (n->aborted[e->side]) return -1;
    if (n->accept_head[e->side] == n->accept_tail[e->side]) return -1;
    int id = n->accept_q[e->side][n->accept_head[e->side]++ % WIRE_STREAMS];
    *out = handle_of(n, e->side, id);
    return 0;
}

static int t_send_on_stream(void *ud, pigeon_stream_handle *h, const uint8_t *data, size_t len)
{
    endpoint *e = (endpoint *)ud;
    if (e->n->aborted[e->side]) return -1;
    wire_put(e->n, e->side, W_STREAM, ref_of(h)->stream, data, len);
    return 0;
}

static int t_recv_on_stream(void *ud, pigeon_stream_handle *h, uint8_t *buf, size_t cap, size_t *out_len)
{
    endpoint *e = (endpoint *)ud;
    net *n = e->n;
    if (n->aborted[e->side]) return -1;
    wire_stream *w = &n->ws[ref_of(h)->stream];
    frame *f = q_pop(&w->inbox[e->side]);
    if (f) {
        int rv = 0;
        if (f->len > cap) rv = -1;
        else {
            if (f->len > 0) memcpy(buf, f->data, f->len);
            *out_len = f->len;
        }
        free(f->data);
        free(f);
        return rv;
    }
    if (w->reset_in[e->side]) return -1;
    if (w->fin_in[e->side]) return PIGEON_TRANSPORT_STREAM_END;
    return -1; // nothing to read: the harness never asks, a real transport would block
}

static int t_close_stream(void *ud, pigeon_stream_handle *h)
{
    endpoint *e = (endpoint *)ud;
    if (e->n->aborted[e->side]) return -1;
    wire_put(e->n, e->side, W_FIN, ref_of(h)->stream, NULL, 0);
    return 0;
}

static int t_reset_stream(void *ud, pigeon_stream_handle *h)
{
    endpoint *e = (endpoint *)ud;
    if (e->n->aborted[e->side]) return -1;
    wire_put(e->n, e->side, W_RESET, ref_of(h)->stream, NULL, 0);
    return 0;
}

static int t_send_datagram(void *ud, const uint8_t *data, size_t len)
{
    endpoint *e = (endpoint *)ud;
    if (e->n->aborted[e->side]) return -1;
    wire_put(e->n, e->side, W_DATAGRAM, 0, data, len);
    return 0;
}

static int t_recv_datagram(void *ud, uint8_t *buf, size_t cap, size_t *out_len)
{
    endpoint *e = (endpoint *)ud;
    net *n = e->n;
    if (n->aborted[e->side]) return -1;
    frame *f = q_pop(&n->dg_in[e->side]);
    if (!f) return -1;
    int rv = 0;
    if (f->len > cap) rv = -1;
    else {
        if (f->len > 0) memcpy(buf, f->data, f->len);
        *out_len = f->len;
    }
    free(f->data);
    free(f);
    return rv;
}

// The responder's key confirmation (section 7): datagrams already queued
// toward this side are dropped.
static void t_discard_datagrams(void *ud)
{
    endpoint *e = (endpoint *)ud;
    frame *f;
    while ((f = q_pop(&e->n->dg_in[e->side])) != NULL) {
        free(f->data);
        free(f);
    }
}

static int t_set_read_deadline(void *ud, uint32_t ms, unsigned flags)
{
    (void)ud; (void)ms; (void)flags;
    return 0;
}

static void t_abort(void *ud, uint64_t code)
{
    (void)code;
    endpoint *e = (endpoint *)ud;
    e->n->aborted[e->side] = true;
    e->n->aborted[1 - e->side] = true; // the whole connection closes
}

static void t_release_stream(void *ud, pigeon_stream_handle *h)
{
    (void)ud; (void)h;
}

static void transport_for(pigeon_transport *t, endpoint *e)
{
    memset(t, 0, sizeof(*t));
    t->userdata = e;
    t->open_stream = t_open_stream;
    t->accept_stream = t_accept_stream;
    t->send_on_stream = t_send_on_stream;
    t->recv_on_stream = t_recv_on_stream;
    t->close_stream = t_close_stream;
    t->reset_stream = t_reset_stream;
    t->send_datagram = t_send_datagram;
    t->recv_datagram = t_recv_datagram;
    t->set_read_deadline = t_set_read_deadline;
    t->abort = t_abort;
    t->release_stream = t_release_stream;
    t->discard_datagrams = t_discard_datagrams;
}

// --- The application's messages and the model of what was sent ---

static const pigeon_dgchannel_def k_channels[DG_CHANNELS] = {
    {.name = "ch0", .channel_id = 11},
    {.name = "ch1", .channel_id = 22},
};

typedef struct {
    pigeon_session *s;
    pigeon_stream  *st[KEYS];
    bool            dead;          // aborted: nothing may be delivered any more
    uint32_t        sent[KEYS];    // messages this side sent on stream key
    uint32_t        got[KEYS];     // messages delivered to this side on stream key
    bool            closed[KEYS];  // this side called close_write on the stream
    uint32_t        dg_sent[DG_CHANNELS];
    uint8_t         dg_seen[DG_CHANNELS][MAX_SEQ + 1]; // first parts delivered, by sender seq
    struct { uint8_t chan; uint32_t msg_id; uint16_t index; } part_log[PART_LOG]; // delivered
    size_t          part_n;
    uint32_t        accepted;      // streams accepted from the peer
} side_state;

static side_state g_side[SIDES];

// Stream key = opener * APP_STREAMS + slot.
static int key_of(int opener, int slot) { return opener * APP_STREAMS + slot; }
static int opener_of(int key) { return key / APP_STREAMS; }
static int slot_of(int key) { return key % APP_STREAMS; }

static void key_name(int key, char name[8])
{
    name[0] = opener_of(key) == SIDE_A ? 'a' : 'b';
    name[1] = (char)('0' + slot_of(key));
    name[2] = '\0';
}

// The filler byte that every byte after the header carries. It depends on
// the sender and the destination (stream key or channel) only, so a
// fragment without a header is still checked.
static uint8_t filler(int kind, int sender, int where)
{
    return (uint8_t)(0x5A ^ (kind * 0x11) ^ (sender * 0x33) ^ (where * 0x07));
}

static size_t make_message(uint8_t *out, int kind, int sender, int where, uint32_t seq, size_t body)
{
    size_t len = HDR + body;
    out[0] = MSG_MAGIC;
    out[1] = (uint8_t)kind;
    out[2] = (uint8_t)sender;
    out[3] = (uint8_t)where;
    out[4] = (uint8_t)seq;
    out[5] = (uint8_t)(seq >> 8);
    out[6] = (uint8_t)(seq >> 16);
    out[7] = (uint8_t)(seq >> 24);
    out[8] = (uint8_t)len;
    out[9] = (uint8_t)(len >> 8);
    memset(out + HDR, filler(kind, sender, where), body);
    return len;
}

// Message body sizes: mostly small, sometimes past one datagram's capacity.
static size_t body_len(uint8_t b)
{
    if (b < 192) return b % 48;
    return (size_t)(b - 192) * 40; // 0 .. 2520: up to three datagram parts
}

// --- Checking what a side delivers ---

static void check_stream_message(int side, int key, const uint8_t *m, size_t n)
{
    side_state *me = &g_side[side];
    int sender = 1 - side;
    FUZZ_ASSERT(!me->dead); // nothing after an abort
    FUZZ_ASSERT(n >= HDR && m[0] == MSG_MAGIC);
    FUZZ_ASSERT(m[1] == KIND_STREAM);          // not a datagram, not anything else
    FUZZ_ASSERT(m[2] == sender);               // from the peer, not reflected
    FUZZ_ASSERT(m[3] == key);                  // on this stream, not another
    uint32_t seq = (uint32_t)m[4] | ((uint32_t)m[5] << 8) | ((uint32_t)m[6] << 16) | ((uint32_t)m[7] << 24);
    size_t len = (size_t)m[8] | ((size_t)m[9] << 8);
    FUZZ_ASSERT(len == n);                     // not truncated, not extended
    FUZZ_ASSERT(seq == me->got[key]);          // in order: no gap, no repeat
    FUZZ_ASSERT(seq < g_side[sender].sent[key]); // it was sent
    uint8_t f = filler(KIND_STREAM, sender, key);
    for (size_t i = HDR; i < n; i++) FUZZ_ASSERT(m[i] == f);
    me->got[key]++;
}

static bool part_seen(side_state *me, int chan, uint32_t msg_id, uint16_t index)
{
    for (size_t i = 0; i < me->part_n; i++) {
        if (me->part_log[i].chan == chan && me->part_log[i].msg_id == msg_id &&
            me->part_log[i].index == index) {
            return true;
        }
    }
    return false;
}

static void check_datagram_part(int side, int chan, const uint8_t *m, size_t n,
                                const pigeon_datagram_part *part)
{
    side_state *me = &g_side[side];
    int sender = 1 - side;
    FUZZ_ASSERT(!me->dead);
    FUZZ_ASSERT(part->total >= 1 && part->index < part->total);
    // No part twice: (channel, message id, index) names one sent part, as
    // the sender's message ids are unique per session. A repeat is a replay.
    // (A whole message has message ID 0 and is told apart by its sequence
    // number in the header, below.)
    if (part->total > 1) {
        FUZZ_ASSERT(part->msg_id != 0);
        FUZZ_ASSERT(!part_seen(me, chan, part->msg_id, part->index));
        if (me->part_n < PART_LOG) {
            me->part_log[me->part_n].chan = (uint8_t)chan;
            me->part_log[me->part_n].msg_id = part->msg_id;
            me->part_log[me->part_n].index = part->index;
            me->part_n++;
        }
    } else {
        FUZZ_ASSERT(part->msg_id == 0 && part->index == 0);
    }
    uint8_t f = filler(KIND_DATAGRAM, sender, chan);
    size_t body = 0;
    if (part->index == 0) {
        FUZZ_ASSERT(n >= HDR && m[0] == MSG_MAGIC);
        FUZZ_ASSERT(m[1] == KIND_DATAGRAM);
        FUZZ_ASSERT(m[2] == sender);
        FUZZ_ASSERT(m[3] == chan);               // not another channel
        uint32_t seq = (uint32_t)m[4] | ((uint32_t)m[5] << 8) | ((uint32_t)m[6] << 16);
        FUZZ_ASSERT(seq < g_side[sender].dg_sent[chan]);
        FUZZ_ASSERT(seq <= MAX_SEQ && !me->dg_seen[chan][seq]); // each message once
        me->dg_seen[chan][seq] = 1;
        body = HDR;
        if (part->total == 1) {
            size_t len = (size_t)m[8] | ((size_t)m[9] << 8);
            FUZZ_ASSERT(len == n);
        }
    }
    for (size_t i = body; i < n; i++) FUZZ_ASSERT(m[i] == f);
}

// --- Operations ---

static void ensure_stream(int side, int key)
{
    side_state *me = &g_side[side];
    if (me->st[key] || opener_of(key) != side) return;
    char name[8];
    key_name(key, name);
    pigeon_stream *st = NULL;
    if (pigeon_session_open_stream(me->s, name, &st) == PIGEON_OK) me->st[key] = st;
}

static void op_send_stream(int side, uint8_t a, uint8_t b)
{
    int key = key_of((a >> 1) & 1, (a >> 2) % APP_STREAMS);
    side_state *me = &g_side[side];
    ensure_stream(side, key);
    if (!me->st[key] || me->closed[key] || me->sent[key] >= MAX_SEQ) return;
    uint8_t msg[HDR + 2600];
    size_t len = make_message(msg, KIND_STREAM, side, key, me->sent[key], body_len(b));
    if (pigeon_stream_send(me->st[key], msg, len) == PIGEON_OK) me->sent[key]++;
}

static void op_send_datagram(int side, uint8_t a, uint8_t b)
{
    int chan = (a >> 1) % DG_CHANNELS;
    side_state *me = &g_side[side];
    if (me->dg_sent[chan] >= MAX_SEQ) return;
    pigeon_datagram dg;
    if (pigeon_session_get_datagram(me->s, k_channels[chan].name, &dg) != PIGEON_OK) return;
    uint8_t msg[HDR + 2600];
    size_t len = make_message(msg, KIND_DATAGRAM, side, chan, me->dg_sent[chan], body_len(b));
    if (pigeon_datagram_send(&dg, msg, len) == PIGEON_OK) me->dg_sent[chan]++;
}

static void op_close_stream(int side, uint8_t a)
{
    int key = key_of((a >> 1) & 1, (a >> 2) % APP_STREAMS);
    side_state *me = &g_side[side];
    if (!me->st[key] || me->closed[key]) return;
    if (pigeon_stream_close_write(me->st[key]) == PIGEON_OK) me->closed[key] = true;
}

static void note_abort(int side)
{
    if (pigeon_session_aborted(g_side[side].s)) g_side[side].dead = true;
}

static void op_accept(int side)
{
    net *n = &g_net;
    side_state *me = &g_side[side];
    if (n->accept_head[side] == n->accept_tail[side] || n->aborted[side]) return;
    pigeon_stream *st = NULL;
    int rv = pigeon_session_accept_next_stream(me->s, &st);
    note_abort(side);
    if (rv != PIGEON_OK) {
        FUZZ_ASSERT(st == NULL);
        return;
    }
    FUZZ_ASSERT(!me->dead);
    // The name is sealed: it names a stream the peer really opened.
    const char *name = pigeon_stream_name(st);
    FUZZ_ASSERT(name != NULL && strlen(name) == 2);
    int opener = name[0] == 'a' ? SIDE_A : SIDE_B;
    int slot = name[1] - '0';
    FUZZ_ASSERT((name[0] == 'a' || name[0] == 'b') && slot >= 0 && slot < APP_STREAMS);
    FUZZ_ASSERT(opener == 1 - side); // only the peer's streams arrive
    int key = key_of(opener, slot);
    FUZZ_ASSERT(g_side[1 - side].st[key] != NULL); // the peer opened it
    FUZZ_ASSERT(me->st[key] == NULL);              // never twice
    me->st[key] = st;
    me->accepted++;
}

static void op_recv_stream(int side, uint8_t a)
{
    net *n = &g_net;
    side_state *me = &g_side[side];
    int key = key_of((a >> 1) & 1, (a >> 2) % APP_STREAMS);
    if (!me->st[key] || n->aborted[side]) return;
    // Ask only when a read cannot block: a frame, a FIN or a reset waits.
    int wid = ref_of(pigeon_stream_transport_handle(me->st[key]))->stream;
    wire_stream *w = &n->ws[wid];
    if (!w->inbox[side].head && !w->fin_in[side] && !w->reset_in[side]) return;
    uint8_t buf[BUF];
    int rv = pigeon_stream_recv(me->st[key], buf, sizeof(buf));
    note_abort(side);
    if (rv >= 0) {
        check_stream_message(side, key, buf, (size_t)rv);
    } else if (rv == PIGEON_ERR_EOF) {
        // A clean end follows a close the peer really sent, and everything
        // it sent before the close: never a FIN alone.
        FUZZ_ASSERT(!me->dead);
        FUZZ_ASSERT(g_side[1 - side].closed[key]);
        FUZZ_ASSERT(me->got[key] == g_side[1 - side].sent[key]);
    }
}

static void op_recv_datagram(int side, uint8_t a)
{
    net *n = &g_net;
    side_state *me = &g_side[side];
    int chan = (a >> 1) % DG_CHANNELS;
    if (!n->dg_in[side].head || n->aborted[side]) return;
    pigeon_datagram dg;
    if (pigeon_session_get_datagram(me->s, k_channels[chan].name, &dg) != PIGEON_OK) return;
    uint8_t buf[BUF];
    pigeon_datagram_part part;
    int rv = pigeon_datagram_recv(&dg, buf, sizeof(buf), &part);
    note_abort(side);
    if (rv >= 0) check_datagram_part(side, chan, buf, (size_t)rv, &part);
}

// The attacker. Mode (b & 7): 0 deliver as sent and remove, 1 drop,
// 2 deliver and keep (a later duplicate), 3 flip a bit, 4 truncate,
// 5 splice another pending item's tail onto it, 6 deliver on another
// stream, 7 deliver in the other direction.
static void op_net(uint8_t a, uint8_t b, uint8_t c)
{
    net *n = &g_net;
    if (n->npending == 0 || n->aborted[SIDE_A]) return;
    int idx = a % n->npending;
    wire_item it = n->pending[idx];
    int mode = b & 7;
    bool keep = mode == 2;
    if (!keep) {
        memmove(&n->pending[idx], &n->pending[idx + 1], sizeof(wire_item) * (size_t)(n->npending - idx - 1));
        n->npending--;
    }
    uint8_t *data = it.data;
    size_t len = it.len;
    uint8_t *tmp = NULL;
    int recv_side = 1 - it.dir;
    int stream = it.stream;
    int kind = it.kind;
    switch (mode) {
    case 1:
        if (!keep) free(it.data);
        return;
    case 3:
        if (len > 0) {
            tmp = (uint8_t *)malloc(len);
            if (!tmp) abort();
            memcpy(tmp, data, len);
            size_t bit = ((size_t)c << 8 | b) % (len * 8);
            tmp[bit / 8] ^= (uint8_t)(1u << (bit % 8));
            data = tmp;
        }
        break;
    case 4:
        len = len > 0 ? (size_t)c % len : 0;
        break;
    case 5:
        if (n->npending > 0) {
            wire_item *o = &n->pending[c % n->npending];
            size_t cut = it.len > 0 ? (size_t)(b >> 3) % (it.len + 1) : 0;
            size_t from = o->len > 0 ? (size_t)c % (o->len + 1) : 0;
            size_t tail = o->len - from;
            tmp = (uint8_t *)malloc(cut + tail + 1);
            if (!tmp) abort();
            memcpy(tmp, data, cut);
            if (tail > 0) memcpy(tmp + cut, o->data + from, tail);
            data = tmp;
            len = cut + tail;
            // A frame spliced from a datagram into a stream, or back, is
            // delivered as the kind of the carrier.
        }
        break;
    case 6:
        if (kind == W_STREAM && n->nws > 0) stream = c % n->nws;
        else if (kind == W_STREAM) stream = 0;
        // A datagram goes to the stream side: its bytes arrive as a frame.
        if (kind == W_DATAGRAM && n->nws > 0) {
            kind = W_STREAM;
            stream = c % n->nws;
        }
        break;
    case 7:
        recv_side = it.dir; // reflected back to the sender
        break;
    default:
        break;
    }
    // A stream frame can also surface as a datagram.
    if ((b & 0x80) && kind == W_STREAM) kind = W_DATAGRAM;
    deliver_to(n, recv_side, kind, stream, data, len);
    free(tmp);
    if (!keep) free(it.data);
}

static void op_fin(uint8_t a, uint8_t b)
{
    net *n = &g_net;
    if (n->nws == 0) return;
    int stream = a % n->nws;
    int recv_side = b & 1;
    // A bare FIN, or a reset, that the sender never sent.
    deliver_to(n, recv_side, (b & 2) ? W_RESET : W_FIN, stream, NULL, 0);
}

static void op_close_session(int side)
{
    side_state *me = &g_side[side];
    (void)pigeon_session_close(me->s);
    note_abort(side);
}

enum {
    OP_SEND_STREAM, OP_SEND_DATAGRAM, OP_CLOSE_STREAM, OP_NET, OP_NET_FIFO,
    OP_RECV_STREAM, OP_RECV_DATAGRAM, OP_ACCEPT, OP_FIN, OP_CLOSE_SESSION, OP_COUNT
};

int LLVMFuzzerInitialize(int *argc, char ***argv)
{
    (void)argc; (void)argv;
    if (sodium_init() < 0) abort();
    return 0;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    net_reset(&g_net);
    memset(g_side, 0, sizeof(g_side));
    g_ep[SIDE_A] = (endpoint){&g_net, SIDE_A};
    g_ep[SIDE_B] = (endpoint){&g_net, SIDE_B};
    pigeon_transport ta, tb;
    transport_for(&ta, &g_ep[SIDE_A]);
    transport_for(&tb, &g_ep[SIDE_B]);
    pigeon_test_session_pair_args pa = {
        .initiator = &ta, .responder = &tb,
        .datagrams = k_channels, .datagram_count = DG_CHANNELS,
    };
    pigeon_session *sa = NULL, *sb = NULL;
    // The real handshake, delivered untouched; the primary stream's
    // records (confirm, close) are the only frames it leaves behind.
    FUZZ_ASSERT(pigeon_test_session_pair(&pa, &sa, &sb) == 0 && sa && sb);
    g_net.auto_deliver = false;
    g_side[SIDE_A].s = sa;
    g_side[SIDE_B].s = sb;

    fuzz_cursor c = {data, size, 0};
    for (int i = 0; i < MAX_OPS && fc_left(&c) >= 3; i++) {
        uint8_t op = fc_u8(&c);
        uint8_t a = fc_u8(&c);
        uint8_t b = fc_u8(&c);
        int side = a & 1;
        switch (op % OP_COUNT) {
        case OP_SEND_STREAM: op_send_stream(side, a, b); break;
        case OP_SEND_DATAGRAM: op_send_datagram(side, a, b); break;
        case OP_CLOSE_STREAM: op_close_stream(side, a); break;
        case OP_NET: op_net(a, b, fc_u8(&c)); break;
        case OP_NET_FIFO: op_net(0, 0, 0); break; // deliver the oldest untouched
        case OP_RECV_STREAM: op_recv_stream(side, a); break;
        case OP_RECV_DATAGRAM: op_recv_datagram(side, a); break;
        case OP_ACCEPT: op_accept(side); break;
        case OP_FIN: op_fin(a, b); break;
        default: op_close_session(side); break;
        }
    }

    // Free streams before their sessions.
    for (int s = 0; s < SIDES; s++) {
        for (int k = 0; k < KEYS; k++) {
            if (g_side[s].st[k]) pigeon_stream_free(g_side[s].st[k]);
        }
    }
    pigeon_session_free(sa);
    pigeon_session_free(sb);
    net_reset(&g_net);
    return 0;
}
