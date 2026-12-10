// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#include "pigeon.h"
#include "loopback.h"
#include "record_internal.h"
#include "session_internal.h"
#include "ctl_transport.h"
#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sodium.h>

static int tests_run = 0;
static int tests_passed = 0;

#define TEST(name) \
    do { \
        tests_run++; \
        printf("  %-50s", name); \
    } while (0)

#define PASS() \
    do { \
        tests_passed++; \
        printf("OK\n"); \
    } while (0)

#define FAIL(msg) \
    do { \
        printf("FAIL: %s\n", msg); \
    } while (0)

// --- Keypair generation ---

static void test_keypair(void)
{
    TEST("keypair generation");
    pigeon_keypair kp;
    int ret = pigeon_generate_keypair(&kp);
    if (ret != 0) { FAIL("generate returned error"); return; }

    // Public key should not be all zeroes.
    uint8_t zero[32] = {0};
    if (memcmp(kp.public_key, zero, 32) == 0) { FAIL("public key is zero"); return; }
    if (memcmp(kp.private_key, zero, 32) == 0) { FAIL("private key is zero"); return; }

    // Two keypairs should differ.
    pigeon_keypair kp2;
    pigeon_generate_keypair(&kp2);
    if (memcmp(kp.private_key, kp2.private_key, 32) == 0) { FAIL("duplicate keys"); return; }

    PASS();
}

// --- Relay ownership proof (🎯T73.10) ---
//
// Frozen cross-language vector shared with relay_auth_test.go
// (TestRelayAuthVector): static private key 0x01..0x20, relay ephemeral
// private key 0x40..0x5f, channel binding E 0x80..0x9f (🎯T97.15).

// Defined with the cross-language vector tests below.
static int hex_decode(const char *hex, uint8_t *buf, size_t buf_len);

static void test_relay_auth_vector(void)
{
    TEST("relay auth proof matches Go vector (T73.10)");
    static const char *want_id = "qqj_9wO1CyKX9PbhNQj3JA";
    static const char *want_register =
        "07a37cbc142093c8b755dc1b10e86cb426374ad16aa853ed0bdfc0b2b86d1c7c"
        "abf949429f768aacea29e7481303eb3b4f7a5bc8f236ae3fff68062cad7b844c";
    static const char *want_listen =
        "07a37cbc142093c8b755dc1b10e86cb426374ad16aa853ed0bdfc0b2b86d1c7c"
        "760cafa7d8674d7802fde7c982e100fb69b912a45bf6f12e0dce88fdae50f052";

    uint8_t priv[32], eph_priv[32], binding[PIGEON_RELAY_AUTH_BINDING_LEN];
    for (int i = 0; i < 32; i++) {
        priv[i] = (uint8_t)(0x01 + i);
        eph_priv[i] = (uint8_t)(0x40 + i);
        binding[i] = (uint8_t)(0x80 + i);
    }
    pigeon_keypair identity, eph;
    if (pigeon_keypair_from_private(&identity, priv) != 0 ||
        pigeon_keypair_from_private(&eph, eph_priv) != 0) {
        FAIL("keypair_from_private"); return;
    }
    char id[PIGEON_INSTANCE_ID_LEN + 1];
    if (pigeon_instance_id_from_public_key(identity.public_key, id, sizeof(id)) != 0 ||
        strcmp(id, want_id) != 0) {
        FAIL("instance ID mismatch"); return;
    }
    uint8_t want[PIGEON_RELAY_AUTH_PROOF_LEN], got[PIGEON_RELAY_AUTH_PROOF_LEN];
    if (pigeon_relay_auth_proof(&identity, PIGEON_RELAY_AUTH_ROLE_REGISTER,
                                id, strlen(id), eph.public_key, binding, got) != 0 ||
        hex_decode(want_register, want, sizeof(want)) != (int)sizeof(want) ||
        memcmp(got, want, sizeof(want)) != 0) {
        FAIL("register proof mismatch"); return;
    }
    if (pigeon_relay_auth_proof(&identity, PIGEON_RELAY_AUTH_ROLE_LISTEN,
                                id, strlen(id), eph.public_key, binding, got) != 0 ||
        hex_decode(want_listen, want, sizeof(want)) != (int)sizeof(want) ||
        memcmp(got, want, sizeof(want)) != 0) {
        FAIL("listen proof mismatch"); return;
    }
    // A low-order (all-zero) challenge yields an all-zero DH result.
    uint8_t zero[32] = {0};
    if (pigeon_relay_auth_proof(&identity, PIGEON_RELAY_AUTH_ROLE_REGISTER,
                                id, strlen(id), zero, binding, got) == 0) {
        FAIL("all-zero DH accepted"); return;
    }
    if (pigeon_relay_auth_proof(&identity, 0x03, id, strlen(id),
                                eph.public_key, binding, got) == 0) {
        FAIL("unknown role accepted"); return;
    }
    if (pigeon_relay_auth_proof(&identity, PIGEON_RELAY_AUTH_ROLE_REGISTER,
                                id, strlen(id), eph.public_key, NULL, got) == 0) {
        FAIL("proof made with no channel binding"); return;
    }
    PASS();
}

// --- Wire framing ---

static void test_framing(void)
{
    TEST("wire framing (4-byte BE length prefix)");
    const char *payload = "test payload";
    size_t len = strlen(payload);
    uint8_t buf[256];

    int frame_len = pigeon_frame_message((const uint8_t *)payload, len, buf, sizeof(buf));
    if (frame_len != (int)(4 + len)) { FAIL("wrong frame length"); return; }

    uint32_t decoded_len = pigeon_read_frame_length(buf);
    if (decoded_len != len) { FAIL("decoded length mismatch"); return; }
    if (memcmp(buf + 4, payload, len) != 0) { FAIL("payload mismatch"); return; }

    PASS();
}

// --- State machine init ---

static void test_state_machine_init(void)
{
    TEST("pairing machine init (responder + initiator)");
    pigeon_responder_machine res;
    pigeon_responder_machine_init(&res);
    if (res.state != PIGEON_RESPONDER_IDLE) { FAIL("wrong responder initial state"); return; }

    pigeon_initiator_machine ini;
    pigeon_initiator_machine_init(&ini);
    if (ini.state != PIGEON_INITIATOR_IDLE) { FAIL("wrong initiator initial state"); return; }

    PASS();
}

// --- State machine transitions (v2 pairing, protocol/pairing.yaml) ---

static int s_register_relay_called;
static int s_mint_token_called;
static int s_write_message2_called;
static int s_verify_confirm_called;
static int s_store_record_called;
static int s_decode_token_called;
static int s_write_message1_called;
static int s_read_message2_called;

static int act_register_relay(void *ctx) { (void)ctx; s_register_relay_called++; return 0; }
static int act_mint_token(void *ctx)     { (void)ctx; s_mint_token_called++;     return 0; }
static int act_write_message2(void *ctx) { (void)ctx; s_write_message2_called++; return 0; }
static int act_verify_confirm(void *ctx) { (void)ctx; s_verify_confirm_called++; return 0; }
static int act_store_record(void *ctx)   { (void)ctx; s_store_record_called++;   return 0; }
static int act_decode_token(void *ctx)   { (void)ctx; s_decode_token_called++;   return 0; }
static int act_write_message1(void *ctx) { (void)ctx; s_write_message1_called++; return 0; }
static int act_read_message2(void *ctx)  { (void)ctx; s_read_message2_called++;  return 0; }

static void test_state_machine_transitions(void)
{
    TEST("responder + initiator full happy paths");

    s_register_relay_called = 0;
    s_mint_token_called = 0;
    s_write_message2_called = 0;
    s_verify_confirm_called = 0;
    s_store_record_called = 0;
    s_decode_token_called = 0;
    s_write_message1_called = 0;
    s_read_message2_called = 0;

    // ----- responder: token, message 1, confirm, verdicts -----
    pigeon_responder_machine res;
    pigeon_responder_machine_init(&res);
    res.actions[PIGEON_PAIRINGCEREMONY_ACTION_REGISTER_RELAY] = act_register_relay;
    res.actions[PIGEON_PAIRINGCEREMONY_ACTION_MINT_TOKEN]     = act_mint_token;
    res.actions[PIGEON_PAIRINGCEREMONY_ACTION_WRITE_MESSAGE2] = act_write_message2;
    res.actions[PIGEON_PAIRINGCEREMONY_ACTION_VERIFY_CONFIRM] = act_verify_confirm;
    res.actions[PIGEON_PAIRINGCEREMONY_ACTION_STORE_RECORD]   = act_store_record;

    if (pigeon_responder_step(&res, PIGEON_PAIRINGCEREMONY_EVENT_PAIR_BEGIN) != 1) { FAIL("responder: step PAIR_BEGIN"); return; }
    if (res.state != PIGEON_RESPONDER_REGISTERING_RELAY) { FAIL("responder: expected REGISTERING_RELAY"); return; }
    if (pigeon_responder_step(&res, PIGEON_PAIRINGCEREMONY_EVENT_RELAY_REGISTERED) != 1) { FAIL("responder: step RELAY_REGISTERED"); return; }
    if (res.state != PIGEON_RESPONDER_WAITING_FOR_MESSAGE1) { FAIL("responder: expected WAITING_FOR_MESSAGE1"); return; }
    if (pigeon_responder_handle_message(&res, PIGEON_PAIRINGCEREMONY_MSG_MESSAGE1) != 1) { FAIL("responder: handle MESSAGE1"); return; }
    if (res.state != PIGEON_RESPONDER_AWAITING_CONFIRM) { FAIL("responder: expected AWAITING_CONFIRM"); return; }
    if (pigeon_responder_handle_message(&res, PIGEON_PAIRINGCEREMONY_MSG_CONFIRM) != 1) { FAIL("responder: handle CONFIRM"); return; }
    if (res.state != PIGEON_RESPONDER_AWAITING_USER_VERDICT) { FAIL("responder: expected AWAITING_USER_VERDICT"); return; }
    if (pigeon_responder_step(&res, PIGEON_PAIRINGCEREMONY_EVENT_USER_ACCEPT) != 1) { FAIL("responder: step USER_ACCEPT"); return; }
    if (res.state != PIGEON_RESPONDER_AWAITING_PEER_VERDICT) { FAIL("responder: expected AWAITING_PEER_VERDICT"); return; }
    if (pigeon_responder_handle_message(&res, PIGEON_PAIRINGCEREMONY_MSG_ACCEPT_TO_RESPONDER) != 1) { FAIL("responder: handle ACCEPT_TO_RESPONDER"); return; }
    if (res.state != PIGEON_RESPONDER_PAIRED) { FAIL("responder: expected PAIRED"); return; }
    if (pigeon_responder_step(&res, PIGEON_PAIRINGCEREMONY_EVENT_ABORT) != 0) { FAIL("responder: PAIRED must be terminal"); return; }

    if (s_register_relay_called != 1) { FAIL("responder: register_relay did not fire"); return; }
    if (s_mint_token_called     != 1) { FAIL("responder: mint_token did not fire"); return; }
    if (s_write_message2_called != 1) { FAIL("responder: write_message2 did not fire"); return; }
    if (s_verify_confirm_called != 1) { FAIL("responder: verify_confirm did not fire"); return; }
    if (s_store_record_called   != 1) { FAIL("responder: store_record did not fire"); return; }

    // ----- initiator: token, message 1, message 2 + confirm, verdicts -----
    pigeon_initiator_machine ini;
    pigeon_initiator_machine_init(&ini);
    ini.actions[PIGEON_PAIRINGCEREMONY_ACTION_DECODE_TOKEN]   = act_decode_token;
    ini.actions[PIGEON_PAIRINGCEREMONY_ACTION_WRITE_MESSAGE1] = act_write_message1;
    ini.actions[PIGEON_PAIRINGCEREMONY_ACTION_READ_MESSAGE2]  = act_read_message2;
    ini.actions[PIGEON_PAIRINGCEREMONY_ACTION_STORE_RECORD]   = act_store_record;

    if (pigeon_initiator_step(&ini, PIGEON_PAIRINGCEREMONY_EVENT_TOKEN_ACCEPTED) != 1) { FAIL("initiator: step TOKEN_ACCEPTED"); return; }
    if (ini.state != PIGEON_INITIATOR_CONNECTING_RELAY) { FAIL("initiator: expected CONNECTING_RELAY"); return; }
    if (pigeon_initiator_step(&ini, PIGEON_PAIRINGCEREMONY_EVENT_RELAY_CONNECTED) != 1) { FAIL("initiator: step RELAY_CONNECTED"); return; }
    if (ini.state != PIGEON_INITIATOR_AWAITING_MESSAGE2) { FAIL("initiator: expected AWAITING_MESSAGE2"); return; }
    if (pigeon_initiator_handle_message(&ini, PIGEON_PAIRINGCEREMONY_MSG_MESSAGE2) != 1) { FAIL("initiator: handle MESSAGE2"); return; }
    if (ini.state != PIGEON_INITIATOR_AWAITING_USER_VERDICT) { FAIL("initiator: expected AWAITING_USER_VERDICT"); return; }
    if (pigeon_initiator_step(&ini, PIGEON_PAIRINGCEREMONY_EVENT_USER_ACCEPT) != 1) { FAIL("initiator: step USER_ACCEPT"); return; }
    if (ini.state != PIGEON_INITIATOR_AWAITING_PEER_VERDICT) { FAIL("initiator: expected AWAITING_PEER_VERDICT"); return; }
    if (pigeon_initiator_handle_message(&ini, PIGEON_PAIRINGCEREMONY_MSG_ACCEPT_TO_INITIATOR) != 1) { FAIL("initiator: handle ACCEPT_TO_INITIATOR"); return; }
    if (ini.state != PIGEON_INITIATOR_PAIRED) { FAIL("initiator: expected PAIRED"); return; }

    if (s_decode_token_called   != 1) { FAIL("initiator: decode_token did not fire"); return; }
    if (s_write_message1_called != 1) { FAIL("initiator: write_message1 did not fire"); return; }
    if (s_read_message2_called  != 1) { FAIL("initiator: read_message2 did not fire"); return; }
    if (s_store_record_called   != 2) { FAIL("initiator: store_record count"); return; }

    // ----- a reject verdict never reaches Paired -----
    pigeon_initiator_machine rej;
    pigeon_initiator_machine_init(&rej);
    (void)pigeon_initiator_step(&rej, PIGEON_PAIRINGCEREMONY_EVENT_TOKEN_ACCEPTED);
    (void)pigeon_initiator_step(&rej, PIGEON_PAIRINGCEREMONY_EVENT_RELAY_CONNECTED);
    (void)pigeon_initiator_handle_message(&rej, PIGEON_PAIRINGCEREMONY_MSG_MESSAGE2);
    if (pigeon_initiator_step(&rej, PIGEON_PAIRINGCEREMONY_EVENT_USER_ACCEPT) != 1) { FAIL("reject: USER_ACCEPT"); return; }
    if (pigeon_initiator_handle_message(&rej, PIGEON_PAIRINGCEREMONY_MSG_REJECT_TO_INITIATOR) != 1) { FAIL("reject: REJECT_TO_INITIATOR"); return; }
    if (rej.state != PIGEON_INITIATOR_REJECTED) { FAIL("reject: expected REJECTED"); return; }

    PASS();
}

