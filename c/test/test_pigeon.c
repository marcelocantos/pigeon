// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#include "pigeon.h"
#include "loopback.h"
#include "v1_internal.h"
#include "record_internal.h"
#include "session_internal.h"
#include <assert.h>
#include <pthread.h>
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

// --- Session key derivation (ECDH + HKDF) ---

static void test_session_key_derivation(void)
{
    TEST("session key derivation (ECDH + HKDF)");
    pigeon_keypair alice, bob;
    pigeon_generate_keypair(&alice);
    pigeon_generate_keypair(&bob);

    const uint8_t info[] = "test-session";
    uint8_t alice_key[32], bob_key[32];

    int ret1 = pigeon_derive_session_key(alice.private_key, bob.public_key,
                                          info, sizeof(info) - 1, alice_key);
    int ret2 = pigeon_derive_session_key(bob.private_key, alice.public_key,
                                          info, sizeof(info) - 1, bob_key);
    if (ret1 != 0 || ret2 != 0) { FAIL("derivation error"); return; }

    // Both sides should derive the same key.
    if (memcmp(alice_key, bob_key, 32) != 0) { FAIL("keys don't match"); return; }

    // Different info should produce different keys.
    uint8_t other_key[32];
    const uint8_t info2[] = "other-session";
    pigeon_derive_session_key(alice.private_key, bob.public_key,
                              info2, sizeof(info2) - 1, other_key);
    if (memcmp(alice_key, other_key, 32) == 0) { FAIL("different info same key"); return; }

    PASS();
}

// --- Confirmation code ---

static void test_confirmation_code(void)
{
    TEST("confirmation code (order-independent)");
    pigeon_keypair alice, bob;
    pigeon_generate_keypair(&alice);
    pigeon_generate_keypair(&bob);

    char code_ab[7], code_ba[7];
    int ret1 = pigeon_derive_confirmation_code(alice.public_key, bob.public_key, code_ab);
    int ret2 = pigeon_derive_confirmation_code(bob.public_key, alice.public_key, code_ba);
    if (ret1 != 0 || ret2 != 0) { FAIL("derivation error"); return; }

    // Same code regardless of order.
    if (strcmp(code_ab, code_ba) != 0) { FAIL("codes differ"); return; }

    // 6 digits, null-terminated.
    if (strlen(code_ab) != 6) { FAIL("wrong length"); return; }
    for (int i = 0; i < 6; i++) {
        if (code_ab[i] < '0' || code_ab[i] > '9') { FAIL("non-digit"); return; }
    }

    PASS();
}

// --- Relay ownership proof (🎯T73.10) ---
//
// Frozen cross-language vector shared with relay_auth_test.go
// (TestRelayAuthVector): static private key 0x01..0x20, relay ephemeral
// private key 0x40..0x5f.

// Defined with the cross-language vector tests below.
static int hex_decode(const char *hex, uint8_t *buf, size_t buf_len);

static void test_relay_auth_vector(void)
{
    TEST("relay auth proof matches Go vector (T73.10)");
    static const char *want_id = "qqj_9wO1CyKX9PbhNQj3JA";
    static const char *want_register =
        "07a37cbc142093c8b755dc1b10e86cb426374ad16aa853ed0bdfc0b2b86d1c7c"
        "dd4e88c058660f50fe61ae0d909f417d7638cd7ccf897ba8da7f02e638ea0a79";
    static const char *want_listen =
        "07a37cbc142093c8b755dc1b10e86cb426374ad16aa853ed0bdfc0b2b86d1c7c"
        "2f23f15ba06e40bd5f883ef238c635c2da9f918fc0830c1521f6b5932738541a";

    uint8_t priv[32], eph_priv[32];
    for (int i = 0; i < 32; i++) {
        priv[i] = (uint8_t)(0x01 + i);
        eph_priv[i] = (uint8_t)(0x40 + i);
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
                                id, strlen(id), eph.public_key, got) != 0 ||
        hex_decode(want_register, want, sizeof(want)) != (int)sizeof(want) ||
        memcmp(got, want, sizeof(want)) != 0) {
        FAIL("register proof mismatch"); return;
    }
    if (pigeon_relay_auth_proof(&identity, PIGEON_RELAY_AUTH_ROLE_LISTEN,
                                id, strlen(id), eph.public_key, got) != 0 ||
        hex_decode(want_listen, want, sizeof(want)) != (int)sizeof(want) ||
        memcmp(got, want, sizeof(want)) != 0) {
        FAIL("listen proof mismatch"); return;
    }
    // A low-order (all-zero) challenge yields an all-zero DH result.
    uint8_t zero[32] = {0};
    if (pigeon_relay_auth_proof(&identity, PIGEON_RELAY_AUTH_ROLE_REGISTER,
                                id, strlen(id), zero, got) == 0) {
        FAIL("all-zero DH accepted"); return;
    }
    if (pigeon_relay_auth_proof(&identity, 0x03, id, strlen(id),
                                eph.public_key, got) == 0) {
        FAIL("unknown role accepted"); return;
    }
    PASS();
}

// --- Channel encrypt/decrypt round-trip ---

