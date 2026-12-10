// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#include "pigeon/loopback.h"
#include "pigeon/noise.h"
#include "pigeon/pairing.h"
#include "pigeon/connect.h"

#include <stdlib.h>
#include <string.h>

#define LOOP_MAX_STREAMS 32
#define LOOP_MAX_PENDING 64

typedef struct loop_stream {
    int id;
    uint8_t *msgs[LOOP_MAX_PENDING]; // heap-allocated, sized PIGEON_MAX_MSG
    size_t   msg_lens[LOOP_MAX_PENDING];
    int      msg_head, msg_tail, msg_count;
    bool     in_use;
    bool     accepted;
    bool     write_closed; // this side sent STREAM FIN
    bool     peer_fin;     // the peer sent STREAM FIN
    bool     reset;        // either side sent RESET_STREAM
} loop_stream;

struct pigeon_loopback_endpoint {
    loop_stream  streams[LOOP_MAX_STREAMS];

    // Inbound datagram ringbuffer.
    uint8_t *dgrams[LOOP_MAX_PENDING];   // heap-allocated, sized PIGEON_MAX_MSG + 64
    size_t   dgram_lens[LOOP_MAX_PENDING];
    int      dgram_head, dgram_tail, dgram_count;

    // Stream IDs awaiting accept.
    int accept_queue[LOOP_MAX_STREAMS];
    int accept_head, accept_tail, accept_count;

    struct pigeon_loopback_endpoint *peer;

    // Connection control (🎯T73.12). An abort on either endpoint closes
    // the pair: every later call on both fails. The deadline is recorded
    // only: loopback reads never block.
    bool     aborted;
    uint64_t abort_code;
    uint32_t deadline_ms;
    unsigned deadline_flags;
};

static bool lb_dead(const pigeon_loopback_endpoint *e)
{
    return !e || e->aborted;
}

static void free_stream(loop_stream *s)
{
    for (int i = 0; i < LOOP_MAX_PENDING; i++) {
        free(s->msgs[i]);
        s->msgs[i] = NULL;
    }
}

static loop_stream *lb_alloc_stream(pigeon_loopback_endpoint *e)
{
    for (int i = 0; i < LOOP_MAX_STREAMS; i++) {
        if (!e->streams[i].in_use) {
            free_stream(&e->streams[i]);
            memset(&e->streams[i], 0, sizeof(e->streams[i]));
            e->streams[i].in_use = true;
            e->streams[i].id = i;
            return &e->streams[i];
        }
    }
    return NULL;
}

static int lb_open_stream(void *ud, pigeon_stream_handle **out)
{
    pigeon_loopback_endpoint *e = (pigeon_loopback_endpoint *)ud;
    if (lb_dead(e)) return -1;
    loop_stream *me = lb_alloc_stream(e);
    if (!me) return -1;
    pigeon_loopback_endpoint *p = e->peer;
    if (!p) return -1;
    if (p->streams[me->id].in_use) return -1;
    free_stream(&p->streams[me->id]);
    memset(&p->streams[me->id], 0, sizeof(p->streams[me->id]));
    p->streams[me->id].in_use = true;
    p->streams[me->id].id = me->id;
    p->accept_queue[p->accept_tail] = me->id;
    p->accept_tail = (p->accept_tail + 1) % LOOP_MAX_STREAMS;
    p->accept_count++;
    *out = (pigeon_stream_handle *)me;
    return 0;
}

static int lb_accept_stream(void *ud, pigeon_stream_handle **out)
{
    pigeon_loopback_endpoint *e = (pigeon_loopback_endpoint *)ud;
    if (lb_dead(e) || e->accept_count == 0) return -1;
    int id = e->accept_queue[e->accept_head];
    e->accept_head = (e->accept_head + 1) % LOOP_MAX_STREAMS;
    e->accept_count--;
    if (id < 0 || id >= LOOP_MAX_STREAMS) return -1;
    if (!e->streams[id].in_use) return -1;
    e->streams[id].accepted = true;
    *out = (pigeon_stream_handle *)&e->streams[id];
    return 0;
}