// --- Hex helper (relay ownership vector) ---

// Decode a hex string into buf. Returns the number of bytes written on
// success, or -1 if the hex string is malformed or the buffer is too small.
static int hex_decode(const char *hex, uint8_t *buf, size_t buf_len)
{
    size_t hex_len = strlen(hex);
    if (hex_len % 2 != 0 || hex_len / 2 > buf_len) return -1;
    for (size_t i = 0; i < hex_len / 2; i++) {
        unsigned int byte;
        if (sscanf(hex + 2 * i, "%02x", &byte) != 1) return -1;
        buf[i] = (uint8_t)byte;
    }
    return (int)(hex_len / 2);
}

// --- Multi-channel wire helpers (post-T22) ---

static void test_uvarint(void)
{
    TEST("Go-style uvarint encode/decode + reference vectors");

    // Reference vectors verified against Go's encoding/binary.PutUvarint:
    //   0       -> [0x00]
    //   1       -> [0x01]
    //   127     -> [0x7f]
    //   128     -> [0x80, 0x01]
    //   300     -> [0xac, 0x02]
    //   16384   -> [0x80, 0x80, 0x01]
    //   2^63    -> [0x80,0x80,0x80,0x80,0x80,0x80,0x80,0x80,0x80,0x01]
    struct { uint64_t v; uint8_t bytes[10]; size_t n; } cases[] = {
        {0,        {0x00}, 1},
        {1,        {0x01}, 1},
        {127,      {0x7f}, 1},
        {128,      {0x80, 0x01}, 2},
        {300,      {0xac, 0x02}, 2},
        {16384,    {0x80, 0x80, 0x01}, 3},
        {(uint64_t)1 << 63,
                   {0x80,0x80,0x80,0x80,0x80,0x80,0x80,0x80,0x80,0x01}, 10},
    };

    for (size_t i = 0; i < sizeof(cases)/sizeof(cases[0]); i++) {
        uint8_t buf[16];
        int n = pigeon_uvarint_encode(cases[i].v, buf, sizeof(buf));
        if (n != (int)cases[i].n) { FAIL("encode wrong length"); return; }
        if (memcmp(buf, cases[i].bytes, cases[i].n) != 0) { FAIL("encode bytes mismatch"); return; }

        uint64_t out = 0;
        int consumed = pigeon_uvarint_decode(cases[i].bytes, cases[i].n, &out);
        if (consumed != (int)cases[i].n) { FAIL("decode consumed wrong"); return; }
        if (out != cases[i].v) { FAIL("decode value mismatch"); return; }
    }

    // Truncated input -> 0 (need more bytes).
    uint8_t trunc[] = {0x80};
    uint64_t v;
    if (pigeon_uvarint_decode(trunc, 1, &v) != 0) { FAIL("truncated should return 0"); return; }

    // Buffer-too-small on encode.
    uint8_t small[1];
    if (pigeon_uvarint_encode(128, small, 1) >= 0) { FAIL("encode should fail on small buf"); return; }

    PASS();
}

// --- In-process loopback transport ---
//
// A minimal pigeon_transport implementation that wires two sessions
// together inside the same process, with no network. Each side has
// its own stream queues and datagram queue. Tests use this to exercise
// the pigeon_session / pigeon_stream / pigeon_datagram API without
// needing ngtcp2 or a live relay.

#define LOOP_MAX_STREAMS 8

// Single in-flight message on a per-stream / per-datagram queue.
// Allocated on send_*, freed on recv_*; payload sized to the actual
// message length so the test transport's memory tracks real traffic
// rather than preallocating the SDK's PIGEON_MAX_MSG ceiling.
typedef struct loopback_msg {
    struct loopback_msg *next;
    size_t  len;
    uint8_t bytes[];
} loopback_msg;

typedef struct loopback_stream {
    int  id;                          // stream identifier (slot index)
    bool in_use;
    bool accepted;                    // matched by accept_stream on the peer
    bool write_closed;                // peer saw STREAM FIN
    bool reset;                       // peer saw RESET_STREAM
    loopback_msg *msg_head, *msg_tail;
} loopback_stream;

typedef struct loopback_endpoint {
    loopback_stream  streams[LOOP_MAX_STREAMS];
    int              next_stream_id;

    // Datagrams incoming to this endpoint.
    loopback_msg *dgram_head, *dgram_tail;

    // Stream IDs awaiting accept_stream by this endpoint.
    int accept_queue[LOOP_MAX_STREAMS];
    int accept_head, accept_tail, accept_count;

    struct loopback_endpoint *peer;
} loopback_endpoint;

static loopback_msg *loopback_msg_new(const uint8_t *data, size_t len)
{
    loopback_msg *m = (loopback_msg *)malloc(sizeof(*m) + len);
    if (!m) return NULL;
    m->next = NULL;
    m->len  = len;
    memcpy(m->bytes, data, len);
    return m;
}

static void loopback_queue_push(loopback_msg **head, loopback_msg **tail,
                                loopback_msg *m)
{
    if (*tail) (*tail)->next = m;
    else       *head = m;
    *tail = m;
}

static loopback_msg *loopback_queue_pop(loopback_msg **head, loopback_msg **tail)
{
    loopback_msg *m = *head;
    if (!m) return NULL;
    *head = m->next;
    if (!*head) *tail = NULL;
    return m;
}

static void loopback_queue_drain(loopback_msg **head, loopback_msg **tail)
{
    loopback_msg *m;
    while ((m = loopback_queue_pop(head, tail)) != NULL) free(m);
}

static void loopback_endpoint_init(loopback_endpoint *e, loopback_endpoint *peer)
{
    memset(e, 0, sizeof(*e));
    e->peer = peer;
}

static void loopback_endpoint_drain(loopback_endpoint *e)
{
    for (int i = 0; i < LOOP_MAX_STREAMS; i++) {
        loopback_queue_drain(&e->streams[i].msg_head, &e->streams[i].msg_tail);
    }
    loopback_queue_drain(&e->dgram_head, &e->dgram_tail);
}

static loopback_stream *loopback_alloc_stream(loopback_endpoint *e)
{
    for (int i = 0; i < LOOP_MAX_STREAMS; i++) {
        if (!e->streams[i].in_use) {
            loopback_queue_drain(&e->streams[i].msg_head, &e->streams[i].msg_tail);
            memset(&e->streams[i], 0, sizeof(e->streams[i]));
            e->streams[i].in_use = true;
            e->streams[i].id = i;
            return &e->streams[i];
        }
    }
    return NULL;
}

static int loop_open_stream(void *ud, pigeon_stream_handle **out)
{
    loopback_endpoint *e = (loopback_endpoint *)ud;
    loopback_stream *me = loopback_alloc_stream(e);
    if (!me) return -1;
    // Allocate the matching slot on the peer with the same id (paired).
    loopback_endpoint *p = e->peer;
    if (p->streams[me->id].in_use) return -1;
    loopback_queue_drain(&p->streams[me->id].msg_head, &p->streams[me->id].msg_tail);
    memset(&p->streams[me->id], 0, sizeof(p->streams[me->id]));
    p->streams[me->id].in_use = true;
    p->streams[me->id].id = me->id;
    // Queue the new stream for the peer to accept.
    p->accept_queue[p->accept_tail] = me->id;
    p->accept_tail = (p->accept_tail + 1) % LOOP_MAX_STREAMS;
    p->accept_count++;
    *out = (pigeon_stream_handle *)me;
    return 0;
}

