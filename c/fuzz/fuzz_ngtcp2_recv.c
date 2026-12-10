// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// The ngtcp2 transport's receive side without a network (🎯T73.12): the
// real ngtcp2 callbacks (stream open, stream data, reset, stop-sending,
// close, acks, datagrams) interleaved with the framed reads, accepts,
// resets and releases the application makes. It #includes the transport
// (its test seam) and runs with t->conn == NULL, as
// c/test/test_ngtcp2_fin.c does.
//
// Input: a sequence of operations [op u8][arg u8] (+ [len u16][bytes] for
// data). After each one the harness checks the slot table's invariants:
// budgets, ring bounds, accept-queue consistency and handle generations.

#include "../src/ngtcp2_transport.c"

#include "fuzz_common.h"

#define FUZZ_HANDLES 8
#define FUZZ_DATA_MAX 4096
#define FUZZ_STREAM_IDS 24

static pigeon_ngtcp2_transport *g_t;

int LLVMFuzzerInitialize(int *argc, char ***argv)
{
    (void)argc; (void)argv;
    if (sodium_init() < 0) abort();
    g_t = (pigeon_ngtcp2_transport *)calloc(1, sizeof(*g_t));
    if (!g_t) abort();
    return 0;
}

static void reset_transport(pigeon_ngtcp2_transport *t)
{
    memset(t, 0, sizeof(*t));
    t->fd = -1;
    t->stream_id = 0; // the primary is client stream 0
    for (int i = 0; i < PIGEON_NGTCP2_MAX_SLOTS; i++) t->slots[i].stream_id = -1;
    pthread_mutex_init(&t->io_mu, NULL);
    pthread_cond_init(&t->io_idle, NULL);
    t->io_ready = true;
    bind_primary(t);
}

// Stream IDs the input names: the primary (0), peer bidi streams
// (0b01), local bidi streams (0b00) and a uni stream or two.
static int64_t stream_id_of(uint8_t b)
{
    unsigned k = b % FUZZ_STREAM_IDS;
    if (k == 0) return 0;
    if (k < 17) return (int64_t)(k - 1) * 4 + 1; // peer-opened bidi
    if (k < 22) return (int64_t)(k - 16) * 4;    // local bidi
    return (int64_t)(k - 22) * 4 + 3;            // server uni
}