static int lb_send_on_stream(void *ud, pigeon_stream_handle *h,
                             const uint8_t *data, size_t len)
{
    pigeon_loopback_endpoint *e = (pigeon_loopback_endpoint *)ud;
    loop_stream *me = (loop_stream *)h;
    if (lb_dead(e) || !me || !me->in_use) return -1;
    if (!e->peer) return -1;
    loop_stream *peer = &e->peer->streams[me->id];
    if (!peer->in_use) return -1;
    if (me->write_closed || me->reset || peer->reset) return -1;
    if (peer->msg_count >= LOOP_MAX_PENDING) return -1;
    if (len > PIGEON_MAX_MSG) return -1;
    if (!peer->msgs[peer->msg_tail]) {
        peer->msgs[peer->msg_tail] = (uint8_t *)malloc(PIGEON_MAX_MSG);
        if (!peer->msgs[peer->msg_tail]) return -1;
    }
    memcpy(peer->msgs[peer->msg_tail], data, len);
    peer->msg_lens[peer->msg_tail] = len;
    peer->msg_tail = (peer->msg_tail + 1) % LOOP_MAX_PENDING;
    peer->msg_count++;
    return 0;
}

static int lb_recv_on_stream(void *ud, pigeon_stream_handle *h,
                             uint8_t *buf, size_t buf_len, size_t *out_len)
{
    loop_stream *me = (loop_stream *)h;
    if (lb_dead((pigeon_loopback_endpoint *)ud) || !me || !me->in_use) return -1;
    if (me->reset) return -1;
    if (me->msg_count == 0) return me->peer_fin ? PIGEON_TRANSPORT_STREAM_END : -1;
    size_t n = me->msg_lens[me->msg_head];
    if (n > buf_len) return -1;
    memcpy(buf, me->msgs[me->msg_head], n);
    me->msg_head = (me->msg_head + 1) % LOOP_MAX_PENDING;
    me->msg_count--;
    *out_len = n;
    return 0;
}

static int lb_close_stream(void *ud, pigeon_stream_handle *h)
{
    pigeon_loopback_endpoint *e = (pigeon_loopback_endpoint *)ud;
    loop_stream *me = (loop_stream *)h;
    if (!me || !me->in_use) return -1;
    me->write_closed = true;
    if (e && e->peer && me->id >= 0 && me->id < LOOP_MAX_STREAMS) {
        e->peer->streams[me->id].peer_fin = true;
    }
    return 0;
}

static int lb_reset_stream(void *ud, pigeon_stream_handle *h)
{
    pigeon_loopback_endpoint *e = (pigeon_loopback_endpoint *)ud;
    loop_stream *me = (loop_stream *)h;
    if (!me || !me->in_use) return -1;
    me->reset = true;
    if (e && e->peer && me->id >= 0 && me->id < LOOP_MAX_STREAMS) {
        loop_stream *peer = &e->peer->streams[me->id];
        peer->reset = true;
        free_stream(peer);
        peer->msg_head = peer->msg_tail = peer->msg_count = 0;
    }
    return 0;
}

static int lb_send_datagram(void *ud, const uint8_t *data, size_t len)
{
    pigeon_loopback_endpoint *e = (pigeon_loopback_endpoint *)ud;
    if (lb_dead(e) || !e->peer) return -1;
    pigeon_loopback_endpoint *p = e->peer;
    if (p->dgram_count >= LOOP_MAX_PENDING) return -1;
    if (len > PIGEON_MAX_MSG + 64) return -1;
    if (!p->dgrams[p->dgram_tail]) {
        p->dgrams[p->dgram_tail] = (uint8_t *)malloc(PIGEON_MAX_MSG + 64);
        if (!p->dgrams[p->dgram_tail]) return -1;
    }
    memcpy(p->dgrams[p->dgram_tail], data, len);
    p->dgram_lens[p->dgram_tail] = len;
    p->dgram_tail = (p->dgram_tail + 1) % LOOP_MAX_PENDING;
    p->dgram_count++;
    return 0;
}

static int lb_recv_datagram(void *ud, uint8_t *buf, size_t buf_len, size_t *out_len)
{
    pigeon_loopback_endpoint *e = (pigeon_loopback_endpoint *)ud;
    if (lb_dead(e) || e->dgram_count == 0) return -1;
    size_t n = e->dgram_lens[e->dgram_head];
    if (n > buf_len) return -1;
    memcpy(buf, e->dgrams[e->dgram_head], n);
    e->dgram_head = (e->dgram_head + 1) % LOOP_MAX_PENDING;
    e->dgram_count--;
    *out_len = n;
    return 0;
}