static int loop_accept_stream(void *ud, pigeon_stream_handle **out)
{
    loopback_endpoint *e = (loopback_endpoint *)ud;
    // Blocking spin-wait so multi-threaded listener tests (T32.2) can
    // park on accept while client threads open streams. Caps at ~5s.
    // Same shape and rationale as loop_recv_on_stream above; single-
    // threaded tests are unaffected — they always open before accept.
    for (int waited_us = 0; e->accept_count == 0 && waited_us < 5000000; waited_us += 1000) {
        usleep(1000);
    }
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

static int loop_send_on_stream(void *ud, pigeon_stream_handle *h,
                               const uint8_t *data, size_t len)
{
    loopback_endpoint *e = (loopback_endpoint *)ud;
    loopback_stream *me = (loopback_stream *)h;
    if (!me->in_use) return -1;
    if (me->write_closed || me->reset) return -1;
    // Route to the peer's mirror slot.
    loopback_stream *peer = &e->peer->streams[me->id];
    if (!peer->in_use || peer->reset) return -1;
    loopback_msg *m = loopback_msg_new(data, len);
    if (!m) return -1;
    loopback_queue_push(&peer->msg_head, &peer->msg_tail, m);
    return 0;
}

static int loop_recv_on_stream(void *ud, pigeon_stream_handle *h,
                               uint8_t *buf, size_t buf_len, size_t *out_len)
{
    (void)ud;
    loopback_stream *me = (loopback_stream *)h;
    if (!me->in_use) return -1;
    if (me->reset) return -1;
    // Blocking spin-wait so multi-threaded tests (activation, etc.)
    // can drive backend and client concurrently. Caps at ~5s. Single-
    // threaded tests are unaffected — they always send before recv.
    // write_closed with an empty queue is STREAM FIN (EOF), not a wait.
    for (int waited_us = 0; me->msg_head == NULL && waited_us < 5000000; waited_us += 1000) {
        if (!me->in_use || me->reset) return -1;
        if (me->write_closed) return -1;
        usleep(1000);
    }
    if (!me->msg_head) return -1;
    if (me->msg_head->len > buf_len) return -1;  // peek-too-small: leave for retry
    loopback_msg *m = loopback_queue_pop(&me->msg_head, &me->msg_tail);
    memcpy(buf, m->bytes, m->len);
    *out_len = m->len;
    free(m);
    return 0;
}

static int loop_close_stream(void *ud, pigeon_stream_handle *h)
{
    loopback_endpoint *e = (loopback_endpoint *)ud;
    loopback_stream *me = (loopback_stream *)h;
    if (!me || !me->in_use) return -1;
    me->write_closed = true;
    if (e && e->peer) {
        e->peer->streams[me->id].write_closed = true;
    }
    return 0;
}

static int loop_reset_stream(void *ud, pigeon_stream_handle *h)
{
    loopback_endpoint *e = (loopback_endpoint *)ud;
    loopback_stream *me = (loopback_stream *)h;
    if (!me || !me->in_use) return -1;
    me->reset = true;
    if (e && e->peer) {
        loopback_stream *peer = &e->peer->streams[me->id];
        peer->reset = true;
        loopback_queue_drain(&peer->msg_head, &peer->msg_tail);
    }
    return 0;
}

static int loop_send_datagram(void *ud, const uint8_t *data, size_t len)
{
    loopback_endpoint *e = (loopback_endpoint *)ud;
    loopback_endpoint *p = e->peer;
    loopback_msg *m = loopback_msg_new(data, len);
    if (!m) return -1;
    loopback_queue_push(&p->dgram_head, &p->dgram_tail, m);
    return 0;
}

static int loop_recv_datagram(void *ud, uint8_t *buf, size_t buf_len, size_t *out_len)
{
    loopback_endpoint *e = (loopback_endpoint *)ud;
    if (!e->dgram_head) return -1;
    if (e->dgram_head->len > buf_len) return -1;  // peek-too-small: leave for retry
    loopback_msg *m = loopback_queue_pop(&e->dgram_head, &e->dgram_tail);
    memcpy(buf, m->bytes, m->len);
    *out_len = m->len;
    free(m);
    return 0;
}

static void loopback_make_transport(pigeon_transport *t, loopback_endpoint *e)
{
    memset(t, 0, sizeof(*t));
    t->userdata        = e;
    t->open_stream     = loop_open_stream;
    t->accept_stream   = loop_accept_stream;
    t->send_on_stream  = loop_send_on_stream;
    t->recv_on_stream  = loop_recv_on_stream;
    t->close_stream    = loop_close_stream;
    t->reset_stream    = loop_reset_stream;
    t->send_datagram   = loop_send_datagram;
    t->recv_datagram   = loop_recv_datagram;
}

// Two sessions over the in-test loopback, built by a real in-memory
// Noise handshake (pigeon_test_session_pair): no raw keys anywhere.
static int make_session_pair(pigeon_transport *ta, pigeon_transport *tb,
                             const pigeon_dgchannel_def *dgs, size_t n,
                             pigeon_session **sa, pigeon_session **sb)
{
    pigeon_test_session_pair_args args = {
        .initiator = ta,
        .responder = tb,
        .datagrams = dgs,
        .datagram_count = n,
    };
    return pigeon_test_session_pair(&args, sa, sb);
}

static void test_session_stream_roundtrip(void)
{
    TEST("session/stream round-trip via loopback transport (chat)");

    loopback_endpoint ea, eb;
    loopback_endpoint_init(&ea, &eb);
    loopback_endpoint_init(&eb, &ea);

    pigeon_transport ta, tb;
    loopback_make_transport(&ta, &ea);
    loopback_make_transport(&tb, &eb);

    pigeon_session *sa = NULL, *sb = NULL;
    if (make_session_pair(&ta, &tb, NULL, 0, &sa, &sb) != 0) { FAIL("handshake"); return; }

    // A opens "chat"; B accepts it by name (the name is inside the
    // sealed open record).
    pigeon_stream *sa_chat = NULL, *sb_chat = NULL;
    if (pigeon_session_open_stream(sa, "chat", &sa_chat) != 0) { FAIL("A open chat"); return; }
    if (pigeon_session_accept_incoming_stream(sb, "chat", &sb_chat) != 0) {
        FAIL("B accept chat"); return;
    }
    if (strcmp(pigeon_stream_name(sb_chat), "chat") != 0) { FAIL("name mismatch"); return; }

    if (pigeon_stream_send(sa_chat, (const uint8_t *)"hello", 5) != 0) { FAIL("A send"); return; }
    uint8_t buf[32];
    int got = pigeon_stream_recv(sb_chat, buf, sizeof(buf));
    if (got != 5 || memcmp(buf, "hello", 5) != 0) { FAIL("B recv"); return; }

    if (pigeon_stream_send(sb_chat, (const uint8_t *)"world", 5) != 0) { FAIL("B send"); return; }
    got = pigeon_stream_recv(sa_chat, buf, sizeof(buf));
    if (got != 5 || memcmp(buf, "world", 5) != 0) { FAIL("A recv"); return; }

    pigeon_stream_close(sa_chat);
    pigeon_stream_free(sa_chat);
    pigeon_stream_free(sb_chat);
    pigeon_session_free(sa);
    pigeon_session_free(sb);

    loopback_endpoint_drain(&ea);
    loopback_endpoint_drain(&eb);

    PASS();
}

static void test_stream_fin_vs_reset_symbols(void)
{
    TEST("stream close_write (FIN) and reset are distinct entry points");
    if (pigeon_stream_close_write == pigeon_stream_reset) {
        FAIL("close_write and reset are the same function");
        return;
    }
    PASS();
}

static int spy_close_n;
static int spy_reset_n;
static int spy_close_stream(void *ud, pigeon_stream_handle *h)
{
    spy_close_n++;
    return loop_close_stream(ud, h);
}
static int spy_reset_stream(void *ud, pigeon_stream_handle *h)
{
    spy_reset_n++;
    return loop_reset_stream(ud, h);
}

static void test_stream_fin_vs_reset_vtable(void)
{
    TEST("close_write and reset bind distinct vtable callbacks");
    if (spy_close_stream == spy_reset_stream) {
        FAIL("spy callbacks aliased"); return;
    }
    loopback_endpoint ea, eb;
    loopback_endpoint_init(&ea, &eb);
    loopback_endpoint_init(&eb, &ea);
    pigeon_transport ta, tb;
    loopback_make_transport(&ta, &ea);
    loopback_make_transport(&tb, &eb);
    ta.close_stream = spy_close_stream;
    ta.reset_stream = spy_reset_stream;
    if (ta.close_stream == ta.reset_stream) {
        FAIL("vtable callbacks are the same pointer"); return;
    }
    pigeon_session *sa = NULL, *sb = NULL;
    if (make_session_pair(&ta, &tb, NULL, 0, &sa, &sb) != 0) { FAIL("handshake"); return; }
    pigeon_stream *st = NULL;
    if (pigeon_session_open_stream(sa, "spy", &st) != 0) { FAIL("open"); return; }
    spy_close_n = spy_reset_n = 0;
    if (pigeon_stream_close_write(st) != 0) { FAIL("close_write"); return; }
    if (spy_close_n != 1 || spy_reset_n != 0) {
        FAIL("close_write did not hit only close_stream"); return;
    }
    if (pigeon_stream_reset(st) != 0) { FAIL("reset"); return; }
    if (spy_reset_n != 1 || spy_close_n != 1) {
        FAIL("reset did not hit only reset_stream"); return;
    }
    pigeon_stream_free(st);
    pigeon_session_free(sa);
    pigeon_session_free(sb);
    loopback_endpoint_drain(&ea);
    loopback_endpoint_drain(&eb);
    PASS();
}

static void test_session_datagram_roundtrip(void)
{
    TEST("session/datagram round-trip via loopback (ping channel)");

    loopback_endpoint ea, eb;
    loopback_endpoint_init(&ea, &eb);
    loopback_endpoint_init(&eb, &ea);

    pigeon_transport ta, tb;
    loopback_make_transport(&ta, &ea);
    loopback_make_transport(&tb, &eb);

    pigeon_dgchannel_def chans[] = { { "ping", 1 }, { "metric", 2 } };

    pigeon_session *sa = NULL, *sb = NULL;
    if (make_session_pair(&ta, &tb, chans, 2, &sa, &sb) != 0) { FAIL("handshake"); return; }

    pigeon_datagram da_ping, db_ping, da_metric;
    if (pigeon_session_get_datagram(sa, "ping",   &da_ping)   != 0) { FAIL("A ping"); return; }
    if (pigeon_session_get_datagram(sb, "ping",   &db_ping)   != 0) { FAIL("B ping"); return; }
    if (pigeon_session_get_datagram(sa, "metric", &da_metric) != 0) { FAIL("A metric"); return; }

    // v2 datagram: LE64(seq) || ENCRYPT(header || payload); the channel
    // ID and fragment header are inside the ciphertext.
    if (pigeon_datagram_send(&da_ping, (const uint8_t *)"p1", 2) != 0) { FAIL("A send ping"); return; }
    uint8_t buf[256];
    pigeon_datagram_part part;
    int got = pigeon_datagram_recv(&db_ping, buf, sizeof(buf), &part);
    if (got != 2 || memcmp(buf, "p1", 2) != 0) { FAIL("B recv ping"); return; }
    if (part.total != 1 || part.index != 0) { FAIL("B part meta"); return; }

    // 🎯T59 multi-part: force tiny outer MTU so a medium payload splits.
    if (pigeon_session_set_max_datagram_payload(sa, 80) != 0) { FAIL("set max A"); return; }
    if (pigeon_session_set_max_datagram_payload(sb, 80) != 0) { FAIL("set max B"); return; }
    uint8_t big[200];
    for (int i = 0; i < 200; i++) big[i] = (uint8_t)i;
    if (pigeon_datagram_send(&da_ping, big, sizeof(big)) != 0) { FAIL("A send big"); return; }
    uint8_t acc[256];
    size_t acc_n = 0;
    uint32_t msg_id = 0;
    uint16_t total = 0;
    int parts = 0;
    for (;;) {
        pigeon_datagram_part p;
        int n = pigeon_datagram_recv(&db_ping, buf, sizeof(buf), &p);
        if (n < 0) { FAIL("B recv part"); return; }
        if (parts == 0) {
            msg_id = p.msg_id;
            total = p.total;
            if (total < 2) { FAIL("expected multi-part"); return; }
        } else if (p.msg_id != msg_id || p.total != total) {
            FAIL("part meta mismatch"); return;
        }
        if (p.index != (uint16_t)parts) { FAIL("part order"); return; }
        if (acc_n + (size_t)n > sizeof(acc)) { FAIL("acc overflow"); return; }
        memcpy(acc + acc_n, buf, (size_t)n);
        acc_n += (size_t)n;
        parts++;
        if (parts >= (int)total) break;
    }
    if (acc_n != sizeof(big) || memcmp(acc, big, sizeof(big)) != 0) {
        FAIL("reassembled payload mismatch"); return;
    }

    pigeon_session_free(sa);
    pigeon_session_free(sb);

    loopback_endpoint_drain(&ea);
    loopback_endpoint_drain(&eb);

    PASS();
}

// --- Session handshake (protocol v2 section 10, 🎯T73.4) ---
//
// These run the reconnect handshake over the in-test loopback. Its
// receive spins until a message arrives (up to ~5 s) or the peer ends
// the stream, so single-threaded tests step the two sides in order and
// threaded tests run each side on its own thread.

// One paired couple: both static key pairs and the record each side
// would have stored after pairing.
typedef struct {
    pigeon_keypair         client_kp, backend_kp;
    pigeon_noise_static_key client_key, backend_key;
    pigeon_pairing_record  client_rec, backend_rec;
} paired_couple;

static int make_couple(paired_couple *c)
{
    memset(c, 0, sizeof(*c));
    uint8_t secret[PIGEON_NOISE_PSK_LEN];
    if (pigeon_generate_keypair(&c->client_kp) != 0) return -1;
    if (pigeon_generate_keypair(&c->backend_kp) != 0) return -1;
    pigeon_random_bytes(secret, sizeof(secret));
    pigeon_noise_static_key_from_keypair(&c->client_key, &c->client_kp);
    pigeon_noise_static_key_from_keypair(&c->backend_key, &c->backend_kp);

    c->client_rec.role = PIGEON_PAIRING_ROLE_INITIATOR;
    memcpy(c->client_rec.local_static_public, c->client_kp.public_key, 32);
    memcpy(c->client_rec.peer_static_public, c->backend_kp.public_key, 32);
    memcpy(c->client_rec.pairing_secret, secret, sizeof(secret));
    c->backend_rec.role = PIGEON_PAIRING_ROLE_RESPONDER;
    memcpy(c->backend_rec.local_static_public, c->backend_kp.public_key, 32);
    memcpy(c->backend_rec.peer_static_public, c->client_kp.public_key, 32);
    memcpy(c->backend_rec.pairing_secret, secret, sizeof(secret));
    if (pigeon_instance_id_from_public_key(c->backend_kp.public_key, c->client_rec.peer_instance_id,
                                           sizeof(c->client_rec.peer_instance_id)) != 0) return -1;
    if (pigeon_instance_id_from_public_key(c->client_kp.public_key, c->backend_rec.peer_instance_id,
                                           sizeof(c->backend_rec.peer_instance_id)) != 0) return -1;
    pigeon_secure_zero(secret, sizeof(secret));
    return 0;
}

// The backend's lookup: its one record, if the key is the record's peer.
static int couple_lookup(void *ud, const uint8_t peer_static[32], pigeon_pairing_record *out)
{
    const paired_couple *c = (const paired_couple *)ud;
    if (memcmp(c->backend_rec.peer_static_public, peer_static, 32) != 0) return -1;
    *out = c->backend_rec;
    return 0;
}

static int no_lookup(void *ud, const uint8_t peer_static[32], pigeon_pairing_record *out)
{
    (void)ud; (void)peer_static; (void)out;
    return -1;
}

// A lookup that returns a record for a different peer key: the core
// must refuse it rather than trust the callback.
static int wrong_peer_lookup(void *ud, const uint8_t peer_static[32], pigeon_pairing_record *out)
{
    const paired_couple *c = (const paired_couple *)ud;
    (void)peer_static;
    *out = c->backend_rec;
    out->peer_static_public[0] ^= 0x01;
    return 0;
}

// The relay's admission challenge (section 5.5); with no relay in these
// tests, any 32 bytes.
static const uint8_t k_test_challenge[PIGEON_ADMIT_CHALLENGE_LEN] = {
    0xc4, 0xa1, 0x1e, 0x9e, 0x5e, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a,
    0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1a,
};

static pigeon_session_handshake_args client_args(paired_couple *c, pigeon_transport *t,
                                                 pigeon_stream_handle *primary, const char *route)
{
    pigeon_session_handshake_args a = {
        .identity = &c->client_key,
        .record = &c->client_rec,
        .route = route,
        .challenge = k_test_challenge,
        .transport = t,
        .primary = primary,
    };
    return a;
}

static pigeon_session_handshake_args backend_args(paired_couple *c, pigeon_transport *t,
                                                  pigeon_stream_handle *primary,
                                                  pigeon_pairing_lookup_fn lookup)
{
    pigeon_session_handshake_args a = {
        .identity = &c->backend_key,
        .lookup = lookup,
        .lookup_userdata = c,
        .transport = t,
        .primary = primary,
    };
    return a;
}

// A fresh loopback pair with the client's primary stream opened and
// accepted on the backend side.
typedef struct {
    loopback_endpoint     eb, ec;
    pigeon_transport      tb, tc;
    pigeon_stream_handle *bs, *cs;
} handshake_pipe;

static int pipe_setup(handshake_pipe *p)
{
    loopback_endpoint_init(&p->eb, &p->ec);
    loopback_endpoint_init(&p->ec, &p->eb);
    loopback_make_transport(&p->tb, &p->eb);
    loopback_make_transport(&p->tc, &p->ec);
    p->bs = p->cs = NULL;
    if (p->tc.open_stream(p->tc.userdata, &p->cs) != 0) return -1;
    if (p->tb.accept_stream(p->tb.userdata, &p->bs) != 0) return -1;
    return 0;
}

static void pipe_drain(handshake_pipe *p)
{
    loopback_endpoint_drain(&p->eb);
    loopback_endpoint_drain(&p->ec);
}

// Runs the whole handshake single-threaded with the step API. Returns 0
// with both sessions, or -1.
static int step_handshake(paired_couple *c, handshake_pipe *p, const char *route,
                          pigeon_session **cs, pigeon_session **bsess)
{
    pigeon_session_handshake_args ca = client_args(c, &p->tc, p->cs, route);
    pigeon_session_handshake_args ba = backend_args(c, &p->tb, p->bs, couple_lookup);
    pigeon_session_handshake *ih = NULL, *rh = NULL;
    int rv = -1;
    if (pigeon_session_handshake_initiator_new(&ca, &ih) == PIGEON_OK &&
        pigeon_session_handshake_responder_new(&ba, &rh) == PIGEON_OK &&
        pigeon_session_handshake_write_message1(ih) == PIGEON_OK &&
        pigeon_session_handshake_read_message1(rh) == PIGEON_OK &&
        pigeon_session_handshake_read_message2(ih, cs) == PIGEON_OK &&
        pigeon_session_handshake_read_confirm(rh, bsess) == PIGEON_OK) {
        rv = 0;
    }
    pigeon_session_handshake_free(ih);
    pigeon_session_handshake_free(rh);
    return rv;
}

static void test_session_handshake_roundtrip(void)
{
    TEST("session handshake: route, peer IDs and a stream (v2)");
    paired_couple c;
    handshake_pipe p;
    if (make_couple(&c) != 0 || pipe_setup(&p) != 0) { FAIL("setup"); return; }
    pigeon_session *cs = NULL, *bsess = NULL;
    if (step_handshake(&c, &p, "game-7", &cs, &bsess) != 0) { FAIL("handshake"); return; }

    if (strcmp(pigeon_session_route(bsess), "game-7") != 0) { FAIL("backend route"); return; }
    if (strcmp(pigeon_session_route(cs), "game-7") != 0) { FAIL("client route"); return; }
    // Each side's peer ID is computed from the authenticated static key.
    if (strcmp(pigeon_session_peer_instance_id(bsess), c.backend_rec.peer_instance_id) != 0 ||
        strcmp(pigeon_session_peer_instance_id(cs), c.client_rec.peer_instance_id) != 0) {
        FAIL("peer instance IDs"); return;
    }
    uint8_t peer[32];
    if (pigeon_session_peer_static(bsess, peer) != 0 || memcmp(peer, c.client_kp.public_key, 32) != 0) {
        FAIL("backend peer static"); return;
    }

    pigeon_stream *a = NULL, *b = NULL;
    if (pigeon_session_open_stream(cs, "chat", &a) != 0 ||
        pigeon_stream_send(a, (const uint8_t *)"hello", 5) != 0 ||
        pigeon_session_accept_incoming_stream(bsess, "chat", &b) != 0) {
        FAIL("stream"); return;
    }
    uint8_t buf[16];
    if (pigeon_stream_recv(b, buf, sizeof(buf)) != 5 || memcmp(buf, "hello", 5) != 0) {
        FAIL("recv"); return;
    }
    pigeon_stream_free(a);
    pigeon_stream_free(b);
    pigeon_session_free(cs);
    pigeon_session_free(bsess);
    pipe_drain(&p);
    PASS();
}

// Message 1 carries the route only encrypted, and no field names the
// client: the backend learns who it is from the authenticated key.
static void test_session_handshake_no_plaintext_route(void)
{
    TEST("session handshake: message 1 has no plaintext route or ID");
    paired_couple c;
    handshake_pipe p;
    if (make_couple(&c) != 0 || pipe_setup(&p) != 0) { FAIL("setup"); return; }
    pigeon_session_handshake_args ca = client_args(&c, &p.tc, p.cs, "secret-route");
    pigeon_session_handshake *ih = NULL;
    if (pigeon_session_handshake_initiator_new(&ca, &ih) != PIGEON_OK ||
        pigeon_session_handshake_write_message1(ih) != PIGEON_OK) {
        FAIL("write message 1"); return;
    }
    uint8_t msg1[512];
    size_t n = 0;
    if (p.tb.recv_on_stream(p.tb.userdata, p.bs, msg1, sizeof(msg1), &n) != 0) {
        FAIL("read message 1"); return;
    }
    if (n != 96 + 32 + 1 + strlen("secret-route")) { FAIL("message 1 length"); return; }
    if (memmem(msg1, n, "secret-route", strlen("secret-route")) ||
        memmem(msg1, n, c.backend_rec.peer_instance_id, PIGEON_INSTANCE_ID_LEN) ||
        memmem(msg1, n, c.client_kp.public_key, 32)) {
        FAIL("cleartext route, ID or static key in message 1"); return;
    }
    pigeon_session_handshake_free(ih);
    pipe_drain(&p);
    PASS();
}

static void test_session_handshake_unknown_peer(void)
{
    TEST("session handshake: no record for the key fails both sides");
    paired_couple c;
    handshake_pipe p;
    if (make_couple(&c) != 0 || pipe_setup(&p) != 0) { FAIL("setup"); return; }

    for (int variant = 0; variant < 2; variant++) {
        if (variant == 1) {
            pipe_drain(&p);
            if (pipe_setup(&p) != 0) { FAIL("setup 2"); return; }
        }
        pigeon_session_handshake_args ca = client_args(&c, &p.tc, p.cs, "");
        pigeon_session_handshake_args ba =
            backend_args(&c, &p.tb, p.bs, variant == 0 ? no_lookup : wrong_peer_lookup);
        pigeon_session_handshake *ih = NULL, *rh = NULL;
        pigeon_session *cs = NULL;
        if (pigeon_session_handshake_initiator_new(&ca, &ih) != PIGEON_OK ||
            pigeon_session_handshake_responder_new(&ba, &rh) != PIGEON_OK ||
            pigeon_session_handshake_write_message1(ih) != PIGEON_OK) {
            FAIL("start"); return;
        }
        if (pigeon_session_handshake_read_message1(rh) != PIGEON_ERR_UNKNOWN_PEER) {
            FAIL("backend accepted an unknown peer"); return;
        }
        // The backend sends nothing and closes; the client fails.
        p.tb.close_stream(p.tb.userdata, p.bs);
        if (pigeon_session_handshake_read_message2(ih, &cs) == PIGEON_OK || cs) {
            FAIL("client built a session"); return;
        }
        pigeon_session_handshake_free(ih);
        pigeon_session_handshake_free(rh);
    }
    pipe_drain(&p);
    PASS();
}

// The responder checks the exact length before any DH (section 6.7).
static void test_session_handshake_message_lengths(void)
{
    TEST("session handshake: wrong message lengths are refused");
    paired_couple c;
    if (make_couple(&c) != 0) { FAIL("setup"); return; }
    size_t bad_lengths[] = {0, 48, 80, 96, 97, 128, 258, 300};
    for (size_t i = 0; i < sizeof(bad_lengths) / sizeof(bad_lengths[0]); i++) {
        handshake_pipe p;
        if (pipe_setup(&p) != 0) { FAIL("setup"); return; }
        uint8_t junk[300];
        pigeon_random_bytes(junk, sizeof(junk));
        p.tc.send_on_stream(p.tc.userdata, p.cs, junk, bad_lengths[i]);
        pigeon_session_handshake_args ba = backend_args(&c, &p.tb, p.bs, couple_lookup);
        pigeon_session_handshake *rh = NULL;
        if (pigeon_session_handshake_responder_new(&ba, &rh) != PIGEON_OK ||
            pigeon_session_handshake_read_message1(rh) != PIGEON_ERR_HANDSHAKE) {
            FAIL("bad message 1 length accepted"); return;
        }
        pigeon_session_handshake_free(rh);
        pipe_drain(&p);
    }
    PASS();
}

// Captures the next frame the client sent on the primary stream (read on
// the backend side) and puts it back, so the backend still receives it.
static size_t capture_client_frame(handshake_pipe *p, uint8_t *out, size_t cap)
{
    size_t n = 0;
    if (p->tb.recv_on_stream(p->tb.userdata, p->bs, out, cap, &n) != 0) return 0;
    if (p->tc.send_on_stream(p->tc.userdata, p->cs, out, n) != 0) return 0;
    return n;
}

// 🎯T73.4 / audit H1: everything a relay records from one client
// session, replayed to the backend, never produces a session.
static void test_session_replay_rejected(void)
{
    TEST("session handshake: replayed message 1 + confirm are refused");
    paired_couple c;
    handshake_pipe p;
    if (make_couple(&c) != 0 || pipe_setup(&p) != 0) { FAIL("setup"); return; }

    // The genuine session, with message 1 and the confirm record captured
    // at the relay position.
    pigeon_session_handshake_args ca = client_args(&c, &p.tc, p.cs, "r");
    pigeon_session_handshake_args ba = backend_args(&c, &p.tb, p.bs, couple_lookup);
    pigeon_session_handshake *ih = NULL, *rh = NULL;
    pigeon_session *cs = NULL, *bsess = NULL;
    uint8_t msg1[256], confirm[64];
    size_t msg1_len = 0, confirm_len = 0;
    if (pigeon_session_handshake_initiator_new(&ca, &ih) != PIGEON_OK ||
        pigeon_session_handshake_responder_new(&ba, &rh) != PIGEON_OK ||
        pigeon_session_handshake_write_message1(ih) != PIGEON_OK ||
        (msg1_len = capture_client_frame(&p, msg1, sizeof(msg1))) == 0 ||
        pigeon_session_handshake_read_message1(rh) != PIGEON_OK ||
        pigeon_session_handshake_read_message2(ih, &cs) != PIGEON_OK ||
        (confirm_len = capture_client_frame(&p, confirm, sizeof(confirm))) == 0 ||
        pigeon_session_handshake_read_confirm(rh, &bsess) != PIGEON_OK) {
        FAIL("genuine session"); return;
    }
    pigeon_session_handshake_free(ih);
    pigeon_session_handshake_free(rh);

    // The replay: a fresh backend connection fed the recorded bytes.
    handshake_pipe r;
    if (pipe_setup(&r) != 0) { FAIL("replay setup"); return; }
    pigeon_session_handshake_args ra = backend_args(&c, &r.tb, r.bs, couple_lookup);
    pigeon_session_handshake *replay = NULL;
    pigeon_session *got = NULL;
    r.tc.send_on_stream(r.tc.userdata, r.cs, msg1, msg1_len);
    if (pigeon_session_handshake_responder_new(&ra, &replay) != PIGEON_OK ||
        pigeon_session_handshake_read_message1(replay) != PIGEON_OK) {
        // Message 1 alone is accepted: the responder cannot tell it from
        // a live one (section 7).
        FAIL("replayed message 1 should get a message 2"); return;
    }
    r.tc.send_on_stream(r.tc.userdata, r.cs, confirm, confirm_len);
    if (pigeon_session_handshake_read_confirm(replay, &got) != PIGEON_ERR_HANDSHAKE || got) {
        FAIL("replayed confirm produced a session"); return;
    }
    pigeon_session_handshake_free(replay);
    pigeon_session_free(cs);
    pigeon_session_free(bsess);
    pipe_drain(&p);
    pipe_drain(&r);
    PASS();
}

// Two sessions from one record share no transport key in either
// direction: each side contributes a fresh ephemeral (section 10).
static void test_session_two_sessions_distinct_keys(void)
{
    TEST("session handshake: two sessions from one record have distinct keys");
    paired_couple c;
    handshake_pipe p1, p2;
    if (make_couple(&c) != 0 || pipe_setup(&p1) != 0 || pipe_setup(&p2) != 0) { FAIL("setup"); return; }
    pigeon_session *c1 = NULL, *b1 = NULL, *c2 = NULL, *b2 = NULL;
    if (step_handshake(&c, &p1, "", &c1, &b1) != 0 || step_handshake(&c, &p2, "", &c2, &b2) != 0) {
        FAIL("handshakes"); return;
    }
    // Sanity: the two ends of one session agree.
    if (memcmp(c1->send_master, b1->recv_master, 32) != 0 ||
        memcmp(c1->recv_master, b1->send_master, 32) != 0) {
        FAIL("one session's two ends disagree"); return;
    }
    if (memcmp(c1->send_master, c2->send_master, 32) == 0 ||
        memcmp(c1->recv_master, c2->recv_master, 32) == 0 ||
        memcmp(c1->send_master, c1->recv_master, 32) == 0) {
        FAIL("keys repeat across sessions or directions"); return;
    }
    pigeon_session_free(c1);
    pigeon_session_free(b1);
    pigeon_session_free(c2);
    pigeon_session_free(b2);
    pipe_drain(&p1);
    pipe_drain(&p2);
    PASS();
}

// --- Connect admission (🎯T97.7, section 5.5) ---

// Writes a genuine message 1 for c's client under challenge into out.
static int admit_message1(paired_couple *c, const uint8_t challenge[PIGEON_ADMIT_CHALLENGE_LEN],
                          const char *route, uint8_t *out, size_t cap, size_t *n)
{
    handshake_pipe p;
    if (pipe_setup(&p) != 0) return -1;
    pigeon_session_handshake_args ca = client_args(c, &p.tc, p.cs, route);
    ca.challenge = challenge;
    pigeon_session_handshake *ih = NULL;
    int rv = -1;
    if (pigeon_session_handshake_initiator_new(&ca, &ih) == PIGEON_OK &&
        pigeon_session_handshake_write_message1(ih) == PIGEON_OK &&
        p.tb.recv_on_stream(p.tb.userdata, p.bs, out, cap, n) == 0) {
        rv = 0;
    }
    pigeon_session_handshake_free(ih);
    pipe_drain(&p);
    return rv;
}

// The backend's check admits only a message 1 that carries this
// connect's R, decrypts under its key, and comes from a paired key.
static void test_session_admit_check(void)
{
    TEST("admission: session check admits only a paired message 1 under its own R");
    paired_couple c, stranger;
    if (make_couple(&c) != 0 || make_couple(&stranger) != 0) { FAIL("setup"); return; }
    uint8_t r1[PIGEON_ADMIT_CHALLENGE_LEN], r2[PIGEON_ADMIT_CHALLENGE_LEN];
    pigeon_random_bytes(r1, sizeof(r1));
    pigeon_random_bytes(r2, sizeof(r2));
    uint8_t m[512];
    size_t n = 0;
    if (admit_message1(&c, r1, "svc", m, sizeof(m), &n) != 0) { FAIL("message 1"); return; }
    pigeon_session_admit_args a = {.identity = &c.backend_key, .lookup = couple_lookup,
                                   .lookup_userdata = &c};
    if (pigeon_session_admit_check(&a, r1, m, n) != PIGEON_OK) { FAIL("genuine refused"); return; }
    // Another connection's R: a captured message 1 replayed under a new
    // challenge.
    if (pigeon_session_admit_check(&a, r2, m, n) != PIGEON_ERR_HANDSHAKE) {
        FAIL("message 1 under another R admitted"); return;
    }
    // Any flipped byte fails to decrypt.
    for (size_t i = 0; i < n; i++) {
        m[i] ^= 0x01;
        int rv = pigeon_session_admit_check(&a, r1, m, n);
        m[i] ^= 0x01;
        if (rv == PIGEON_OK) { FAIL("tampered message 1 admitted"); return; }
    }
    // Garbage of a valid length.
    uint8_t g[200];
    pigeon_random_bytes(g, sizeof(g));
    if (pigeon_session_admit_check(&a, r1, g, sizeof(g)) != PIGEON_ERR_HANDSHAKE) {
        FAIL("garbage admitted"); return;
    }
    // Lengths outside 129..257, before any DH.
    size_t bad[] = {0, 96, 128, 258};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        if (pigeon_session_admit_check(&a, r1, g, bad[i]) != PIGEON_ERR_HANDSHAKE) {
            FAIL("bad length admitted"); return;
        }
    }
    // A key the backend has no record for, under the right R.
    uint8_t sm[512];
    size_t sn = 0;
    memcpy(stranger.client_rec.peer_static_public, c.backend_kp.public_key, 32);
    memcpy(stranger.client_rec.peer_instance_id, c.client_rec.peer_instance_id,
           sizeof(c.client_rec.peer_instance_id));
    if (admit_message1(&stranger, r1, "", sm, sizeof(sm), &sn) != 0) { FAIL("stranger message 1"); return; }
    if (pigeon_session_admit_check(&a, r1, sm, sn) != PIGEON_ERR_UNKNOWN_PEER) {
        FAIL("unpaired key admitted"); return;
    }
    pigeon_session_admit_args none = {.identity = &c.backend_key, .lookup = no_lookup};
    if (pigeon_session_admit_check(&none, r1, m, n) != PIGEON_ERR_UNKNOWN_PEER) {
        FAIL("admitted with no record"); return;
    }
    // Another backend's key cannot decrypt it.
    pigeon_session_admit_args other = {.identity = &stranger.backend_key, .lookup = couple_lookup,
                                       .lookup_userdata = &c};
    if (pigeon_session_admit_check(&other, r1, m, n) != PIGEON_ERR_HANDSHAKE) {
        FAIL("another backend's key admitted"); return;
    }
    PASS();
}