static void test_channel_roundtrip(void)
{
    TEST("channel encrypt/decrypt round-trip");
    pigeon_keypair alice, bob;
    pigeon_generate_keypair(&alice);
    pigeon_generate_keypair(&bob);

    // Derive send/recv keys for alice→bob direction.
    uint8_t a2b[32], b2a[32];
    const uint8_t info_a2b[] = "alice-to-bob";
    const uint8_t info_b2a[] = "bob-to-alice";
    pigeon_derive_session_key(alice.private_key, bob.public_key, info_a2b, sizeof(info_a2b) - 1, a2b);
    pigeon_derive_session_key(alice.private_key, bob.public_key, info_b2a, sizeof(info_b2a) - 1, b2a);

    pigeon_channel alice_ch, bob_ch;
    pigeon_channel_init(&alice_ch, a2b, b2a, PIGEON_MODE_STRICT);
    pigeon_channel_init(&bob_ch, b2a, a2b, PIGEON_MODE_STRICT);

    const char *msg = "hello from pigeon";
    uint8_t ciphertext[256], plaintext[256];

    int ct_len = pigeon_channel_encrypt(&alice_ch, (const uint8_t *)msg, strlen(msg),
                                         ciphertext, sizeof(ciphertext));
    if (ct_len < 0) { FAIL("encrypt failed"); return; }

    // Ciphertext should be longer than plaintext (8-byte seq + 16-byte tag).
    if ((size_t)ct_len != 8 + strlen(msg) + 16) { FAIL("wrong ciphertext length"); return; }

    int pt_len = pigeon_channel_decrypt(&bob_ch, ciphertext, (size_t)ct_len,
                                         plaintext, sizeof(plaintext));
    if (pt_len < 0) { FAIL("decrypt failed"); return; }
    if ((size_t)pt_len != strlen(msg)) { FAIL("wrong plaintext length"); return; }
    if (memcmp(plaintext, msg, (size_t)pt_len) != 0) { FAIL("plaintext mismatch"); return; }

    PASS();
}

// --- Symmetric channel ---

static void test_symmetric_channel(void)
{
    TEST("symmetric channel (client/server)");
    uint8_t master[32];
    randombytes_buf(master, 32);

    pigeon_channel client_ch, server_ch;
    int ret1 = pigeon_channel_init_symmetric(&client_ch, master, false);
    int ret2 = pigeon_channel_init_symmetric(&server_ch, master, true);
    if (ret1 != 0 || ret2 != 0) { FAIL("init error"); return; }

    // Client → server.
    const char *msg = "client says hi";
    uint8_t ct[256], pt[256];
    int ct_len = pigeon_channel_encrypt(&client_ch, (const uint8_t *)msg, strlen(msg), ct, sizeof(ct));
    int pt_len = pigeon_channel_decrypt(&server_ch, ct, (size_t)ct_len, pt, sizeof(pt));
    if (pt_len < 0 || (size_t)pt_len != strlen(msg) || memcmp(pt, msg, (size_t)pt_len) != 0) {
        FAIL("client→server failed"); return;
    }

    // Server → client.
    const char *reply = "server replies";
    ct_len = pigeon_channel_encrypt(&server_ch, (const uint8_t *)reply, strlen(reply), ct, sizeof(ct));
    pt_len = pigeon_channel_decrypt(&client_ch, ct, (size_t)ct_len, pt, sizeof(pt));
    if (pt_len < 0 || (size_t)pt_len != strlen(reply) || memcmp(pt, reply, (size_t)pt_len) != 0) {
        FAIL("server→client failed"); return;
    }

    PASS();
}

// --- Sequence number enforcement ---