static void check_invariants(const pigeon_ngtcp2_transport *t)
{
    unsigned peer = 0, local = 0, queued = 0;
    for (int i = 0; i < PIGEON_NGTCP2_MAX_SLOTS; i++) {
        const pigeon_ngtcp2_stream_slot *s = &t->slots[i];
        if (!s->in_use) {
            FUZZ_ASSERT(s->recv_buf.buf == NULL && s->send_head == NULL);
            continue;
        }
        FUZZ_ASSERT(s->recv_buf.used <= s->recv_buf.cap);
        FUZZ_ASSERT(s->recv_buf.cap <= PIGEON_NGTCP2_STREAM_WINDOW);
        FUZZ_ASSERT(s->readers == 0 && s->senders == 0); // nothing left inside
        if (i == PRIMARY_SLOT) continue;
        if (s->peer_opened) peer++;
        else local++;
        if (s->queued) queued++;
        // No two live slots share a stream.
        for (int j = i + 1; j < PIGEON_NGTCP2_MAX_SLOTS; j++) {
            FUZZ_ASSERT(!t->slots[j].in_use || t->slots[j].stream_id != s->stream_id);
        }
    }
    FUZZ_ASSERT(peer == t->peer_streams && peer <= PIGEON_NGTCP2_MAX_PEER_STREAMS);
    FUZZ_ASSERT(local == t->local_streams && local <= PIGEON_NGTCP2_MAX_LOCAL_STREAMS);
    FUZZ_ASSERT(queued == (unsigned)t->accept_count);
    FUZZ_ASSERT(t->dgram_count >= 0 && t->dgram_count <= PIGEON_NGTCP2_DGRAM_QUEUE);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    pigeon_ngtcp2_transport *t = g_t;
    reset_transport(t);
    pigeon_stream_handle *handles[FUZZ_HANDLES] = {0};
    handles[0] = pigeon_ngtcp2_transport_primary_handle(t);
    static uint8_t buf[PIGEON_NGTCP2_STREAM_WINDOW];

    fuzz_cursor c = {data, size, 0};
    while (fc_left(&c) >= 2) {
        uint8_t op = fc_u8(&c);
        uint8_t arg = fc_u8(&c);
        int64_t id = stream_id_of(arg);
        pigeon_stream_handle **slot_h = &handles[(arg >> 5) % FUZZ_HANDLES];
        // Bits 6 and 7 of op are flags (FIN, app error, deadline mode).
        switch ((op & 0x3f) % 19) {
        case 0:
            (void)stream_open_cb(NULL, id, t);
            break;
        case 1: {
            size_t want = fc_u16(&c) % (FUZZ_DATA_MAX + 1);
            size_t got = 0;
            const uint8_t *p = fc_take(&c, want, &got);
            uint32_t flags = (op & 0x80) ? NGTCP2_STREAM_DATA_FLAG_FIN : 0;
            int rv = recv_stream_data_cb(NULL, flags, id, 0, p, got, t, NULL);
            FUZZ_ASSERT(rv == 0 || (rv == NGTCP2_ERR_CALLBACK_FAILURE && t->broken));
            t->broken = false; // keep exercising the rest of the input
            break;
        }
        case 2:
            (void)stream_close_cb(NULL, (op & 0x80) ? NGTCP2_STREAM_CLOSE_FLAG_APP_ERROR_CODE_SET : 0,
                                  id, 0, t, NULL);
            break;
        case 3:
            (void)stream_reset_cb(NULL, id, 0, 0, t, NULL);
            break;
        case 4:
            (void)stream_stop_sending_cb(NULL, id, 0, t, NULL);
            break;
        case 5: {
            pigeon_stream_handle *h = NULL;
            if (transport_accept_stream(t, &h) == 0) {
                FUZZ_ASSERT(h != NULL);
                *slot_h = h;
            }
            break;
        }
        case 6: {
            size_t cap = (size_t)fc_u16(&c) * 8;
            if (cap > sizeof(buf)) cap = sizeof(buf);
            size_t n = 0;
            int rv = transport_recv_on_stream(t, *slot_h, buf, cap, &n);
            FUZZ_ASSERT(rv == -1 || rv == 0 || rv == PIGEON_TRANSPORT_STREAM_END ||
                        rv == PIGEON_TRANSPORT_TIMEOUT || rv == PIGEON_TRANSPORT_FRAME_TOO_LARGE);
            if (rv == 0) FUZZ_ASSERT(n <= cap);
            break;
        }
        case 7:
            (void)transport_reset_stream(t, *slot_h);
            break;
        case 8:
            transport_release_stream(t, *slot_h);
            break;
        case 9: {
            // Writes need ngtcp2: with no connection they must fail cleanly.
            uint8_t msg[8] = {0};
            FUZZ_ASSERT(transport_send_on_stream(t, *slot_h, msg, arg % sizeof(msg)) == -1);
            FUZZ_ASSERT(transport_close_stream(t, *slot_h) == -1);
            break;
        }
        case 10: {
            size_t want = fc_u16(&c) % (FUZZ_DATA_MAX + 1);
            size_t got = 0;
            const uint8_t *p = fc_take(&c, want, &got);
            FUZZ_ASSERT(recv_datagram_cb(NULL, 0, p, got, t) == 0);
            break;
        }
        case 11: {
            size_t cap = fc_u16(&c);
            if (cap > sizeof(buf)) cap = sizeof(buf);
            size_t n = 0;
            int rv = transport_recv_datagram(t, buf, cap, &n);
            if (rv == 0) FUZZ_ASSERT(n <= cap);
            break;
        }
        case 12:
            (void)acked_stream_data_offset_cb(NULL, id, (uint64_t)arg * 37, fc_u16(&c), t, NULL);
            break;
        case 13:
            (void)transport_set_read_deadline(t, (op & 0x80) ? 0 : arg,
                                              (op & 0x40) ? PIGEON_TRANSPORT_DEADLINE_FROM_FIRST_BYTE : 0);
            break;
        case 14: {
            // The relay's greeting ack (a frame the relay controls), read
            // as each role would. It may adopt an instance ID and a listen
            // capability from the bytes.
            t->role = (pigeon_role)(arg % 4);
            if (arg & 0x10) strcpy(t->instance_id, "preset");
            else t->instance_id[0] = '\0';
            int rv = read_greeting_ack(t);
            FUZZ_ASSERT(rv == 0 || rv == -1);
            FUZZ_ASSERT(memchr(t->instance_id, '\0', sizeof(t->instance_id)) != NULL);
            break;
        }
        case 15: {
            // The relay's ownership challenge: a frame of exactly 32 bytes
            // is answered with the capability (the write then fails: no
            // connection); a key proof needs the TLS exporter, which a
            // transport with no TLS object cannot give, so it fails
            // before the proof (🎯T97.15).
            uint8_t cap[PIGEON_LISTEN_CAPABILITY_LEN] = {0};
            pigeon_keypair kp;
            memset(&kp, 0x11, sizeof(kp));
            pigeon_ngtcp2_config cfg;
            memset(&cfg, 0, sizeof(cfg));
            t->role = (arg & 1) ? PIGEON_ROLE_REGISTER : PIGEON_ROLE_LISTEN;
            cfg.listen_capability = (arg & 2) ? cap : NULL;
            cfg.identity = (arg & 4) ? &kp : NULL;
            FUZZ_ASSERT(answer_relay_challenge(t, &cfg) == -1);
            // The proof itself over a challenge the relay chose (arg 0
            // gives the all-zero point, which must fail), the role
            // byte, and a fixed binding.
            uint8_t chal[PIGEON_RELAY_AUTH_CHALLENGE_LEN];
            uint8_t binding[PIGEON_RELAY_AUTH_BINDING_LEN];
            uint8_t proof[PIGEON_RELAY_AUTH_PROOF_LEN];
            memset(chal, arg, sizeof(chal));
            memset(binding, 0x5a, sizeof(binding));
            int prv = pigeon_relay_auth_proof(&kp, (uint8_t)(op >> 6), "preset", 6,
                                              chal, binding, proof);
            FUZZ_ASSERT(prv == 0 || prv == -1);
            if (arg == 0) FUZZ_ASSERT(prv == -1);
            break;
        }
        case 17:
            // The cap (🎯T97.11 L4) is independent of the deadline.
            FUZZ_ASSERT(transport_set_read_cap(t, (op & 0x80) ? 0 : arg) == 0);
            break;
        case 18: {
            // Datagrams that arrived before key confirmation (section 7):
            // some may go, none may appear.
            int before = t->dgram_count;
            transport_discard_datagrams(t);
            FUZZ_ASSERT(t->dgram_count >= 0 && t->dgram_count <= before);
            break;
        }
        default:
            // MAX_STREAMS from the peer. With no connection the callback
            // must not run (it opens a stream through ngtcp2), so only the
            // already-bound case is exercised.
            t->stream_id = 0;
            FUZZ_ASSERT(extend_max_local_streams_bidi_cb(NULL, (uint64_t)arg << 8, t) == 0);
            break;
        }
        check_invariants(t);
    }
    pigeon_ngtcp2_transport_close(t);
    for (int i = 0; i < PIGEON_NGTCP2_MAX_SLOTS; i++) {
        FUZZ_ASSERT(t->slots[i].recv_buf.buf == NULL && t->slots[i].send_head == NULL);
    }
    FUZZ_ASSERT(t->dgram_count == 0);
    pthread_cond_destroy(&t->io_idle);
    pthread_mutex_destroy(&t->io_mu);
    return 0;
}