typedef struct {
    pigeon_transport     *t;
    pigeon_stream_handle *h;
    paired_couple        *c;
    int                   rv;
} admit_serve_job;

static void *admit_serve_main(void *arg)
{
    admit_serve_job *j = (admit_serve_job *)arg;
    pigeon_session_admit_args a = {.identity = &j->c->backend_key, .lookup = couple_lookup,
                                   .lookup_userdata = j->c};
    j->rv = pigeon_admission_serve(j->t, j->h, pigeon_session_admit_check, &a);
    return NULL;
}

// pigeon_admission_serve answers each admit request with its sequence
// number and verdict, ignores a request too short for a sequence
// number, refuses a malformed one, and returns when the stream ends.
static void test_admission_serve(void)
{
    TEST("admission: serve answers seq || verdict on the control stream");
    paired_couple c;
    handshake_pipe p;
    if (make_couple(&c) != 0 || pipe_setup(&p) != 0) { FAIL("setup"); return; }
    uint8_t r[PIGEON_ADMIT_CHALLENGE_LEN];
    pigeon_random_bytes(r, sizeof(r));
    uint8_t m[512];
    size_t n = 0;
    if (admit_message1(&c, r, "x", m, sizeof(m), &n) != 0) { FAIL("message 1"); return; }

    admit_serve_job j = {.t = &p.tb, .h = p.bs, .c = &c};
    pthread_t th;
    if (pthread_create(&th, NULL, admit_serve_main, &j) != 0) { FAIL("thread"); return; }

    uint8_t req[PIGEON_ADMIT_REQUEST_MAX];
    // seq 7: genuine.
    memset(req, 0, sizeof(req));
    req[0] = 7;
    memcpy(req + 8, r, 32);
    memcpy(req + 40, m, n);
    p.tc.send_on_stream(p.tc.userdata, p.cs, req, 40 + n);
    // Too short for a sequence number: ignored.
    p.tc.send_on_stream(p.tc.userdata, p.cs, req, 5);
    // seq 0x0102030405060708 (LE): the right R missing, so malformed.
    uint8_t bad[12] = {8, 7, 6, 5, 4, 3, 2, 1, 9, 9, 9, 9};
    p.tc.send_on_stream(p.tc.userdata, p.cs, bad, sizeof(bad));
    // seq 9: another R.
    req[0] = 9;
    req[8] ^= 0xff;
    p.tc.send_on_stream(p.tc.userdata, p.cs, req, 40 + n);

    uint8_t v[64];
    size_t vn = 0;
    bool ok = p.tc.recv_on_stream(p.tc.userdata, p.cs, v, sizeof(v), &vn) == 0 && vn == 9 &&
              v[0] == 7 && memcmp(v + 1, "\0\0\0\0\0\0\0", 7) == 0 && v[8] == PIGEON_ADMIT_ACCEPT;
    ok = ok && p.tc.recv_on_stream(p.tc.userdata, p.cs, v, sizeof(v), &vn) == 0 && vn == 9 &&
         memcmp(v, bad, 8) == 0 && v[8] == PIGEON_ADMIT_REJECT;
    ok = ok && p.tc.recv_on_stream(p.tc.userdata, p.cs, v, sizeof(v), &vn) == 0 && vn == 9 &&
         v[0] == 9 && v[8] == PIGEON_ADMIT_REJECT;
    p.tc.close_stream(p.tc.userdata, p.cs);
    pthread_join(th, NULL);
    pipe_drain(&p);
    if (!ok) { FAIL("verdicts"); return; }
    // This loopback reports a FIN as a failure (-1), so the serve loop
    // returns PIGEON_ERR here; what matters is that it returned.
    if (j.rv != PIGEON_OK && j.rv != PIGEON_ERR) { FAIL("serve did not end"); return; }
    PASS();
}

