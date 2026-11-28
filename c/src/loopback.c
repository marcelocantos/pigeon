// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#include "pigeon/loopback.h"
#include "pigeon/noise.h"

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
};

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
    if (e->accept_count == 0) return -1;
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
    if (!me || !me->in_use) return -1;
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
    (void)ud;
    loop_stream *me = (loop_stream *)h;
    if (!me || !me->in_use) return -1;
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
    if (!e->peer) return -1;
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
    if (e->dgram_count == 0) return -1;
    size_t n = e->dgram_lens[e->dgram_head];
    if (n > buf_len) return -1;
    memcpy(buf, e->dgrams[e->dgram_head], n);
    e->dgram_head = (e->dgram_head + 1) % LOOP_MAX_PENDING;
    e->dgram_count--;
    *out_len = n;
    return 0;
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

// Session purpose, message 1: RL = 0 selects the default route
// (docs/protocol-v2.md section 6.7). Message 2 is empty.
#define TEST_PAIR_PAYLOAD1_LEN 1
#define TEST_PAIR_MESSAGE1_LEN (PIGEON_NOISE_MESSAGE1_OVERHEAD + TEST_PAIR_PAYLOAD1_LEN)
#define TEST_PAIR_MESSAGE2_LEN PIGEON_NOISE_MESSAGE2_OVERHEAD

static const char k_test_pair_prologue_version[] = "pigeon/v2";
static const char k_test_pair_prologue_purpose[] = "session";
#define TEST_PAIR_PROLOGUE_LEN \
    (sizeof(k_test_pair_prologue_version) - 1 + sizeof(k_test_pair_prologue_purpose) - 1 + \
     PIGEON_INSTANCE_ID_LEN)