static void test_sequence_strict(void)
{
    TEST("strict mode rejects out-of-order");
    uint8_t key[32];
    randombytes_buf(key, 32);

    pigeon_channel send_ch, recv_ch;
    pigeon_channel_init(&send_ch, key, key, PIGEON_MODE_STRICT);
    pigeon_channel_init(&recv_ch, key, key, PIGEON_MODE_STRICT);

    const char *msg = "seq test";
    uint8_t ct1[256], ct2[256], pt[256];

    pigeon_channel_encrypt(&send_ch, (const uint8_t *)msg, strlen(msg), ct1, sizeof(ct1));
    int ct2_len = pigeon_channel_encrypt(&send_ch, (const uint8_t *)msg, strlen(msg), ct2, sizeof(ct2));

    // Decrypt ct2 first (seq=1) — should fail because recv expects seq=0.
    int ret = pigeon_channel_decrypt(&recv_ch, ct2, (size_t)ct2_len, pt, sizeof(pt));
    if (ret >= 0) { FAIL("should have rejected out-of-order"); return; }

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

// --- Mock transport for send/recv round-trip tests ---

typedef struct {
    uint8_t stream_buf[PIGEON_MAX_MSG + 64]; // stream data buffer
    size_t  stream_write_pos;                // next byte to write
    size_t  stream_read_pos;                 // next byte to read
    uint8_t dgram_buf[PIGEON_MAX_MSG + 64];  // datagram buffer
    size_t  dgram_len;                       // current datagram size
} mock_transport_state;

static int mock_send_stream(void *ud, const uint8_t *data, size_t len)
{
    mock_transport_state *s = (mock_transport_state *)ud;
    if (s->stream_write_pos + len > sizeof(s->stream_buf)) return -1;
    memcpy(s->stream_buf + s->stream_write_pos, data, len);
    s->stream_write_pos += len;
    return 0;
}

static int mock_recv_stream(void *ud, uint8_t *buf, size_t buf_len, size_t *out_len)
{
    mock_transport_state *s = (mock_transport_state *)ud;
    size_t avail = s->stream_write_pos - s->stream_read_pos;
    size_t to_read = buf_len < avail ? buf_len : avail;
    if (to_read == 0) { *out_len = 0; return -1; } // nothing to read
    memcpy(buf, s->stream_buf + s->stream_read_pos, to_read);
    s->stream_read_pos += to_read;
    *out_len = to_read;
    return 0;
}

static int mock_send_datagram(void *ud, const uint8_t *data, size_t len)
{
    mock_transport_state *s = (mock_transport_state *)ud;
    if (len > sizeof(s->dgram_buf)) return -1;
    memcpy(s->dgram_buf, data, len);
    s->dgram_len = len;
    return 0;
}

static int mock_recv_datagram(void *ud, uint8_t *buf, size_t buf_len, size_t *out_len)
{
    mock_transport_state *s = (mock_transport_state *)ud;
    if (s->dgram_len == 0) { *out_len = 0; return -1; }
    size_t to_read = s->dgram_len < buf_len ? s->dgram_len : buf_len;
    memcpy(buf, s->dgram_buf, to_read);
    *out_len = to_read;
    s->dgram_len = 0;
    return 0;
}

static void init_mock_ctx(pigeon_ctx *ctx, mock_transport_state *state)
{
    memset(state, 0, sizeof(*state));
    pigeon_transport t = {
        .userdata     = state,
        .send_stream  = mock_send_stream,
        .recv_stream  = mock_recv_stream,
        .send_datagram  = mock_send_datagram,
        .recv_datagram  = mock_recv_datagram,
    };
    pigeon_init(ctx, &t);
}

// --- pigeon_send / pigeon_recv round-trip (unencrypted) ---

static void test_send_recv_unencrypted(void)
{
    TEST("pigeon_send/recv round-trip (unencrypted)");
    static pigeon_ctx ctx;
    static mock_transport_state state;
    init_mock_ctx(&ctx, &state);

    const char *msg = "hello pigeon";
    int ret = pigeon_send(&ctx, (const uint8_t *)msg, strlen(msg));
    if (ret != 0) { FAIL("pigeon_send failed"); return; }

    uint8_t out[256];
    int len = pigeon_recv(&ctx, out, sizeof(out));
    if (len < 0) { FAIL("pigeon_recv failed"); return; }
    if ((size_t)len != strlen(msg)) { FAIL("length mismatch"); return; }
    if (memcmp(out, msg, (size_t)len) != 0) { FAIL("data mismatch"); return; }
    // Channel must not be established (no keys set).
    if (ctx.stream_channel.established) { FAIL("channel should not be established"); return; }

    PASS();
}

// --- pigeon_send / pigeon_recv round-trip (encrypted) ---

static void test_send_recv_encrypted(void)
{
    TEST("pigeon_send/recv round-trip (encrypted)");
    static pigeon_ctx sender_ctx, receiver_ctx;
    static mock_transport_state state;
    init_mock_ctx(&sender_ctx, &state);
    // Receiver shares the same mock transport buffer.
    receiver_ctx = sender_ctx;

    // Establish symmetric channels: sender = client, receiver = server.
    uint8_t master[32];
    randombytes_buf(master, 32);
    if (pigeon_channel_init_symmetric(&sender_ctx.stream_channel, master, false) != 0) {
        FAIL("sender channel init failed"); return;
    }
    if (pigeon_channel_init_symmetric(&receiver_ctx.stream_channel, master, true) != 0) {
        FAIL("receiver channel init failed"); return;
    }
    // Both contexts share the same transport state pointer.
    receiver_ctx.transport = sender_ctx.transport;

    if (!sender_ctx.stream_channel.established) { FAIL("sender channel not established"); return; }
    if (!receiver_ctx.stream_channel.established) { FAIL("receiver channel not established"); return; }

    const char *msg = "encrypted pigeon message";
    int ret = pigeon_send(&sender_ctx, (const uint8_t *)msg, strlen(msg));
    if (ret != 0) { FAIL("pigeon_send failed"); return; }

    // Wire: the transport buffer now contains framed ciphertext.
    // Verify it does NOT contain the plaintext verbatim.
    if (memmem(state.stream_buf, state.stream_write_pos, msg, strlen(msg)) != NULL) {
        FAIL("plaintext found in wire buffer (not encrypted)"); return;
    }

    uint8_t out[256];
    int len = pigeon_recv(&receiver_ctx, out, sizeof(out));
    if (len < 0) { FAIL("pigeon_recv decrypt failed"); return; }
    if ((size_t)len != strlen(msg)) { FAIL("decrypted length mismatch"); return; }
    if (memcmp(out, msg, (size_t)len) != 0) { FAIL("decrypted data mismatch"); return; }

    PASS();
}

// --- pigeon_send_datagram / pigeon_recv_datagram round-trip (unencrypted) ---

static void test_send_recv_datagram_unencrypted(void)
{
    TEST("pigeon_send/recv_datagram round-trip (unencrypted)");
    static pigeon_ctx ctx;
    static mock_transport_state state;
    init_mock_ctx(&ctx, &state);

    const char *msg = "datagram hello";
    int ret = pigeon_send_datagram(&ctx, (const uint8_t *)msg, strlen(msg));
    if (ret != 0) { FAIL("pigeon_send_datagram failed"); return; }

    uint8_t out[256];
    int len = pigeon_recv_datagram(&ctx, out, sizeof(out));
    if (len < 0) { FAIL("pigeon_recv_datagram failed"); return; }
    if ((size_t)len != strlen(msg)) { FAIL("length mismatch"); return; }
    if (memcmp(out, msg, (size_t)len) != 0) { FAIL("data mismatch"); return; }

    PASS();
}

// --- pigeon_send_datagram / pigeon_recv_datagram round-trip (encrypted) ---

static void test_send_recv_datagram_encrypted(void)
{
    TEST("pigeon_send/recv_datagram round-trip (encrypted)");
    static pigeon_ctx sender_ctx, receiver_ctx;
    static mock_transport_state state;
    init_mock_ctx(&sender_ctx, &state);
    receiver_ctx = sender_ctx;

    uint8_t master[32];
    randombytes_buf(master, 32);
    if (pigeon_channel_init_symmetric(&sender_ctx.datagram_channel, master, false) != 0) {
        FAIL("sender datagram channel init failed"); return;
    }
    if (pigeon_channel_init_symmetric(&receiver_ctx.datagram_channel, master, true) != 0) {
        FAIL("receiver datagram channel init failed"); return;
    }
    receiver_ctx.transport = sender_ctx.transport;

    const char *msg = "encrypted datagram";
    int ret = pigeon_send_datagram(&sender_ctx, (const uint8_t *)msg, strlen(msg));
    if (ret != 0) { FAIL("pigeon_send_datagram failed"); return; }

    // Wire buffer must not contain plaintext.
    if (memmem(state.dgram_buf, state.dgram_len, msg, strlen(msg)) != NULL) {
        FAIL("plaintext found in datagram wire buffer"); return;
    }

    uint8_t out[256];
    int len = pigeon_recv_datagram(&receiver_ctx, out, sizeof(out));
    if (len < 0) { FAIL("pigeon_recv_datagram decrypt failed"); return; }
    if ((size_t)len != strlen(msg)) { FAIL("decrypted datagram length mismatch"); return; }
    if (memcmp(out, msg, (size_t)len) != 0) { FAIL("decrypted datagram data mismatch"); return; }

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

// --- pigeon_ctx init ---

static void test_ctx_init(void)
{
    TEST("pigeon_ctx init");
    // Use static storage: pigeon_ctx with PIGEON_MAX_MSG=1MiB is too
    // large for the stack. The pairing FSM is no longer pre-allocated
    // inside pigeon_ctx — callers declare their own
    // pigeon_responder_machine / pigeon_initiator_machine — so the only
    // post-init invariants to check are the channel state and the
    // zeroed transport pointers.
    static pigeon_ctx ctx;
    pigeon_init(&ctx, NULL);
    if (ctx.stream_channel.send_seq != 0) { FAIL("send_seq not zero"); return; }
    if (ctx.stream_channel.established) { FAIL("stream channel should not be established"); return; }
    if (ctx.datagram_channel.established) { FAIL("datagram channel should not be established"); return; }

    PASS();
}

// --- Datagram mode (gaps allowed, replays rejected) ---

static void test_datagram_mode(void)
{
    TEST("datagram mode (gaps ok, replays rejected)");
    uint8_t key[32];
    randombytes_buf(key, 32);

    pigeon_channel send_ch, recv_ch;
    pigeon_channel_init(&send_ch, key, key, PIGEON_MODE_DATAGRAMS);
    pigeon_channel_init(&recv_ch, key, key, PIGEON_MODE_DATAGRAMS);

    const char *msg = "dgram";
    uint8_t ct0[256], ct1[256], ct2[256], pt[256];

    // Encrypt seq 0, 1, 2.
    int ct0_len = pigeon_channel_encrypt(&send_ch, (const uint8_t *)msg, strlen(msg), ct0, sizeof(ct0));
    int ct1_len = pigeon_channel_encrypt(&send_ch, (const uint8_t *)msg, strlen(msg), ct1, sizeof(ct1));
    int ct2_len = pigeon_channel_encrypt(&send_ch, (const uint8_t *)msg, strlen(msg), ct2, sizeof(ct2));
    if (ct0_len < 0 || ct1_len < 0 || ct2_len < 0) { FAIL("encrypt failed"); return; }

    // Decrypt seq 2 first — gap allowed in datagram mode; recv_seq advances to 3.
    int ret2 = pigeon_channel_decrypt(&recv_ch, ct2, (size_t)ct2_len, pt, sizeof(pt));
    if (ret2 < 0) { FAIL("decrypt seq 2 should succeed"); return; }

    // Decrypt seq 0 — old (recv_seq is now 3), must be rejected.
    int ret0 = pigeon_channel_decrypt(&recv_ch, ct0, (size_t)ct0_len, pt, sizeof(pt));
    if (ret0 >= 0) { FAIL("replay of seq 0 should be rejected"); return; }

    // Decrypt seq 1 — also old, must be rejected.
    int ret1 = pigeon_channel_decrypt(&recv_ch, ct1, (size_t)ct1_len, pt, sizeof(pt));
    if (ret1 >= 0) { FAIL("replay of seq 1 should be rejected"); return; }

    PASS();
}

// --- Sequence counter increments correctly across many messages ---

static void test_multiple_messages(void)
{
    TEST("multiple messages (sequence counter increments)");
    uint8_t key[32];
    randombytes_buf(key, 32);

    pigeon_channel send_ch, recv_ch;
    pigeon_channel_init(&send_ch, key, key, PIGEON_MODE_STRICT);
    pigeon_channel_init(&recv_ch, key, key, PIGEON_MODE_STRICT);

    const char *msg = "ping";
    uint8_t ct[256], pt[256];

    for (int i = 0; i < 10; i++) {
        int ct_len = pigeon_channel_encrypt(&send_ch, (const uint8_t *)msg, strlen(msg), ct, sizeof(ct));
        if (ct_len < 0) { FAIL("encrypt failed"); return; }

        int pt_len = pigeon_channel_decrypt(&recv_ch, ct, (size_t)ct_len, pt, sizeof(pt));
        if (pt_len < 0) { FAIL("decrypt failed"); return; }
        if ((size_t)pt_len != strlen(msg)) { FAIL("wrong plaintext length"); return; }
        if (memcmp(pt, msg, (size_t)pt_len) != 0) { FAIL("plaintext mismatch"); return; }
    }

    PASS();
}

// --- Empty plaintext ---

static void test_empty_plaintext(void)
{
    TEST("empty plaintext (0-byte payload)");
    uint8_t key[32];
    randombytes_buf(key, 32);

    pigeon_channel send_ch, recv_ch;
    pigeon_channel_init(&send_ch, key, key, PIGEON_MODE_STRICT);
    pigeon_channel_init(&recv_ch, key, key, PIGEON_MODE_STRICT);

    uint8_t ct[64], pt[64];
    int ct_len = pigeon_channel_encrypt(&send_ch, (const uint8_t *)"", 0, ct, sizeof(ct));
    // Expected ciphertext: 8 (seq) + 0 (payload) + 16 (tag) = 24 bytes.
    if (ct_len != 24) { FAIL("wrong ciphertext length for empty payload"); return; }

    int pt_len = pigeon_channel_decrypt(&recv_ch, ct, (size_t)ct_len, pt, sizeof(pt));
    if (pt_len < 0) { FAIL("decrypt failed"); return; }
    if (pt_len != 0) { FAIL("expected zero-length plaintext"); return; }

    PASS();
}

// --- Buffer-too-small edge cases ---

static void test_buffer_too_small(void)
{
    TEST("buffer too small edge cases");
    uint8_t key[32];
    randombytes_buf(key, 32);

    pigeon_channel send_ch, recv_ch;
    pigeon_channel_init(&send_ch, key, key, PIGEON_MODE_STRICT);
    pigeon_channel_init(&recv_ch, key, key, PIGEON_MODE_STRICT);

    const char *msg = "hello";
    uint8_t ct[256], pt[256];

    // Encrypt into a buffer that is too small to hold seq + ciphertext + tag.
    // Minimum output for a 5-byte plaintext is 8 + 5 + 16 = 29 bytes.
    int ret = pigeon_channel_encrypt(&send_ch, (const uint8_t *)msg, strlen(msg), ct, 10);
    if (ret >= 0) { FAIL("encrypt with small out_len should return -1"); return; }

    // Produce a valid ciphertext for the decrypt tests.
    int ct_len = pigeon_channel_encrypt(&send_ch, (const uint8_t *)msg, strlen(msg), ct, sizeof(ct));
    if (ct_len < 0) { FAIL("encrypt failed"); return; }

    // Decrypt into a buffer that is too small for the plaintext.
    ret = pigeon_channel_decrypt(&recv_ch, ct, (size_t)ct_len, pt, 0);
    if (ret >= 0) { FAIL("decrypt with small out_len should return -1"); return; }

    // pigeon_frame_message with buf_len < 4 + payload length.
    uint8_t frame_buf[8];
    ret = pigeon_frame_message((const uint8_t *)msg, strlen(msg), frame_buf, 3);
    if (ret >= 0) { FAIL("frame_message with small buf_len should return -1"); return; }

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

// --- Cross-language vector validation ---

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

// Extract the value of a JSON string field from a flat JSON object.
// Writes a null-terminated copy into out (up to out_len - 1 chars).
// Returns 0 on success, -1 if not found or buffer too small.
static int json_extract_string(const char *json, const char *key,
                                char *out, size_t out_len)
{
    char pattern[128];
    snprintf(pattern, sizeof(pattern), "\"%s\": \"", key);
    const char *p = strstr(json, pattern);
    if (!p) return -1;
    p += strlen(pattern);
    const char *end = strchr(p, '"');
    if (!end) return -1;
    size_t len = (size_t)(end - p);
    if (len >= out_len) return -1;
    memcpy(out, p, len);
    out[len] = '\0';
    return 0;
}

static void test_cross_language_vectors(void)
{
    TEST("cross-language vector validation (Go->C)");

    // Load vectors.json — expected to be run from the repo root.
    const char *path = "c/test/vectors.json";
    FILE *f = fopen(path, "r");
    if (!f) {
        FAIL("could not open c/test/vectors.json (run from repo root)");
        return;
    }
    fseek(f, 0, SEEK_END);
    long file_size = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *json = malloc((size_t)file_size + 1);
    if (!json) { fclose(f); FAIL("malloc failed"); return; }
    fread(json, 1, (size_t)file_size, f);
    fclose(f);
    json[file_size] = '\0';

    // Extract all fields.
    char alice_private_hex[65], alice_public_hex[65];
    char bob_private_hex[65], bob_public_hex[65];
    char session_key_hex[65];
    char confirmation_code[8];
    char ciphertext_hex[512];
    char symmetric_master_hex[65];
    char symmetric_ciphertext_c2s_hex[512];
    char symmetric_ciphertext_s2c_hex[512];

    if (json_extract_string(json, "alice_private", alice_private_hex, sizeof(alice_private_hex)) != 0 ||
        json_extract_string(json, "alice_public",  alice_public_hex,  sizeof(alice_public_hex))  != 0 ||
        json_extract_string(json, "bob_private",   bob_private_hex,   sizeof(bob_private_hex))   != 0 ||
        json_extract_string(json, "bob_public",    bob_public_hex,    sizeof(bob_public_hex))    != 0 ||
        json_extract_string(json, "session_key",   session_key_hex,   sizeof(session_key_hex))   != 0 ||
        json_extract_string(json, "confirmation_code", confirmation_code, sizeof(confirmation_code)) != 0 ||
        json_extract_string(json, "ciphertext",    ciphertext_hex,    sizeof(ciphertext_hex))    != 0 ||
        json_extract_string(json, "symmetric_master", symmetric_master_hex, sizeof(symmetric_master_hex)) != 0 ||
        json_extract_string(json, "symmetric_ciphertext_c2s", symmetric_ciphertext_c2s_hex,
                            sizeof(symmetric_ciphertext_c2s_hex)) != 0 ||
        json_extract_string(json, "symmetric_ciphertext_s2c", symmetric_ciphertext_s2c_hex,
                            sizeof(symmetric_ciphertext_s2c_hex)) != 0) {
        free(json);
        FAIL("failed to extract one or more fields from vectors.json");
        return;
    }
    free(json);

    // Decode raw bytes.
    uint8_t alice_private[32], alice_public[32];
    uint8_t bob_private[32], bob_public[32];
    uint8_t expected_session_key[32];
    uint8_t ciphertext[256], symmetric_master[32];
    uint8_t sym_ct_c2s[256], sym_ct_s2c[256];

    if (hex_decode(alice_private_hex, alice_private, 32) < 0 ||
        hex_decode(alice_public_hex,  alice_public,  32) < 0 ||
        hex_decode(bob_private_hex,   bob_private,   32) < 0 ||
        hex_decode(bob_public_hex,    bob_public,    32) < 0 ||
        hex_decode(session_key_hex,   expected_session_key, 32) < 0) {
        FAIL("hex_decode failed for key material");
        return;
    }
    int ct_len = hex_decode(ciphertext_hex, ciphertext, sizeof(ciphertext));
    if (ct_len < 0) { FAIL("hex_decode failed for ciphertext"); return; }
    if (hex_decode(symmetric_master_hex, symmetric_master, 32) < 0) {
        FAIL("hex_decode failed for symmetric_master");
        return;
    }
    int sym_ct_c2s_len = hex_decode(symmetric_ciphertext_c2s_hex, sym_ct_c2s, sizeof(sym_ct_c2s));
    int sym_ct_s2c_len = hex_decode(symmetric_ciphertext_s2c_hex, sym_ct_s2c, sizeof(sym_ct_s2c));
    if (sym_ct_c2s_len < 0 || sym_ct_s2c_len < 0) {
        FAIL("hex_decode failed for symmetric ciphertexts");
        return;
    }

    // Verify public keys: X25519(private, base_point) must equal the vector value.
    uint8_t derived_alice_pub[32], derived_bob_pub[32];
    if (crypto_scalarmult_base(derived_alice_pub, alice_private) != 0 ||
        crypto_scalarmult_base(derived_bob_pub, bob_private) != 0) {
        FAIL("crypto_scalarmult_base failed");
        return;
    }
    if (memcmp(derived_alice_pub, alice_public, 32) != 0) {
        FAIL("alice derived public key does not match vector");
        return;
    }
    if (memcmp(derived_bob_pub, bob_public, 32) != 0) {
        FAIL("bob derived public key does not match vector");
        return;
    }

    // Session key: alice's private + bob's public, info="test-session".
    const uint8_t info_session[] = "test-session";
    uint8_t derived_session_key[32];
    if (pigeon_derive_session_key(alice_private, bob_public,
                                   info_session, sizeof(info_session) - 1,
                                   derived_session_key) != 0) {
        FAIL("pigeon_derive_session_key failed");
        return;
    }
    if (memcmp(derived_session_key, expected_session_key, 32) != 0) {
        FAIL("derived session key does not match Go vector");
        return;
    }
    // Bob's side must derive the same key.
    uint8_t bob_session_key[32];
    if (pigeon_derive_session_key(bob_private, alice_public,
                                   info_session, sizeof(info_session) - 1,
                                   bob_session_key) != 0) {
        FAIL("pigeon_derive_session_key (bob) failed");
        return;
    }
    if (memcmp(bob_session_key, expected_session_key, 32) != 0) {
        FAIL("bob session key does not match Go vector");
        return;
    }

    // Confirmation code.
    char derived_code[7];
    if (pigeon_derive_confirmation_code(alice_public, bob_public, derived_code) != 0) {
        FAIL("pigeon_derive_confirmation_code failed");
        return;
    }
    if (strcmp(derived_code, confirmation_code) != 0) {
        FAIL("confirmation code does not match Go vector");
        return;
    }

    // Decrypt the Go-generated ciphertext (alice->bob direction).
    // Go encrypted with alice's channel: sendKey = DeriveSessionKey(alice, bob, "alice-to-bob")
    // Bob's channel to decrypt: recvKey = DeriveSessionKey(bob, alice, "alice-to-bob")
    const uint8_t info_a2b[] = "alice-to-bob";
    const uint8_t info_b2a[] = "bob-to-alice";
    uint8_t bob_send_key[32], bob_recv_key[32];
    if (pigeon_derive_session_key(bob_private, alice_public,
                                   info_b2a, sizeof(info_b2a) - 1, bob_send_key) != 0 ||
        pigeon_derive_session_key(bob_private, alice_public,
                                   info_a2b, sizeof(info_a2b) - 1, bob_recv_key) != 0) {
        FAIL("pigeon_derive_session_key for alice-to-bob channel failed");
        return;
    }

    pigeon_channel bob_ch;
    pigeon_channel_init(&bob_ch, bob_send_key, bob_recv_key, PIGEON_MODE_STRICT);

    uint8_t plaintext[256];
    int pt_len = pigeon_channel_decrypt(&bob_ch, ciphertext, (size_t)ct_len,
                                         plaintext, sizeof(plaintext));
    if (pt_len < 0) {
        FAIL("channel_decrypt failed for Go-generated ciphertext");
        return;
    }
    const char *expected_plaintext = "hello from pigeon";
    if ((size_t)pt_len != strlen(expected_plaintext) ||
        memcmp(plaintext, expected_plaintext, (size_t)pt_len) != 0) {
        FAIL("decrypted plaintext does not match Go vector");
        return;
    }

    // Symmetric channel: server decrypts c2s, client decrypts s2c.
    pigeon_channel server_sym_ch, client_sym_ch;
    if (pigeon_channel_init_symmetric(&server_sym_ch, symmetric_master, true)  != 0 ||
        pigeon_channel_init_symmetric(&client_sym_ch, symmetric_master, false) != 0) {
        FAIL("pigeon_channel_init_symmetric failed");
        return;
    }

    uint8_t sym_pt[256];
    const char *expected_sym_plaintext = "symmetric test";

    int sym_pt_len = pigeon_channel_decrypt(&server_sym_ch, sym_ct_c2s, (size_t)sym_ct_c2s_len,
                                             sym_pt, sizeof(sym_pt));
    if (sym_pt_len < 0) {
        FAIL("symmetric c2s decrypt failed");
        return;
    }
    if ((size_t)sym_pt_len != strlen(expected_sym_plaintext) ||
        memcmp(sym_pt, expected_sym_plaintext, (size_t)sym_pt_len) != 0) {
        FAIL("symmetric c2s plaintext does not match Go vector");
        return;
    }

    sym_pt_len = pigeon_channel_decrypt(&client_sym_ch, sym_ct_s2c, (size_t)sym_ct_s2c_len,
                                         sym_pt, sizeof(sym_pt));
    if (sym_pt_len < 0) {
        FAIL("symmetric s2c decrypt failed");
        return;
    }
    if ((size_t)sym_pt_len != strlen(expected_sym_plaintext) ||
        memcmp(sym_pt, expected_sym_plaintext, (size_t)sym_pt_len) != 0) {
        FAIL("symmetric s2c plaintext does not match Go vector");
        return;
    }

    PASS();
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

static void test_stream_header(void)
{
    TEST("stream-header encode/decode (T45: [varint name-len][name])");

    // "chat" (length 4 -> varint 0x04). Expected wire: 04 'c' 'h' 'a' 't'.
    {
        uint8_t out[32];
        int n = pigeon_wire_stream_header_encode("chat", 4, out, sizeof(out));
        if (n != 5) { FAIL("chat encode wrong length"); return; }
        const uint8_t want[] = {0x04, 'c','h','a','t'};
        if (memcmp(out, want, 5) != 0) { FAIL("chat encode bytes mismatch"); return; }

        char name[32]; size_t name_len = 0;
        int consumed = pigeon_wire_stream_header_decode(out, (size_t)n,
                                                        name, sizeof(name),
                                                        &name_len);
        if (consumed != 5) { FAIL("chat decode consumed wrong"); return; }
        if (name_len != 4 || strcmp(name, "chat") != 0) { FAIL("chat decode name mismatch"); return; }
    }

    // Primary: empty name -> [0x00] (just the varint 0).
    {
        uint8_t out[32];
        int n = pigeon_wire_stream_header_encode(NULL, 0, out, sizeof(out));
        if (n != 1) { FAIL("empty encode wrong length"); return; }
        if (out[0] != 0x00) { FAIL("empty encode byte"); return; }

        char name[8]; size_t name_len = 1;
        int consumed = pigeon_wire_stream_header_decode(out, (size_t)n,
                                                        name, sizeof(name),
                                                        &name_len);
        if (consumed != 1) { FAIL("empty decode consumed"); return; }
        if (name_len != 0 || name[0] != '\0') { FAIL("empty decode name"); return; }
    }

    // Named: "control" (length 7 -> varint 0x07).
    {
        uint8_t out[32];
        int n = pigeon_wire_stream_header_encode("control", 7, out, sizeof(out));
        if (n != 8) { FAIL("control encode wrong length"); return; }
        const uint8_t want[] = {0x07, 'c','o','n','t','r','o','l'};
        if (memcmp(out, want, 8) != 0) { FAIL("control encode bytes"); return; }

        char name[16]; size_t name_len = 0;
        int consumed = pigeon_wire_stream_header_decode(out, (size_t)n,
                                                        name, sizeof(name),
                                                        &name_len);
        if (consumed != 8) { FAIL("control decode consumed"); return; }
        if (name_len != 7 || strcmp(name, "control") != 0) { FAIL("control decode name"); return; }
    }

    // Decode rejects a name longer than name_buf (must leave room for NUL).
    {
        uint8_t out[32];
        int n = pigeon_wire_stream_header_encode("abcdef", 6, out, sizeof(out));
        if (n != 7) { FAIL("setup"); return; }
        char small[6]; size_t nl = 0;
        if (pigeon_wire_stream_header_decode(out, (size_t)n, small, sizeof(small), &nl) >= 0) {
            FAIL("decode should fail when name_buf too small for NUL"); return;
        }
    }

    PASS();
}

static void test_datagram_framing(void)
{
    TEST("datagram framing: AEAD([varint id][payload]) (T45: no tag prefix)");

    uint8_t key[32];
    randombytes_buf(key, 32);

    // Two ends sharing the same symmetric key: one sends, the other receives.
    pigeon_channel send_ch, recv_ch;
    pigeon_channel_init(&send_ch, key, key, PIGEON_MODE_DATAGRAMS);
    pigeon_channel_init(&recv_ch, key, key, PIGEON_MODE_DATAGRAMS);

    {
        const uint8_t payload[] = "hello";
        uint8_t wire[256];
        int wn = pigeon_encode_datagram(&send_ch, /*channel_id=*/1,
                                        payload, sizeof(payload) - 1,
                                        wire, sizeof(wire));
        if (wn < 0) { FAIL("encode datagram"); return; }

        uint64_t cid = 0; uint8_t out[256];
        int pn = pigeon_decode_datagram(&recv_ch, wire, (size_t)wn,
                                        &cid, out, sizeof(out));
        if (pn != (int)(sizeof(payload) - 1)) { FAIL("decode wrong len"); return; }
        if (cid != 1) { FAIL("decode channel id"); return; }
        if (memcmp(out, payload, sizeof(payload) - 1) != 0) { FAIL("decode payload"); return; }
    }

    // Multi-byte channel id (300 -> varint ac 02).
    randombytes_buf(key, 32);
    pigeon_channel_init(&send_ch, key, key, PIGEON_MODE_DATAGRAMS);
    pigeon_channel_init(&recv_ch, key, key, PIGEON_MODE_DATAGRAMS);
    {
        const uint8_t payload[] = "ping";
        uint8_t wire[256];
        int wn = pigeon_encode_datagram(&send_ch, /*channel_id=*/300,
                                        payload, sizeof(payload) - 1,
                                        wire, sizeof(wire));
        if (wn < 0) { FAIL("encode datagram (multi-byte cid)"); return; }

        uint64_t cid = 0; uint8_t out[256];
        int pn = pigeon_decode_datagram(&recv_ch, wire, (size_t)wn,
                                        &cid, out, sizeof(out));
        if (pn != (int)(sizeof(payload) - 1)) { FAIL("decode wrong len"); return; }
        if (cid != 300) { FAIL("decode channel id"); return; }
        if (memcmp(out, payload, sizeof(payload) - 1) != 0) { FAIL("decode payload"); return; }
    }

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

static pigeon_session_handshake_args client_args(paired_couple *c, pigeon_transport *t,
                                                 pigeon_stream_handle *primary, const char *route)
{
    pigeon_session_handshake_args a = {
        .identity = &c->client_key,
        .record = &c->client_rec,
        .route = route,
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
    if (n != 96 + 1 + strlen("secret-route")) { FAIL("message 1 length"); return; }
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
    size_t bad_lengths[] = {0, 48, 80, 96, 226, 300};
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

// A relay that rewrites any one byte of message 1 or message 2 makes
// both sides fail (sections 6 and 7).
static void test_session_tamper_handshake(void)
{
    TEST("session handshake: any one-byte tamper fails both sides");
    paired_couple c;
    if (make_couple(&c) != 0) { FAIL("setup"); return; }
    for (int which = 1; which <= 2; which++) {
        size_t len = which == 1 ? 96 + 1 + 3 : 48;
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

// The v1 pairing pipe (Swift / Kotlin until 🎯T73.7 / 🎯T73.8) is a
// separate object from a session and carries ceremony bytes verbatim.
static void test_pairing_pipe_is_separate(void)
{
    TEST("pairing pipe: separate from sessions, carries bytes verbatim");
    handshake_pipe p;
    if (pipe_setup(&p) != 0) { FAIL("setup"); return; }
    pigeon_pairing_pipe pipe;
    if (pigeon_pairing_pipe_connect(&pipe, &p.tc, p.cs) != 0) { FAIL("pipe connect"); return; }
    uint8_t hdr[16]; size_t hn = 0;
    if (p.tb.recv_on_stream(p.tb.userdata, p.bs, hdr, sizeof(hdr), &hn) != 0 || hn != 0) {
        FAIL("arrival marker"); return;
    }
    if (pigeon_pairing_pipe_send(&pipe, (const uint8_t *)"hi", 2) != 0) { FAIL("pipe send"); return; }
    uint8_t buf[32]; size_t got = 0;
    if (p.tb.recv_on_stream(p.tb.userdata, p.bs, buf, sizeof(buf), &got) != 0 ||
        got != 2 || memcmp(buf, "hi", 2) != 0) {
        FAIL("pipe message mismatch"); return;
    }
    if (p.tb.send_on_stream(p.tb.userdata, p.bs, (const uint8_t *)"yo", 2) != 0 ||
        pigeon_pairing_pipe_recv(&pipe, buf, sizeof(buf)) != 2 || memcmp(buf, "yo", 2) != 0) {
        FAIL("pipe recv"); return;
    }
    pipe_drain(&p);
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
    test_session_key_derivation();
    test_confirmation_code();
    test_relay_auth_vector();
    test_channel_roundtrip();
    test_symmetric_channel();
    test_sequence_strict();
    test_framing();
    test_state_machine_init();
    test_ctx_init();
    test_datagram_mode();
    test_multiple_messages();
    test_empty_plaintext();
    test_buffer_too_small();
    test_state_machine_transitions();
    test_cross_language_vectors();
    test_uvarint();
    test_stream_header();
    test_datagram_framing();
    test_session_stream_roundtrip();
    test_stream_fin_vs_reset_symbols();
    test_stream_fin_vs_reset_vtable();
    test_session_datagram_roundtrip();
    test_send_recv_unencrypted();
    test_send_recv_encrypted();
    test_send_recv_datagram_unencrypted();
    test_send_recv_datagram_encrypted();
    test_session_handshake_roundtrip();
    test_session_handshake_no_plaintext_route();
    test_session_handshake_unknown_peer();
    test_session_handshake_message_lengths();
    test_session_replay_rejected();
    test_session_two_sessions_distinct_keys();
    test_session_tamper_handshake();
    test_listener_two_clients();
    test_listener_unknown_client();
    test_pairing_pipe_is_separate();
    test_pairing_driver_fsm_conformance();

    printf("\n%d/%d tests passed\n", tests_passed, tests_run);
    return tests_passed == tests_run ? 0 : 1;
}