// A relay that rewrites any one byte of message 1 or message 2 makes
// both sides fail (sections 6 and 7).
static void test_session_tamper_handshake(void)
{
    TEST("session handshake: any one-byte tamper fails both sides");
    paired_couple c;
    if (make_couple(&c) != 0) { FAIL("setup"); return; }
    for (int which = 1; which <= 2; which++) {
        size_t len = which == 1 ? 96 + 32 + 1 + 3 : 48;
        for (size_t pos = 0; pos < len; pos++) {
            handshake_pipe p;
            if (pipe_setup(&p) != 0) { FAIL("setup"); return; }
            pigeon_session_handshake_args ca = client_args(&c, &p.tc, p.cs, "abc");
            pigeon_session_handshake_args ba = backend_args(&c, &p.tb, p.bs, couple_lookup);
            pigeon_session_handshake *ih = NULL, *rh = NULL;
            pigeon_session *cs = NULL, *bsess = NULL;
            uint8_t frame[256];
            size_t n = 0;
            if (pigeon_session_handshake_initiator_new(&ca, &ih) != PIGEON_OK ||
                pigeon_session_handshake_responder_new(&ba, &rh) != PIGEON_OK ||
                pigeon_session_handshake_write_message1(ih) != PIGEON_OK) {
                FAIL("start"); return;
            }
            bool client_ok, backend_ok;
            if (which == 1) {
                p.tb.recv_on_stream(p.tb.userdata, p.bs, frame, sizeof(frame), &n);
                frame[pos] ^= 0x01;
                p.tc.send_on_stream(p.tc.userdata, p.cs, frame, n);
                backend_ok = pigeon_session_handshake_read_message1(rh) == PIGEON_OK;
                if (!backend_ok) p.tb.close_stream(p.tb.userdata, p.bs);
                client_ok = pigeon_session_handshake_read_message2(ih, &cs) == PIGEON_OK;
                if (backend_ok) {
                    if (!client_ok) p.tc.close_stream(p.tc.userdata, p.cs);
                    backend_ok = pigeon_session_handshake_read_confirm(rh, &bsess) == PIGEON_OK;
                }
            } else {
                if (pigeon_session_handshake_read_message1(rh) != PIGEON_OK) { FAIL("message 1"); return; }
                p.tc.recv_on_stream(p.tc.userdata, p.cs, frame, sizeof(frame), &n);
                frame[pos] ^= 0x01;
                p.tb.send_on_stream(p.tb.userdata, p.bs, frame, n);
                client_ok = pigeon_session_handshake_read_message2(ih, &cs) == PIGEON_OK;
                if (!client_ok) p.tc.close_stream(p.tc.userdata, p.cs);
                backend_ok = pigeon_session_handshake_read_confirm(rh, &bsess) == PIGEON_OK;
            }
            if (n != len) { FAIL("unexpected message length"); return; }
            if (client_ok || backend_ok || cs || bsess) {
                char msg[96];
                snprintf(msg, sizeof(msg), "message %d byte %zu tampered: a side succeeded", which, pos);
                FAIL(msg);
                return;
            }
            pigeon_session_handshake_free(ih);
            pigeon_session_handshake_free(rh);
            pipe_drain(&p);
        }
    }
    PASS();
}