static int lb_set_read_cap(void *ud, uint32_t timeout_ms)
{
    (void)timeout_ms; // loopback reads never block
    return ud ? 0 : -1;
}

static void lb_discard_datagrams(void *ud)
{
    pigeon_loopback_endpoint *e = (pigeon_loopback_endpoint *)ud;
    if (!e) return;
    e->dgram_head = e->dgram_tail = e->dgram_count = 0;
}

static int lb_set_read_deadline(void *ud, uint32_t timeout_ms, unsigned flags)
{
    pigeon_loopback_endpoint *e = (pigeon_loopback_endpoint *)ud;
    if (!e) return -1;
    e->deadline_ms = timeout_ms;
    e->deadline_flags = timeout_ms > 0 ? flags : 0;
    return 0;
}

static void lb_abort(void *ud, uint64_t app_error_code)
{
    pigeon_loopback_endpoint *e = (pigeon_loopback_endpoint *)ud;
    if (!e || e->aborted) return;
    e->aborted = true;
    e->abort_code = app_error_code;
    // The peer sees the connection close with the same code.
    if (e->peer && !e->peer->aborted) {
        e->peer->aborted = true;
        e->peer->abort_code = app_error_code;
    }
}

bool pigeon_loopback_aborted(const pigeon_loopback_endpoint *e, uint64_t *app_error_code)
{
    if (!e || !e->aborted) return false;
    if (app_error_code) *app_error_code = e->abort_code;
    return true;
}

uint32_t pigeon_loopback_read_deadline(const pigeon_loopback_endpoint *e, unsigned *flags)
{
    if (flags) *flags = e ? e->deadline_flags : 0;
    return e ? e->deadline_ms : 0;
}

pigeon_loopback_endpoint *pigeon_loopback_new(void)
{
    return (pigeon_loopback_endpoint *)calloc(1, sizeof(pigeon_loopback_endpoint));
}

void pigeon_loopback_pair(pigeon_loopback_endpoint *a,
                          pigeon_loopback_endpoint *b)
{
    if (a) a->peer = b;
    if (b) b->peer = a;
}

void pigeon_loopback_fill_transport(pigeon_transport *t,
                                    pigeon_loopback_endpoint *e)
{
    memset(t, 0, sizeof(*t));
    t->userdata        = e;
    t->open_stream     = lb_open_stream;
    t->accept_stream   = lb_accept_stream;
    t->send_on_stream  = lb_send_on_stream;
    t->recv_on_stream  = lb_recv_on_stream;
    t->close_stream    = lb_close_stream;
    t->reset_stream    = lb_reset_stream;
    t->send_datagram   = lb_send_datagram;
    t->recv_datagram   = lb_recv_datagram;
    t->set_read_deadline = lb_set_read_deadline;
    t->abort           = lb_abort;
    t->set_read_cap    = lb_set_read_cap;
    t->discard_datagrams = lb_discard_datagrams;
}

void pigeon_loopback_free(pigeon_loopback_endpoint *e)
{
    if (!e) return;
    for (int i = 0; i < LOOP_MAX_STREAMS; i++) {
        free_stream(&e->streams[i]);
    }
    for (int i = 0; i < LOOP_MAX_PENDING; i++) {
        free(e->dgrams[i]);
    }
    free(e);
}

// --- In-memory session handshake (tests only) ---

// The responder's record lookup: the one record this pair holds.
static int test_pair_lookup(void *userdata, const uint8_t peer_static[PIGEON_NOISE_KEY_LEN],
                            pigeon_pairing_record *out)
{
    const pigeon_pairing_record *rec = (const pigeon_pairing_record *)userdata;
    if (memcmp(rec->peer_static_public, peer_static, PIGEON_NOISE_KEY_LEN) != 0) return -1;
    *out = *rec;
    return 0;
}

// Fills the record one side of a pairing would store (section 9).
static int test_pair_record(pigeon_pairing_record *r, uint8_t role,
                            const pigeon_keypair *local, const pigeon_keypair *peer,
                            const uint8_t secret[PIGEON_NOISE_PSK_LEN])
{
    memset(r, 0, sizeof(*r));
    r->role = role;
    memcpy(r->local_static_public, local->public_key, PIGEON_NOISE_KEY_LEN);
    memcpy(r->peer_static_public, peer->public_key, PIGEON_NOISE_KEY_LEN);
    memcpy(r->pairing_secret, secret, PIGEON_NOISE_PSK_LEN);
    return pigeon_instance_id_from_public_key(peer->public_key, r->peer_instance_id,
                                              sizeof(r->peer_instance_id));
}