// Runs messages 1 and 2 over the transports and finishes both sides.
static int test_pair_handshake(const pigeon_test_session_pair_args *a,
                               const pigeon_keypair *ini, const pigeon_keypair *res,
                               const uint8_t psk[PIGEON_NOISE_PSK_LEN],
                               pigeon_stream_handle **ini_primary,
                               pigeon_stream_handle **res_primary,
                               pigeon_noise_result **ini_result,
                               pigeon_noise_result **res_result)
{
    // Prologue (section 6.3): "pigeon/v2" || purpose || relay instance ID.
    uint8_t prologue[TEST_PAIR_PROLOGUE_LEN];
    char instance_id[PIGEON_INSTANCE_ID_LEN + 1];
    if (pigeon_instance_id_from_public_key(res->public_key, instance_id, sizeof(instance_id)) != 0) {
        return -1;
    }
    size_t off = 0;
    memcpy(prologue + off, k_test_pair_prologue_version, sizeof(k_test_pair_prologue_version) - 1);
    off += sizeof(k_test_pair_prologue_version) - 1;
    memcpy(prologue + off, k_test_pair_prologue_purpose, sizeof(k_test_pair_prologue_purpose) - 1);
    off += sizeof(k_test_pair_prologue_purpose) - 1;
    memcpy(prologue + off, instance_id, PIGEON_INSTANCE_ID_LEN);

    pigeon_noise_handshake *ih = NULL;
    pigeon_noise_handshake *rh = NULL;
    int rv = -1;
    uint8_t msg1[TEST_PAIR_MESSAGE1_LEN];
    uint8_t msg2[TEST_PAIR_MESSAGE2_LEN];
    uint8_t payload[TEST_PAIR_PAYLOAD1_LEN] = {0};
    uint8_t rx[TEST_PAIR_MESSAGE1_LEN];
    size_t n = 0;
    size_t payload_len = 0;
    const pigeon_transport *it = a->initiator;
    const pigeon_transport *rt = a->responder;

    if (pigeon_noise_initiator_new(&ih, ini->private_key, res->public_key,
                                   prologue, sizeof(prologue)) != PIGEON_NOISE_OK) goto out;
    if (pigeon_noise_responder_new(&rh, res->private_key,
                                   prologue, sizeof(prologue)) != PIGEON_NOISE_OK) goto out;

    // The initiator's first stream is the primary stream (section 4).
    if (it->open_stream(it->userdata, ini_primary) != 0) goto out;
    if (pigeon_noise_write_message1(ih, payload, sizeof(payload),
                                    msg1, sizeof(msg1), &n) != PIGEON_NOISE_OK) goto out;
    if (it->send_on_stream(it->userdata, *ini_primary, msg1, n) != 0) goto out;

    if (rt->accept_stream(rt->userdata, res_primary) != 0) goto out;
    if (rt->recv_on_stream(rt->userdata, *res_primary, rx, sizeof(rx), &n) != 0) goto out;
    if (n != TEST_PAIR_MESSAGE1_LEN) goto out;
    if (pigeon_noise_read_message1(rh, rx, n, payload, sizeof(payload),
                                   &payload_len) != PIGEON_NOISE_OK) goto out;
    if (payload_len != TEST_PAIR_PAYLOAD1_LEN || payload[0] != 0) goto out;
    if (pigeon_noise_write_message2(rh, psk, NULL, 0, msg2, sizeof(msg2), &n) != PIGEON_NOISE_OK) goto out;
    if (rt->send_on_stream(rt->userdata, *res_primary, msg2, n) != 0) goto out;

    if (it->recv_on_stream(it->userdata, *ini_primary, rx, sizeof(rx), &n) != 0) goto out;
    if (n != TEST_PAIR_MESSAGE2_LEN) goto out;
    if (pigeon_noise_read_message2(ih, psk, rx, n, NULL, 0, &payload_len) != PIGEON_NOISE_OK) goto out;

    if (pigeon_noise_handshake_finish(ih, ini_result) != PIGEON_NOISE_OK) goto out;
    if (pigeon_noise_handshake_finish(rh, res_result) != PIGEON_NOISE_OK) goto out;
    rv = 0;
out:
    pigeon_noise_handshake_free(ih);
    pigeon_noise_handshake_free(rh);
    return rv;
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

    // Fresh static keys and a fresh psk: no key is ever supplied.
    pigeon_keypair ini, res;
    uint8_t psk[PIGEON_NOISE_PSK_LEN];
    pigeon_stream_handle *ini_primary = NULL;
    pigeon_stream_handle *res_primary = NULL;
    pigeon_noise_result *ini_result = NULL;
    pigeon_noise_result *res_result = NULL;
    int rv = -1;
    if (pigeon_generate_keypair(&ini) != 0 || pigeon_generate_keypair(&res) != 0) goto out;
    pigeon_random_bytes(psk, sizeof(psk));
    if (test_pair_handshake(args, &ini, &res, psk, &ini_primary, &res_primary,
                            &ini_result, &res_result) != 0) {
        goto out;
    }

    // The initiator sends its confirm record first; the responder's
    // session exists only once that record verifies (section 7).
    pigeon_session_args ia = {
        .handshake = ini_result,
        .transport = it,
        .primary = ini_primary,
        .datagrams = args->datagrams,
        .datagram_count = args->datagram_count,
    };
    pigeon_session_args ra = ia;
    ra.handshake = res_result;
    ra.transport = rt;
    ra.primary = res_primary;
    if (pigeon_session_new(&ia, out_initiator) != PIGEON_OK) goto out;
    if (pigeon_session_new(&ra, out_responder) != PIGEON_OK) {
        pigeon_session_free(*out_initiator);
        *out_initiator = NULL;
        goto out;
    }
    rv = 0;
out:
    pigeon_noise_result_free(ini_result);
    pigeon_noise_result_free(res_result);
    pigeon_secure_zero(&ini, sizeof(ini));
    pigeon_secure_zero(&res, sizeof(res));
    pigeon_secure_zero(psk, sizeof(psk));
    return rv;
}