// --- Multi-client listener (T45 remote-Listen L1) ---
//
// Each accepted client rides its OWN end-to-end pipe. The listener holds
// a register control connection plus a dial-listen callback that yields
// a fresh bridged listen connection per accept. These tests wire a
// loopback dialer: each accept pops a pre-staged loopback pair, the
// dialer returns the backend side, and a client thread drives the
// matching client side through the session handshake.

// One staged per-client pipe.
#define LISTENER_TEST_MAX_PIPES 4
typedef struct {
    loopback_endpoint backend_ep;
    loopback_endpoint client_ep;
    pigeon_transport  client_tr;
    bool              in_use;
} listener_test_pipe;

typedef struct {
    listener_test_pipe pipes[LISTENER_TEST_MAX_PIPES];
    int                next;
    int                count;
} listener_dial_ctx;

static int listener_test_dial(void *userdata,
                              pigeon_transport *out_transport,
                              pigeon_stream_handle **out_primary,
                              void **out_owner)
{
    listener_dial_ctx *d = (listener_dial_ctx *)userdata;
    if (d->next >= d->count) return -1;
    listener_test_pipe *p = &d->pipes[d->next++];
    // The client opens the primary stream; accept it on the backend side
    // to recover the bridged primary handle.
    pigeon_stream_handle *primary = NULL;
    if (p->backend_ep.peer == NULL) return -1;
    pigeon_transport tb;
    loopback_make_transport(&tb, &p->backend_ep);
    if (tb.accept_stream(tb.userdata, &primary) != 0) return -1;
    *out_transport = tb;
    *out_primary   = primary;
    *out_owner     = p; // pipe lives on the stack — owner hooks are no-ops.
    return 0;
}

static void listener_test_owner_noop(void *owner) { (void)owner; }

// Drive one client over its own pipe: open the primary stream and run
// pigeon_session_connect.
typedef struct {
    pigeon_transport *transport;
    paired_couple    *couple;
    const char       *route;
    pigeon_session   *session;
    int               rc;
} listener_client_args;

static void *run_listener_client(void *p)
{
    listener_client_args *a = (listener_client_args *)p;
    pigeon_stream_handle *h = NULL;
    if (a->transport->open_stream(a->transport->userdata, &h) != 0) {
        a->rc = -1;
        return NULL;
    }
    pigeon_session_handshake_args ca = client_args(a->couple, a->transport, h, a->route);
    a->rc = pigeon_session_connect(&ca, &a->session);
    return NULL;
}

static void stage_pipes(listener_dial_ctx *d, int n)
{
    memset(d, 0, sizeof(*d));
    d->count = n;
    d->next = 0;
    for (int i = 0; i < n; i++) {
        listener_test_pipe *p = &d->pipes[i];
        loopback_endpoint_init(&p->backend_ep, &p->client_ep);
        loopback_endpoint_init(&p->client_ep, &p->backend_ep);
        loopback_make_transport(&p->client_tr, &p->client_ep);
        p->in_use = true;
    }
}

static void drain_pipes(listener_dial_ctx *d)
{
    for (int i = 0; i < d->count; i++) {
        loopback_endpoint_drain(&d->pipes[i].backend_ep);
        loopback_endpoint_drain(&d->pipes[i].client_ep);
    }
}

// Two clients paired with one backend: the lookup knows both.
typedef struct {
    paired_couple a, b;
} two_couples;

static int two_couples_lookup(void *ud, const uint8_t peer_static[32], pigeon_pairing_record *out)
{
    two_couples *t = (two_couples *)ud;
    if (couple_lookup(&t->a, peer_static, out) == 0) return 0;
    return couple_lookup(&t->b, peer_static, out);
}

// Couple b shares couple a's backend key, as two clients paired with one
// backend would.
static int make_two_couples(two_couples *t)
{
    if (make_couple(&t->a) != 0 || make_couple(&t->b) != 0) return -1;
    t->b.backend_kp = t->a.backend_kp;
    pigeon_noise_static_key_from_keypair(&t->b.backend_key, &t->b.backend_kp);
    memcpy(t->b.client_rec.peer_static_public, t->a.backend_kp.public_key, 32);
    memcpy(t->b.backend_rec.local_static_public, t->a.backend_kp.public_key, 32);
    return pigeon_instance_id_from_public_key(t->a.backend_kp.public_key, t->b.client_rec.peer_instance_id,
                                              sizeof(t->b.client_rec.peer_instance_id));
}