int pigeon_test_session_pair(const pigeon_test_session_pair_args *args,
                             pigeon_session **out_initiator,
                             pigeon_session **out_responder)
{
    if (!args || !args->initiator || !args->responder || !out_initiator || !out_responder) {
        return -1;
    }
    *out_initiator = NULL;
    *out_responder = NULL;
    const pigeon_transport *it = args->initiator;
    const pigeon_transport *rt = args->responder;
    if (!it->open_stream || !it->send_on_stream || !it->recv_on_stream ||
        !rt->accept_stream || !rt->send_on_stream || !rt->recv_on_stream) {
        return -1;
    }

    // Fresh static keys and a fresh pairing secret: no key is ever
    // supplied. The two records are what a pairing would have stored.
    pigeon_keypair ini, res;
    uint8_t secret[PIGEON_NOISE_PSK_LEN];
    pigeon_pairing_record ini_rec, res_rec;
    pigeon_session_handshake *ih = NULL;
    pigeon_session_handshake *rh = NULL;
    int rv = -1;
    if (pigeon_generate_keypair(&ini) != 0 || pigeon_generate_keypair(&res) != 0) goto out;
    pigeon_random_bytes(secret, sizeof(secret));
    if (test_pair_record(&ini_rec, PIGEON_PAIRING_ROLE_INITIATOR, &ini, &res, secret) != 0 ||
        test_pair_record(&res_rec, PIGEON_PAIRING_ROLE_RESPONDER, &res, &ini, secret) != 0) {
        goto out;
    }

    // The initiator's first stream is the primary stream (section 4).
    pigeon_stream_handle *ini_primary = NULL;
    pigeon_stream_handle *res_primary = NULL;
    pigeon_noise_static_key ini_key, res_key;
    pigeon_noise_static_key_from_keypair(&ini_key, &ini);
    pigeon_noise_static_key_from_keypair(&res_key, &res);
    if (it->open_stream(it->userdata, &ini_primary) != 0) goto out;
    // No relay, so no admission challenge: supply one (section 5.5).
    uint8_t challenge[PIGEON_ADMIT_CHALLENGE_LEN];
    pigeon_random_bytes(challenge, sizeof(challenge));
    pigeon_session_handshake_args ia = {
        .identity = &ini_key,
        .record = &ini_rec,
        .challenge = challenge,
        .transport = it,
        .primary = ini_primary,
        .datagrams = args->datagrams,
        .datagram_count = args->datagram_count,
    };
    if (pigeon_session_handshake_initiator_new(&ia, &ih) != PIGEON_OK) goto out;
    if (pigeon_session_handshake_write_message1(ih) != PIGEON_OK) goto out;

    if (rt->accept_stream(rt->userdata, &res_primary) != 0) goto out;
    pigeon_session_handshake_args ra = {
        .identity = &res_key,
        .lookup = test_pair_lookup,
        .lookup_userdata = &res_rec,
        .transport = rt,
        .primary = res_primary,
        .datagrams = args->datagrams,
        .datagram_count = args->datagram_count,
    };
    if (pigeon_session_handshake_responder_new(&ra, &rh) != PIGEON_OK) goto out;
    if (pigeon_session_handshake_read_message1(rh) != PIGEON_OK) goto out;

    // The initiator sends its confirm record first; the responder's
    // session exists only once that record verifies (section 7).
    if (pigeon_session_handshake_read_message2(ih, out_initiator) != PIGEON_OK) goto out;
    if (pigeon_session_handshake_read_confirm(rh, out_responder) != PIGEON_OK) {
        pigeon_session_free(*out_initiator);
        *out_initiator = NULL;
        goto out;
    }
    rv = 0;
out:
    pigeon_session_handshake_free(ih);
    pigeon_session_handshake_free(rh);
    pigeon_pairing_record_wipe(&ini_rec);
    pigeon_pairing_record_wipe(&res_rec);
    pigeon_secure_zero(&ini, sizeof(ini));
    pigeon_secure_zero(&res, sizeof(res));
    pigeon_secure_zero(secret, sizeof(secret));
    return rv;
}