static void test_listener_two_clients(void)
{
    TEST("listener: two clients, each on its own bridged pipe (T45)");

    loopback_endpoint ctrl_a, ctrl_b;
    loopback_endpoint_init(&ctrl_a, &ctrl_b);
    loopback_endpoint_init(&ctrl_b, &ctrl_a);
    pigeon_transport ctrl_tr;
    loopback_make_transport(&ctrl_tr, &ctrl_a);

    two_couples t;
    if (make_two_couples(&t) != 0) { FAIL("keys"); return; }

    listener_dial_ctx dctx;
    stage_pipes(&dctx, 2);

    pigeon_listener_args la = {
        .control = &ctrl_tr,
        .identity = &t.a.backend_key,
        .dial_listen = listener_test_dial,
        .dial_userdata = &dctx,
        .owner_close = listener_test_owner_noop,
        .owner_free = listener_test_owner_noop,
        .lookup = two_couples_lookup,
        .lookup_userdata = &t,
    };
    pigeon_listener *l = NULL;
    if (pigeon_listener_init(&la, &l) != 0) { FAIL("listener_init"); return; }
    if (strcmp(pigeon_listener_instance_id(l), t.a.client_rec.peer_instance_id) != 0) {
        FAIL("listener serves InstanceID(identity)"); return;
    }

    listener_client_args ca = { &dctx.pipes[0].client_tr, &t.a, "svc-a", NULL, 0 };
    listener_client_args cb = { &dctx.pipes[1].client_tr, &t.b, "svc-b", NULL, 0 };
    pthread_t tid_a, tid_b;
    if (pthread_create(&tid_a, NULL, run_listener_client, &ca) != 0) { FAIL("pthread_create A"); return; }
    if (pthread_create(&tid_b, NULL, run_listener_client, &cb) != 0) { FAIL("pthread_create B"); return; }

    pigeon_session *sessions[2] = { NULL, NULL };
    int r0 = pigeon_listener_accept(l, &sessions[0]);
    int r1 = pigeon_listener_accept(l, &sessions[1]);
    pthread_join(tid_a, NULL);
    pthread_join(tid_b, NULL);
    if (r0 != 0 || r1 != 0) { FAIL("accept"); return; }
    if (ca.rc != 0 || cb.rc != 0) { FAIL("client handshake failed"); return; }
    if (!sessions[0] || !sessions[1] || sessions[0] == sessions[1]) { FAIL("sessions"); return; }
    if (sessions[0]->transport.userdata == sessions[1]->transport.userdata) {
        FAIL("sessions share a transport"); return;
    }
    // Each session names its own client, from the authenticated key.
    bool ids_ok = true;
    for (int i = 0; i < 2; i++) {
        const char *peer = pigeon_session_peer_instance_id(sessions[i]);
        const char *route = pigeon_session_route(sessions[i]);
        bool is_a = strcmp(peer, t.a.backend_rec.peer_instance_id) == 0 && strcmp(route, "svc-a") == 0;
        bool is_b = strcmp(peer, t.b.backend_rec.peer_instance_id) == 0 && strcmp(route, "svc-b") == 0;
        ids_ok = ids_ok && (is_a || is_b);
    }
    if (!ids_ok) { FAIL("peer IDs / routes"); return; }

    pigeon_session_free(sessions[0]);
    pigeon_session_free(sessions[1]);
    pigeon_session_free(ca.session);
    pigeon_session_free(cb.session);
    pigeon_listener_close(l);
    drain_pipes(&dctx);
    loopback_endpoint_drain(&ctrl_a);
    loopback_endpoint_drain(&ctrl_b);
    PASS();
}

static void test_listener_unknown_client(void)
{
    TEST("listener: a client with no record gets no session");

    loopback_endpoint ctrl_a, ctrl_b;
    loopback_endpoint_init(&ctrl_a, &ctrl_b);
    loopback_endpoint_init(&ctrl_b, &ctrl_a);
    pigeon_transport ctrl_tr;
    loopback_make_transport(&ctrl_tr, &ctrl_a);

    paired_couple c;
    if (make_couple(&c) != 0) { FAIL("keys"); return; }
    listener_dial_ctx dctx;
    stage_pipes(&dctx, 1);
    pigeon_listener_args la = {
        .control = &ctrl_tr,
        .identity = &c.backend_key,
        .dial_listen = listener_test_dial,
        .dial_userdata = &dctx,
        .owner_close = listener_test_owner_noop,
        .owner_free = listener_test_owner_noop,
        .lookup = no_lookup,
    };
    pigeon_listener *l = NULL;
    if (pigeon_listener_init(&la, &l) != 0) { FAIL("listener_init"); return; }

    listener_client_args ca = { &dctx.pipes[0].client_tr, &c, "", NULL, 0 };
    pthread_t tid;
    if (pthread_create(&tid, NULL, run_listener_client, &ca) != 0) { FAIL("pthread_create"); return; }
    pigeon_session *s = NULL;
    int rv = pigeon_listener_accept(l, &s);
    // The listener sends nothing; ending the stream releases the client.
    loop_close_stream(&dctx.pipes[0].backend_ep, (pigeon_stream_handle *)&dctx.pipes[0].backend_ep.streams[0]);
    pthread_join(tid, NULL);
    if (rv != PIGEON_ERR_UNKNOWN_PEER || s) { FAIL("unknown client accepted"); return; }
    if (ca.rc == 0 || ca.session) { FAIL("client built a session"); return; }
    pigeon_listener_close(l);
    drain_pipes(&dctx);
    loopback_endpoint_drain(&ctrl_a);
    loopback_endpoint_drain(&ctrl_b);
    PASS();
}

// --- Admission ends (🎯T97.16) ---
//
// When the admission thread ends because the register control stream
// did, the relay can admit no more connects. An accept parked on a
// listen would never be matched: it must be woken and fail, and so must
// every later accept.

typedef struct {
    ctl_pair *listen;    // the pair the dialer hands out, backend side end[1]
    int       dials;
    int       owner_closes;
} admission_dial_ctx;

static int admission_test_dial(void *userdata, pigeon_transport *out_transport,
                               pigeon_stream_handle **out_primary, void **out_owner)
{
    admission_dial_ctx *d = (admission_dial_ctx *)userdata;
    d->dials++;
    *out_transport = d->listen->end[1].vt;
    if (d->listen->end[1].vt.accept_stream(d->listen->end[1].vt.userdata, out_primary) != 0) return -1;
    *out_owner = d;
    return 0;
}

static void admission_test_owner_close(void *owner)
{
    ((admission_dial_ctx *)owner)->owner_closes++;
}

typedef struct {
    pigeon_listener *l;
    pigeon_session  *s;
    int              rv;
    atomic_bool      done;
} admission_accept_job;

static void *run_admission_accept(void *p)
{
    admission_accept_job *j = (admission_accept_job *)p;
    j->rv = pigeon_listener_accept(j->l, &j->s);
    atomic_store(&j->done, true);
    return NULL;
}

static void test_listener_admission_ended(void)
{
    TEST("listener: accept fails once the admission thread has ended (🎯T97.16)");
    paired_couple c;
    if (make_couple(&c) != 0) { FAIL("keys"); return; }
    ctl_pair *control = ctl_pair_new();
    ctl_pair *listen = ctl_pair_new();
    pigeon_stream_handle *control_primary = NULL;
    control->end[1].vt.accept_stream(control->end[1].vt.userdata, &control_primary);
    admission_dial_ctx dctx = {.listen = listen};
    pigeon_listener_args la = {
        .control = &control->end[1].vt,
        .control_primary = control_primary,
        .identity = &c.backend_key,
        .dial_listen = admission_test_dial,
        .dial_userdata = &dctx,
        .owner_close = admission_test_owner_close,
        .owner_free = listener_test_owner_noop,
        .lookup = no_lookup,
    };
    pigeon_listener *l = NULL;
    if (pigeon_listener_init(&la, &l) != 0) { FAIL("listener_init"); return; }

    // An accept parks on a listen nobody connects to.
    admission_accept_job job = {.l = l};
    atomic_init(&job.done, false);
    pthread_t tid;
    if (pthread_create(&tid, NULL, run_admission_accept, &job) != 0) { FAIL("pthread_create"); return; }
    for (int i = 0; i < 5000 && dctx.dials == 0; i++) usleep(1000);
    usleep(100000); // let it reach the read on the listen's primary stream
    if (atomic_load(&job.done)) { FAIL("accept returned before admission ended"); return; }

    // The relay ends the control stream.
    control->end[0].vt.close_stream(control->end[0].vt.userdata, NULL);
    bool woke = false;
    for (int i = 0; i < 5000; i++) {
        if (atomic_load(&job.done)) { woke = true; break; }
        usleep(1000);
    }
    if (!woke) {
        ctl_abort(&listen->end[1], 0); // free the stuck accept so the test can end
    }
    pthread_join(tid, NULL);
    bool listen_aborted = listen->aborted && listen->abort_code == PIGEON_ABORT_ERROR_CODE;
    bool ok = woke && job.rv == PIGEON_ERR_ADMISSION_ENDED && job.s == NULL && listen_aborted &&
              dctx.owner_closes == 1;

    // A later accept fails the same way without dialling a listen.
    pigeon_session *s2 = NULL;
    int rv2 = pigeon_listener_accept(l, &s2);
    ok = ok && rv2 == PIGEON_ERR_ADMISSION_ENDED && s2 == NULL && dctx.dials == 1;
    pigeon_listener_close(l);
    ctl_pair_free(listen);
    ctl_pair_free(control);
    if (!ok) {
        printf("(woke=%d rv=%d aborted=%d closes=%d rv2=%d dials=%d) ", woke, job.rv, listen_aborted,
               dctx.owner_closes, rv2, dctx.dials);
        FAIL("expected the parked accept woken with PIGEON_ERR_ADMISSION_ENDED, its listen aborted, and the next accept refused");
        return;
    }
    PASS();
}

// --- Connection control: handshake deadline and abort (🎯T73.12) ---
//
// On ctl_transport.h: blocking reads with real (scaled) deadlines.

static uint64_t ms_since(uint64_t start_ns)
{
    return (ctl_now_ns() - start_ns) / 1000000ull;
}

typedef struct {
    paired_couple     *c;
    pigeon_transport  *t;
    pigeon_session    *s;
    int                rv;
} connect_job;

static void *run_connect(void *arg)
{
    connect_job *j = (connect_job *)arg;
    pigeon_stream_handle *primary = NULL;
    j->t->open_stream(j->t->userdata, &primary);
    pigeon_session_handshake_args a = client_args(j->c, j->t, primary, "r");
    j->rv = pigeon_session_connect(&a, &j->s);
    return NULL;
}

// The responder reads message 1, then the client goes silent: the
// confirm record never comes, and the deadline armed from that first
// byte ends the handshake with a timeout and an abort (section 14).
static void test_deadline_responder_silent_after_message1(void)
{
    TEST("deadline: responder, message 1 then silence");
    paired_couple c;
    if (make_couple(&c) != 0) { FAIL("setup"); return; }
    ctl_pair *p = ctl_pair_new();
    pigeon_stream_handle *cp = NULL, *bp = NULL;
    p->end[0].vt.open_stream(&p->end[0], &cp);
    p->end[1].vt.accept_stream(&p->end[1], &bp);
    pigeon_session_handshake_args ca = client_args(&c, &p->end[0].vt, cp, NULL);
    pigeon_session_handshake *ih = NULL;
    if (pigeon_session_handshake_initiator_new(&ca, &ih) != PIGEON_OK ||
        pigeon_session_handshake_write_message1(ih) != PIGEON_OK) {
        FAIL("message 1"); return;
    }
    pigeon_session_handshake_args ba = backend_args(&c, &p->end[1].vt, bp, couple_lookup);
    pigeon_session *s = NULL;
    uint64_t t0 = ctl_now_ns();
    int rv = pigeon_session_accept(&ba, &s);
    uint64_t took = ms_since(t0);
    bool ok = rv == PIGEON_ERR_TIMEOUT && s == NULL && p->end[1].timeouts == 1 &&
              p->end[1].armed_ms == PIGEON_SESSION_DEADLINE_MS &&
              p->end[1].armed_flags == PIGEON_TRANSPORT_DEADLINE_FROM_FIRST_BYTE &&
              p->aborted && p->abort_code == PIGEON_ABORT_ERROR_CODE &&
              took >= PIGEON_SESSION_DEADLINE_MS / CTL_TIME_SCALE / 2 && took < 5000;
    pigeon_session_handshake_free(ih);
    ctl_pair_free(p);
    if (!ok) { FAIL("expected a timeout, an abort with 0x1, and the deadline from the first byte"); return; }
    PASS();
}

// The backend never answers: the client's deadline, armed when it sent
// message 1, fails the connect.
static void test_deadline_initiator_silent_backend(void)
{
    TEST("deadline: initiator, backend never answers");
    paired_couple c;
    if (make_couple(&c) != 0) { FAIL("setup"); return; }
    ctl_pair *p = ctl_pair_new();
    connect_job j = {.c = &c, .t = &p->end[0].vt};
    run_connect(&j);
    bool ok = j.rv == PIGEON_ERR_TIMEOUT && j.s == NULL &&
              p->end[0].armed_ms == PIGEON_SESSION_DEADLINE_MS && p->end[0].armed_flags == 0 &&
              p->aborted && p->abort_code == PIGEON_ABORT_ERROR_CODE;
    ctl_pair_free(p);
    if (!ok) { FAIL("expected a timeout and an abort"); return; }
    PASS();
}

// A completed handshake leaves no deadline behind, and nothing aborts.
static void test_deadline_cleared_after_handshake(void)
{
    TEST("deadline: cleared once both sessions exist");
    paired_couple c;
    if (make_couple(&c) != 0) { FAIL("setup"); return; }
    ctl_pair *p = ctl_pair_new();
    connect_job j = {.c = &c, .t = &p->end[0].vt};
    pthread_t th;
    pthread_create(&th, NULL, run_connect, &j);
    pigeon_stream_handle *bp = NULL;
    p->end[1].vt.accept_stream(&p->end[1], &bp);
    pigeon_session_handshake_args ba = backend_args(&c, &p->end[1].vt, bp, couple_lookup);
    pigeon_session *s = NULL;
    int rv = pigeon_session_accept(&ba, &s);
    pthread_join(th, NULL);
    bool ok = rv == PIGEON_OK && j.rv == PIGEON_OK && !p->aborted &&
              p->end[0].deadline_arms == 1 && p->end[1].deadline_arms == 1 &&
              p->end[0].deadline_clears >= 1 && p->end[1].deadline_clears >= 1 &&
              p->end[0].deadline_ns == 0 && p->end[0].pending_ns == 0 &&
              p->end[1].deadline_ns == 0 && p->end[1].pending_ns == 0;
    pigeon_session_free(s);
    pigeon_session_free(j.s);
    ctl_pair_free(p);
    if (!ok) { FAIL("deadline left armed, or an abort"); return; }
    PASS();
}

// Any handshake failure closes the connection with 0x1 (section 14).
static void test_failed_handshake_aborts_connection(void)
{
    TEST("abort: a failed handshake closes with 0x1");
    paired_couple c;
    if (make_couple(&c) != 0) { FAIL("setup"); return; }
    ctl_pair *p = ctl_pair_new();
    connect_job j = {.c = &c, .t = &p->end[0].vt};
    pthread_t th;
    pthread_create(&th, NULL, run_connect, &j);
    pigeon_stream_handle *bp = NULL;
    p->end[1].vt.accept_stream(&p->end[1], &bp);
    pigeon_session_handshake_args ba = backend_args(&c, &p->end[1].vt, bp, no_lookup);
    pigeon_session *s = NULL;
    int rv = pigeon_session_accept(&ba, &s);
    pthread_join(th, NULL);
    bool ok = rv == PIGEON_ERR_UNKNOWN_PEER && s == NULL && j.rv != PIGEON_OK && j.s == NULL &&
              p->aborted && p->abort_code == PIGEON_ABORT_ERROR_CODE;
    ctl_pair_free(p);
    if (!ok) { FAIL("expected UNKNOWN_PEER and an abort with 0x1"); return; }
    PASS();
}

// A session abort (here, a forged stream record) closes the connection.
static void test_session_abort_closes_connection(void)
{
    TEST("abort: a session abort closes with 0x1");
    pigeon_loopback_endpoint *a = pigeon_loopback_new(), *b = pigeon_loopback_new();
    pigeon_loopback_pair(a, b);
    pigeon_transport ta, tb;
    pigeon_loopback_fill_transport(&ta, a);
    pigeon_loopback_fill_transport(&tb, b);
    pigeon_test_session_pair_args pa = {.initiator = &ta, .responder = &tb};
    pigeon_session *si = NULL, *sr = NULL;
    bool ok = pigeon_test_session_pair(&pa, &si, &sr) == 0;
    uint64_t code = 0;
    ok = ok && !pigeon_loopback_aborted(a, &code);
    pigeon_stream *st = NULL, *in = NULL;
    ok = ok && pigeon_session_open_stream(si, "x", &st) == PIGEON_OK &&
         pigeon_session_accept_next_stream(sr, &in) == PIGEON_OK;
    // A record with a bad tag on the stream.
    uint8_t forged[1 + 4 + 16] = {PIGEON_RECORD_TYPE_DATA, 1, 2, 3, 4};
    ok = ok && ta.send_on_stream(ta.userdata, pigeon_stream_transport_handle(st), forged, sizeof(forged)) == 0;
    uint8_t buf[16];
    ok = ok && pigeon_stream_recv(in, buf, sizeof(buf)) == PIGEON_ERR_AUTH && pigeon_session_aborted(sr);
    ok = ok && pigeon_loopback_aborted(b, &code) && code == PIGEON_ABORT_ERROR_CODE &&
         pigeon_loopback_aborted(a, &code) && code == PIGEON_ABORT_ERROR_CODE;
    pigeon_stream_free(st);
    pigeon_stream_free(in);
    pigeon_session_free(si);
    pigeon_session_free(sr);
    pigeon_loopback_free(a);
    pigeon_loopback_free(b);
    if (!ok) { FAIL("expected the session abort to close the connection with 0x1"); return; }
    PASS();
}

typedef struct {
    pigeon_stream *st;
    int            rv;
    bool           done;
    pthread_mutex_t *mu;
    pthread_cond_t  *cv;
} stream_job;

static void *run_send(void *arg)
{
    stream_job *j = (stream_job *)arg;
    int rv = pigeon_stream_send(j->st, (const uint8_t *)"stuck", 5);
    pthread_mutex_lock(j->mu);
    j->rv = rv;
    j->done = true;
    pthread_cond_broadcast(j->cv);
    pthread_mutex_unlock(j->mu);
    return NULL;
}

static void *run_reset(void *arg)
{
    stream_job *j = (stream_job *)arg;
    int rv = pigeon_stream_reset(j->st);
    pthread_mutex_lock(j->mu);
    j->rv = rv;
    j->done = true;
    pthread_cond_broadcast(j->cv);
    pthread_mutex_unlock(j->mu);
    return NULL;
}

// Waits up to timeout_ms for j->done.
static bool job_wait(stream_job *j, unsigned timeout_ms)
{
    uint64_t until = ctl_now_ns() + (uint64_t)timeout_ms * 1000000ull;
    pthread_mutex_lock(j->mu);
    while (!j->done && ctl_now_ns() < until) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_nsec += 10000000;
        if (ts.tv_nsec >= 1000000000) { ts.tv_sec++; ts.tv_nsec -= 1000000000; }
        pthread_cond_timedwait(j->cv, j->mu, &ts);
    }
    bool done = j->done;
    pthread_mutex_unlock(j->mu);
    return done;
}

// A sender blocked in the transport holds the stream's send lock; the
// reset must not wait for it, and the reset is what unblocks it.
static void test_reset_interrupts_blocked_sender(void)
{
    TEST("reset: interrupts a sender blocked in the transport");
    paired_couple c;
    if (make_couple(&c) != 0) { FAIL("setup"); return; }
    ctl_pair *p = ctl_pair_new();
    connect_job j = {.c = &c, .t = &p->end[0].vt};
    pthread_t th;
    pthread_create(&th, NULL, run_connect, &j);
    pigeon_stream_handle *bp = NULL;
    p->end[1].vt.accept_stream(&p->end[1], &bp);
    pigeon_session_handshake_args ba = backend_args(&c, &p->end[1].vt, bp, couple_lookup);
    pigeon_session *s = NULL;
    int rv = pigeon_session_accept(&ba, &s);
    pthread_join(th, NULL);
    if (rv != PIGEON_OK || j.rv != PIGEON_OK) { FAIL("handshake"); ctl_pair_free(p); return; }

    pigeon_stream *st = NULL;
    if (pigeon_session_open_stream(j.s, "slow", &st) != PIGEON_OK) { FAIL("open"); return; }
    pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
    pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
    pthread_mutex_lock(&p->mu);
    p->end[0].block_sends = true;
    pthread_mutex_unlock(&p->mu);
    stream_job sender = {.st = st, .mu = &mu, .cv = &cv};
    pthread_t ts;
    pthread_create(&ts, NULL, run_send, &sender);
    // Wait until the sender is inside the transport, holding send_mu.
    pthread_mutex_lock(&p->mu);
    while (!p->end[0].sender_blocked) pthread_cond_wait(&p->cv, &p->mu);
    pthread_mutex_unlock(&p->mu);

    stream_job resetter = {.st = st, .mu = &mu, .cv = &cv};
    pthread_t tr;
    pthread_create(&tr, NULL, run_reset, &resetter);
    bool reset_returned = job_wait(&resetter, 2000);
    bool sender_returned = job_wait(&sender, 2000);
    if (!reset_returned || !sender_returned) {
        ctl_abort(&p->end[0], PIGEON_ABORT_ERROR_CODE); // unwedge the threads before failing
    }
    pthread_join(tr, NULL);
    pthread_join(ts, NULL);
    bool ok = reset_returned && sender_returned && resetter.rv == PIGEON_OK && sender.rv != PIGEON_OK &&
              pigeon_stream_send(st, (const uint8_t *)"x", 1) != PIGEON_OK;
    pigeon_stream_free(st);
    pigeon_session_free(s);
    pigeon_session_free(j.s);
    ctl_pair_free(p);
    if (!ok) { FAIL("reset waited for the blocked sender, or the send succeeded"); return; }
    PASS();
}

static void test_pairing_driver_fsm_conformance(void)
{
    TEST("pairing driver FSM happy-path conformance (T60.4)");
    if (pigeon_pair_driver_replay_happy_path() != 0) {
        FAIL("driver trace rejected by generated pairing machines");
        return;
    }
    PASS();
}
int main(void)
{
    if (sodium_init() < 0) {
        fprintf(stderr, "sodium_init failed\n");
        return 1;
    }

    printf("pigeon C library tests\n\n");

    test_keypair();
    test_relay_auth_vector();
    test_framing();
    test_state_machine_init();
    test_state_machine_transitions();
    test_uvarint();
    test_session_stream_roundtrip();
    test_stream_fin_vs_reset_symbols();
    test_stream_fin_vs_reset_vtable();
    test_session_datagram_roundtrip();
    test_session_handshake_roundtrip();
    test_session_handshake_no_plaintext_route();
    test_session_admit_check();
    test_admission_serve();
    test_session_handshake_unknown_peer();
    test_session_handshake_message_lengths();
    test_session_replay_rejected();
    test_session_two_sessions_distinct_keys();
    test_session_tamper_handshake();
    test_listener_two_clients();
    test_listener_unknown_client();
    test_listener_admission_ended();
    test_pairing_driver_fsm_conformance();
    test_deadline_responder_silent_after_message1();
    test_deadline_initiator_silent_backend();
    test_deadline_cleared_after_handshake();
    test_failed_handshake_aborts_connection();
    test_session_abort_closes_connection();
    test_reset_interrupts_blocked_sender();

    printf("\n%d/%d tests passed\n", tests_passed, tests_run);
    return tests_passed == tests_run ? 0 : 1;
}
