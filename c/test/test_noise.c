// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Tests for the Noise_IKpsk2_25519_ChaChaPoly_SHA256 handshake
// (c/src/noise.c, 🎯T73.2).
//
// The oracle is published test vectors, checked in as
// c/test/noise_vectors.txt (that file's header records the provenance):
//
//   cacophony  https://github.com/haskell-cryptography/cacophony/blob/8ee9d41e34a1a596cfa3ab12aa4069ff87dc1247/vectors/cacophony.txt
//              sha256 3bde7c09a6f349ee11c825c50fcc02649f8f02a47c857a459206b357f9386cae
//   flynn      https://github.com/flynn/noise/blob/4d9f71cd4ba1fe81415efac312664ccc4bc79b46/vectors.txt
//              sha256 0b8a1305176c95952802b114baa4aa2a3d6e7c33fdf2035b60b8c92058a50d9c
//
// With each vector's ephemeral keys injected through the test-only hook,
// the test reproduces both handshake messages byte for byte, the
// handshake hash where the vector publishes one, and every transport
// ciphertext (through Noise CipherStates built from the Split() keys).
//
// Build: compile dist/pigeon.c with -DPIGEON_NOISE_TEST_HOOKS and -Ic/src
// (see the Makefile's test-c-only target). Usage:
//   test_noise [path/to/noise_vectors.txt]

#include "pigeon.h"
#include "noise_internal.h"

#include <sodium.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if !defined(PIGEON_NOISE_TEST_HOOKS)
#error "test_noise needs -DPIGEON_NOISE_TEST_HOOKS"
#endif

#define DEFAULT_VECTOR_PATH "c/test/noise_vectors.txt"
#define PROTOCOL_NAME "Noise_IKpsk2_25519_ChaChaPoly_SHA256"

// Ratchet: the fixture holds exactly this many vectors, and this many
// of them publish a handshake hash. Changing the fixture means changing
// these on purpose.
#define EXPECTED_VECTORS 5
#define EXPECTED_HASH_VECTORS 1

#define VEC_MAX_MESSAGES 16
#define VEC_MAX_BYTES 1024
#define VEC_LINE_MAX 4096
#define VEC_NAME_MAX 128

// The first transport message (msg_2) follows the two handshake messages.
#define FIRST_TRANSPORT_MESSAGE 2

#define KEY_LEN PIGEON_NOISE_KEY_LEN
#define MSG_BUF_LEN 2048

static int tests_run = 0;
static int tests_passed = 0;

#define TEST(name) \
    do { \
        tests_run++; \
        printf("  %-58s", name); \
        fflush(stdout); \
    } while (0)

#define PASS() \
    do { \
        tests_passed++; \
        printf("OK\n"); \
    } while (0)

// Inside a bool-returning check function: report and return false.
#define CHECK(cond, ...) \
    do { \
        if (!(cond)) { \
            printf("FAIL (%s:%d): ", __FILE__, __LINE__); \
            printf(__VA_ARGS__); \
            printf("\n"); \
            return false; \
        } \
    } while (0)

static void run(const char *name, bool (*fn)(void))
{
    TEST(name);
    if (fn()) PASS();
}

// --- Fixture parsing ---

typedef struct {
    uint8_t bytes[VEC_MAX_BYTES];
    size_t len;
    bool present;
} vec_field;

typedef struct {
    int first_line;
    char handshake[VEC_NAME_MAX];
    vec_field init_static;
    vec_field init_remote_static;
    vec_field resp_static;
    vec_field init_ephemeral;
    vec_field resp_ephemeral;
    vec_field prologue;
    vec_field psk;
    vec_field handshake_hash;
    vec_field payload[VEC_MAX_MESSAGES];
    vec_field ciphertext[VEC_MAX_MESSAGES];
    size_t message_count;
} vector;

static bool hex_decode(vec_field *f, const char *hex)
{
    size_t hex_len = strlen(hex);
    if (hex_len % 2 != 0 || hex_len / 2 > VEC_MAX_BYTES) return false;
    size_t bin_len = 0;
    if (sodium_hex2bin(f->bytes, sizeof(f->bytes), hex, hex_len, NULL, &bin_len, NULL) != 0) {
        return false;
    }
    if (bin_len != hex_len / 2) return false;
    f->len = bin_len;
    f->present = true;
    return true;
}

// Assigns key=value to v. Returns false for an unknown key or bad value.
static bool vector_set(vector *v, const char *key, const char *value)
{
    if (strcmp(key, "handshake") == 0) {
        if (strlen(value) >= sizeof(v->handshake)) return false;
        strcpy(v->handshake, value);
        return true;
    }
    if (strcmp(key, "init_static") == 0) return hex_decode(&v->init_static, value);
    if (strcmp(key, "init_remote_static") == 0) return hex_decode(&v->init_remote_static, value);
    if (strcmp(key, "resp_static") == 0) return hex_decode(&v->resp_static, value);
    if (strcmp(key, "gen_init_ephemeral") == 0) return hex_decode(&v->init_ephemeral, value);
    if (strcmp(key, "gen_resp_ephemeral") == 0) return hex_decode(&v->resp_ephemeral, value);
    if (strcmp(key, "prologue") == 0) return hex_decode(&v->prologue, value);
    if (strcmp(key, "preshared_key") == 0) return hex_decode(&v->psk, value);
    if (strcmp(key, "handshake_hash") == 0) return hex_decode(&v->handshake_hash, value);

    static const char msg_prefix[] = "msg_";
    if (strncmp(key, msg_prefix, sizeof(msg_prefix) - 1) != 0) return false;
    char *rest = NULL;
    unsigned long index = strtoul(key + sizeof(msg_prefix) - 1, &rest, 10);
    if (rest == key + sizeof(msg_prefix) - 1 || index >= VEC_MAX_MESSAGES) return false;
    vec_field *field;
    if (strcmp(rest, "_payload") == 0) {
        field = &v->payload[index];
    } else if (strcmp(rest, "_ciphertext") == 0) {
        field = &v->ciphertext[index];
    } else {
        return false;
    }
    if (index + 1 > v->message_count) v->message_count = index + 1;
    return hex_decode(field, value);
}

// Reads every vector block. Returns the count, or -1 on a parse error.
static int load_vectors(const char *path, vector *out, int cap)
{
    FILE *fp = fopen(path, "r");
    if (!fp) {
        printf("cannot open %s\n", path);
        return -1;
    }
    char line[VEC_LINE_MAX];
    int count = 0;
    int line_no = 0;
    bool in_block = false;
    bool ok = true;
    while (ok && fgets(line, sizeof(line), fp)) {
        line_no++;
        size_t len = strlen(line);
        if (len > 0 && line[len - 1] != '\n' && !feof(fp)) {
            printf("%s:%d: line too long\n", path, line_no);
            ok = false;
            break;
        }
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = '\0';
        if (line[0] == '#') continue;
        if (len == 0) {
            if (in_block) count++;
            in_block = false;
            continue;
        }
        if (!in_block) {
            if (count >= cap) {
                printf("%s:%d: more than %d vectors\n", path, line_no, cap);
                ok = false;
                break;
            }
            memset(&out[count], 0, sizeof(out[count]));
            out[count].first_line = line_no;
            in_block = true;
        }
        char *eq = strchr(line, '=');
        if (!eq) {
            printf("%s:%d: expected key=value\n", path, line_no);
            ok = false;
            break;
        }
        *eq = '\0';
        if (!vector_set(&out[count], line, eq + 1)) {
            printf("%s:%d: bad entry for key '%s'\n", path, line_no, line);
            ok = false;
        }
    }
    if (ok && in_block) count++;
    fclose(fp);
    return ok ? count : -1;
}

// --- Vector replay ---

static bool field_equals(const vec_field *f, const uint8_t *bytes, size_t len)
{
    return f->len == len && (len == 0 || memcmp(f->bytes, bytes, len) == 0);
}

static bool check_key_field(const vec_field *f)
{
    return f->present && f->len == KEY_LEN;
}

// Replays one vector. The handshakes and results are freed by the caller
// through the context so every CHECK can return early.
typedef struct {
    pigeon_noise_handshake *initiator;
    pigeon_noise_handshake *responder;
    pigeon_noise_result *init_result;
    pigeon_noise_result *resp_result;
    pigeon_noise_cipherstate init_send, init_recv, resp_send, resp_recv;
} replay_ctx;

static void replay_ctx_free(replay_ctx *c)
{
    pigeon_noise_handshake_free(c->initiator);
    pigeon_noise_handshake_free(c->responder);
    pigeon_noise_result_free(c->init_result);
    pigeon_noise_result_free(c->resp_result);
    pigeon_noise_cs_wipe(&c->init_send);
    pigeon_noise_cs_wipe(&c->init_recv);
    pigeon_noise_cs_wipe(&c->resp_send);
    pigeon_noise_cs_wipe(&c->resp_recv);
}

static bool replay_vector(const vector *v, replay_ctx *c)
{
    CHECK(strcmp(v->handshake, PROTOCOL_NAME) == 0, "protocol '%s' is not %s", v->handshake,
          PROTOCOL_NAME);
    CHECK(check_key_field(&v->init_static), "init_static missing");
    CHECK(check_key_field(&v->resp_static), "resp_static missing");
    CHECK(check_key_field(&v->init_ephemeral), "gen_init_ephemeral missing");
    CHECK(check_key_field(&v->resp_ephemeral), "gen_resp_ephemeral missing");
    CHECK(v->psk.present && v->psk.len == PIGEON_NOISE_PSK_LEN, "preshared_key missing");
    CHECK(v->message_count >= FIRST_TRANSPORT_MESSAGE, "fewer than two messages");
    for (size_t i = 0; i < v->message_count; i++) {
        CHECK(v->payload[i].present && v->ciphertext[i].present, "msg_%zu incomplete", i);
    }

    uint8_t init_pub[KEY_LEN];
    uint8_t resp_pub[KEY_LEN];
    CHECK(crypto_scalarmult_base(init_pub, v->init_static.bytes) == 0, "init pub");
    CHECK(crypto_scalarmult_base(resp_pub, v->resp_static.bytes) == 0, "resp pub");
    if (v->init_remote_static.present) {
        CHECK(field_equals(&v->init_remote_static, resp_pub, KEY_LEN),
              "init_remote_static is not the responder's public key");
    }

    const uint8_t *prologue = v->prologue.present ? v->prologue.bytes : NULL;
    size_t prologue_len = v->prologue.present ? v->prologue.len : 0;
    int rv = pigeon_noise_initiator_new(&c->initiator, v->init_static.bytes, resp_pub,
                                        prologue, prologue_len);
    CHECK(rv == PIGEON_NOISE_OK, "initiator_new: %d", rv);
    rv = pigeon_noise_responder_new(&c->responder, v->resp_static.bytes, prologue, prologue_len);
    CHECK(rv == PIGEON_NOISE_OK, "responder_new: %d", rv);
    CHECK(pigeon_noise_test_set_ephemeral(c->initiator, v->init_ephemeral.bytes) == PIGEON_NOISE_OK,
          "set initiator ephemeral");
    CHECK(pigeon_noise_test_set_ephemeral(c->responder, v->resp_ephemeral.bytes) == PIGEON_NOISE_OK,
          "set responder ephemeral");

    uint8_t msg[MSG_BUF_LEN];
    uint8_t plain[MSG_BUF_LEN];
    size_t msg_len = 0;
    size_t plain_len = 0;

    // Message 1: -> e, es, s, ss
    rv = pigeon_noise_write_message1(c->initiator, v->payload[0].bytes, v->payload[0].len,
                                     msg, sizeof(msg), &msg_len);
    CHECK(rv == PIGEON_NOISE_OK, "write_message1: %d", rv);
    CHECK(field_equals(&v->ciphertext[0], msg, msg_len), "message 1 differs from the vector");
    rv = pigeon_noise_read_message1(c->responder, msg, msg_len, plain, sizeof(plain), &plain_len);
    CHECK(rv == PIGEON_NOISE_OK, "read_message1: %d", rv);
    CHECK(field_equals(&v->payload[0], plain, plain_len), "payload 1 differs");
    uint8_t seen_static[KEY_LEN];
    CHECK(pigeon_noise_remote_static(c->responder, seen_static) == PIGEON_NOISE_OK, "remote_static");
    CHECK(memcmp(seen_static, init_pub, KEY_LEN) == 0, "responder saw the wrong initiator static");

    // Message 2: <- e, ee, se, psk
    rv = pigeon_noise_write_message2(c->responder, v->psk.bytes, v->payload[1].bytes,
                                     v->payload[1].len, msg, sizeof(msg), &msg_len);
    CHECK(rv == PIGEON_NOISE_OK, "write_message2: %d", rv);
    CHECK(field_equals(&v->ciphertext[1], msg, msg_len), "message 2 differs from the vector");
    rv = pigeon_noise_read_message2(c->initiator, v->psk.bytes, msg, msg_len,
                                    plain, sizeof(plain), &plain_len);
    CHECK(rv == PIGEON_NOISE_OK, "read_message2: %d", rv);
    CHECK(field_equals(&v->payload[1], plain, plain_len), "payload 2 differs");

    CHECK(!pigeon_noise_test_secrets_wiped(c->initiator), "secrets gone before finish");
    CHECK(pigeon_noise_handshake_finish(c->initiator, &c->init_result) == PIGEON_NOISE_OK,
          "initiator finish");
    CHECK(pigeon_noise_handshake_finish(c->responder, &c->resp_result) == PIGEON_NOISE_OK,
          "responder finish");
    CHECK(pigeon_noise_test_secrets_wiped(c->initiator), "initiator not wiped after finish");
    CHECK(pigeon_noise_test_secrets_wiped(c->responder), "responder not wiped after finish");

    uint8_t init_h[PIGEON_NOISE_HASH_LEN];
    uint8_t resp_h[PIGEON_NOISE_HASH_LEN];
    CHECK(pigeon_noise_result_handshake_hash(c->init_result, init_h) == PIGEON_NOISE_OK, "hash");
    CHECK(pigeon_noise_result_handshake_hash(c->resp_result, resp_h) == PIGEON_NOISE_OK, "hash");
    CHECK(memcmp(init_h, resp_h, sizeof(init_h)) == 0, "handshake hashes differ");
    if (v->handshake_hash.present) {
        CHECK(field_equals(&v->handshake_hash, init_h, sizeof(init_h)),
              "handshake hash differs from the vector");
    }
    CHECK(pigeon_noise_result_remote_static(c->init_result, seen_static) == PIGEON_NOISE_OK, "rs");
    CHECK(memcmp(seen_static, resp_pub, KEY_LEN) == 0, "initiator result has wrong remote static");
    CHECK(pigeon_noise_result_remote_static(c->resp_result, seen_static) == PIGEON_NOISE_OK, "rs");
    CHECK(memcmp(seen_static, init_pub, KEY_LEN) == 0, "responder result has wrong remote static");

    // Transport: Noise CipherStates from Split(), AD empty.
    uint8_t send_key[PIGEON_NOISE_CIPHER_KEY_LEN];
    uint8_t recv_key[PIGEON_NOISE_CIPHER_KEY_LEN];
    CHECK(pigeon_noise_result_take_split_keys(c->init_result, send_key, recv_key) == PIGEON_NOISE_OK,
          "take initiator keys");
    pigeon_noise_cs_init(&c->init_send, send_key);
    pigeon_noise_cs_init(&c->init_recv, recv_key);
    CHECK(pigeon_noise_result_take_split_keys(c->resp_result, send_key, recv_key) == PIGEON_NOISE_OK,
          "take responder keys");
    pigeon_noise_cs_init(&c->resp_send, send_key);
    pigeon_noise_cs_init(&c->resp_recv, recv_key);
    CHECK(pigeon_noise_result_take_split_keys(c->resp_result, send_key, recv_key) == PIGEON_NOISE_ERR_STATE,
          "split keys taken twice");
    sodium_memzero(send_key, sizeof(send_key));
    sodium_memzero(recv_key, sizeof(recv_key));

    for (size_t i = FIRST_TRANSPORT_MESSAGE; i < v->message_count; i++) {
        bool from_initiator = (i % 2) == 0;
        pigeon_noise_cipherstate *sender = from_initiator ? &c->init_send : &c->resp_send;
        pigeon_noise_cipherstate *receiver = from_initiator ? &c->resp_recv : &c->init_recv;
        rv = pigeon_noise_cs_encrypt(sender, NULL, 0, v->payload[i].bytes, v->payload[i].len,
                                     msg, sizeof(msg), &msg_len);
        CHECK(rv == PIGEON_NOISE_OK, "transport encrypt msg_%zu: %d", i, rv);
        CHECK(field_equals(&v->ciphertext[i], msg, msg_len), "transport msg_%zu differs", i);
        rv = pigeon_noise_cs_decrypt(receiver, NULL, 0, msg, msg_len, plain, sizeof(plain), &plain_len);
        CHECK(rv == PIGEON_NOISE_OK, "transport decrypt msg_%zu: %d", i, rv);
        CHECK(field_equals(&v->payload[i], plain, plain_len), "transport payload msg_%zu", i);
    }
    return true;
}

static bool test_published_vectors(const char *path)
{
    vector *vectors = calloc(EXPECTED_VECTORS + 1, sizeof(*vectors));
    CHECK(vectors != NULL, "out of memory");
    int count = load_vectors(path, vectors, EXPECTED_VECTORS + 1);
    if (count != EXPECTED_VECTORS) {
        free(vectors);
        CHECK(false, "%s: expected %d vectors, parsed %d", path, EXPECTED_VECTORS, count);
    }
    int hashes = 0;
    bool ok = true;
    for (int i = 0; i < count && ok; i++) {
        replay_ctx ctx;
        memset(&ctx, 0, sizeof(ctx));
        ok = replay_vector(&vectors[i], &ctx);
        replay_ctx_free(&ctx);
        if (!ok) printf("    (vector %d, line %d)\n", i + 1, vectors[i].first_line);
        if (vectors[i].handshake_hash.present) hashes++;
    }
    free(vectors);
    if (!ok) return false;
    CHECK(hashes == EXPECTED_HASH_VECTORS, "expected %d vectors with a handshake hash, saw %d",
          EXPECTED_HASH_VECTORS, hashes);
    return true;
}

// --- Live handshakes with random keys ---

typedef struct {
    uint8_t init_priv[KEY_LEN];
    uint8_t init_pub[KEY_LEN];
    uint8_t resp_priv[KEY_LEN];
    uint8_t resp_pub[KEY_LEN];
    uint8_t psk[PIGEON_NOISE_PSK_LEN];
    pigeon_noise_handshake *initiator;
    pigeon_noise_handshake *responder;
    pigeon_noise_result *init_result;
    pigeon_noise_result *resp_result;
} live;

static const uint8_t k_prologue[] = "pigeon/v2sessionAbCdEfGhIjKlMnOpQrStUv";
#define PROLOGUE_LEN (sizeof(k_prologue) - 1)

static const uint8_t k_route[] = "\x04" "chat";
#define ROUTE_PAYLOAD_LEN (sizeof(k_route) - 1)

// Fresh keys, then both handshakes created (initiator aimed at the real
// responder static unless wrong_static is set).
static bool live_setup(live *l, bool wrong_static)
{
    memset(l, 0, sizeof(*l));
    randombytes_buf(l->init_priv, KEY_LEN);
    randombytes_buf(l->resp_priv, KEY_LEN);
    randombytes_buf(l->psk, sizeof(l->psk));
    CHECK(crypto_scalarmult_base(l->init_pub, l->init_priv) == 0, "init pub");
    CHECK(crypto_scalarmult_base(l->resp_pub, l->resp_priv) == 0, "resp pub");

    uint8_t target[KEY_LEN];
    memcpy(target, l->resp_pub, KEY_LEN);
    if (wrong_static) {
        uint8_t other_priv[KEY_LEN];
        randombytes_buf(other_priv, KEY_LEN);
        CHECK(crypto_scalarmult_base(target, other_priv) == 0, "other pub");
        sodium_memzero(other_priv, sizeof(other_priv));
    }
    CHECK(pigeon_noise_initiator_new(&l->initiator, l->init_priv, target,
                                     k_prologue, PROLOGUE_LEN) == PIGEON_NOISE_OK, "initiator_new");
    CHECK(pigeon_noise_responder_new(&l->responder, l->resp_priv,
                                     k_prologue, PROLOGUE_LEN) == PIGEON_NOISE_OK, "responder_new");
    return true;
}

static void live_free(live *l)
{
    pigeon_noise_handshake_free(l->initiator);
    pigeon_noise_handshake_free(l->responder);
    pigeon_noise_result_free(l->init_result);
    pigeon_noise_result_free(l->resp_result);
    sodium_memzero(l, sizeof(*l));
}

static bool live_message1(live *l, uint8_t *msg, size_t *msg_len)
{
    int rv = pigeon_noise_write_message1(l->initiator, k_route, ROUTE_PAYLOAD_LEN,
                                         msg, MSG_BUF_LEN, msg_len);
    CHECK(rv == PIGEON_NOISE_OK, "write_message1: %d", rv);
    CHECK(*msg_len == PIGEON_NOISE_MESSAGE1_OVERHEAD + ROUTE_PAYLOAD_LEN, "message 1 length");
    return true;
}

static bool live_message2(live *l, uint8_t *msg, size_t *msg_len)
{
    uint8_t plain[MSG_BUF_LEN];
    size_t plain_len = 0;
    int rv = pigeon_noise_read_message1(l->responder, msg, *msg_len, plain, sizeof(plain), &plain_len);
    CHECK(rv == PIGEON_NOISE_OK, "read_message1: %d", rv);
    rv = pigeon_noise_write_message2(l->responder, l->psk, NULL, 0, msg, MSG_BUF_LEN, msg_len);
    CHECK(rv == PIGEON_NOISE_OK, "write_message2: %d", rv);
    CHECK(*msg_len == PIGEON_NOISE_MESSAGE2_OVERHEAD, "message 2 length");
    return true;
}

static bool test_live_roundtrip(void)
{
    live l;
    bool ok = live_setup(&l, false);
    uint8_t msg[MSG_BUF_LEN];
    uint8_t plain[MSG_BUF_LEN];
    size_t msg_len = 0;
    size_t plain_len = 0;
    uint8_t init_h[PIGEON_NOISE_HASH_LEN];
    uint8_t resp_h[PIGEON_NOISE_HASH_LEN];
    uint8_t k[4][PIGEON_NOISE_CIPHER_KEY_LEN];

    ok = ok && pigeon_noise_write_message1(l.initiator, k_route, ROUTE_PAYLOAD_LEN,
                                           msg, sizeof(msg), &msg_len) == PIGEON_NOISE_OK;
    ok = ok && pigeon_noise_read_message1(l.responder, msg, msg_len, plain, sizeof(plain),
                                          &plain_len) == PIGEON_NOISE_OK;
    ok = ok && plain_len == ROUTE_PAYLOAD_LEN && memcmp(plain, k_route, plain_len) == 0;
    ok = ok && pigeon_noise_write_message2(l.responder, l.psk, NULL, 0, msg, sizeof(msg),
                                           &msg_len) == PIGEON_NOISE_OK;
    ok = ok && pigeon_noise_read_message2(l.initiator, l.psk, msg, msg_len, NULL, 0,
                                          &plain_len) == PIGEON_NOISE_OK;
    ok = ok && plain_len == 0;
    ok = ok && pigeon_noise_handshake_finish(l.initiator, &l.init_result) == PIGEON_NOISE_OK;
    ok = ok && pigeon_noise_handshake_finish(l.responder, &l.resp_result) == PIGEON_NOISE_OK;
    ok = ok && pigeon_noise_result_handshake_hash(l.init_result, init_h) == PIGEON_NOISE_OK;
    ok = ok && pigeon_noise_result_handshake_hash(l.resp_result, resp_h) == PIGEON_NOISE_OK;
    ok = ok && memcmp(init_h, resp_h, sizeof(init_h)) == 0;
    ok = ok && pigeon_noise_result_take_split_keys(l.init_result, k[0], k[1]) == PIGEON_NOISE_OK;
    ok = ok && pigeon_noise_result_take_split_keys(l.resp_result, k[2], k[3]) == PIGEON_NOISE_OK;
    // initiator send == responder recv, and the reverse; directions differ.
    ok = ok && memcmp(k[0], k[3], sizeof(k[0])) == 0 && memcmp(k[1], k[2], sizeof(k[1])) == 0;
    ok = ok && memcmp(k[0], k[1], sizeof(k[0])) != 0;
    sodium_memzero(k, sizeof(k));
    live_free(&l);
    CHECK(ok, "live handshake failed");
    return true;
}

// --- Negative tests: each must fail the handshake ---

// After a failed call the handshake is ended: secrets wiped, and the
// next step reports a state error.
static bool check_ended(pigeon_noise_handshake *hs)
{
    CHECK(pigeon_noise_test_secrets_wiped(hs), "secrets not wiped after failure");
    pigeon_noise_result *r = NULL;
    CHECK(pigeon_noise_handshake_finish(hs, &r) == PIGEON_NOISE_ERR_STATE, "finish after failure");
    CHECK(r == NULL, "result after failure");
    uint8_t rs[KEY_LEN];
    CHECK(pigeon_noise_remote_static(hs, rs) == PIGEON_NOISE_ERR_STATE, "remote_static after failure");
    return true;
}

static bool test_wrong_psk(void)
{
    live l;
    uint8_t msg[MSG_BUF_LEN];
    uint8_t plain[MSG_BUF_LEN];
    size_t msg_len = 0;
    size_t plain_len = 0;
    bool ok = live_setup(&l, false) && live_message1(&l, msg, &msg_len) && live_message2(&l, msg, &msg_len);
    uint8_t other_psk[PIGEON_NOISE_PSK_LEN];
    randombytes_buf(other_psk, sizeof(other_psk));
    int rv = ok ? pigeon_noise_read_message2(l.initiator, other_psk, msg, msg_len, plain,
                                             sizeof(plain), &plain_len)
                : PIGEON_NOISE_OK;
    ok = ok && rv == PIGEON_NOISE_ERR_DECRYPT && check_ended(l.initiator);
    live_free(&l);
    CHECK(ok, "wrong psk: read_message2 returned %d", rv);
    return true;
}

static bool test_wrong_responder_static(void)
{
    live l;
    uint8_t msg[MSG_BUF_LEN];
    uint8_t plain[MSG_BUF_LEN];
    size_t msg_len = 0;
    size_t plain_len = 0;
    bool ok = live_setup(&l, true) && live_message1(&l, msg, &msg_len);
    int rv = ok ? pigeon_noise_read_message1(l.responder, msg, msg_len, plain, sizeof(plain),
                                             &plain_len)
                : PIGEON_NOISE_OK;
    ok = ok && rv == PIGEON_NOISE_ERR_DECRYPT && check_ended(l.responder);
    live_free(&l);
    CHECK(ok, "wrong responder static: read_message1 returned %d", rv);
    return true;
}

static bool test_wrong_prologue(void)
{
    live l;
    uint8_t msg[MSG_BUF_LEN];
    uint8_t plain[MSG_BUF_LEN];
    size_t msg_len = 0;
    size_t plain_len = 0;
    bool ok = live_setup(&l, false) && live_message1(&l, msg, &msg_len);
    static const uint8_t pair_prologue[] = "pigeon/v2pairAbCdEfGhIjKlMnOpQrStUv";
    pigeon_noise_handshake_free(l.responder);
    l.responder = NULL;
    ok = ok && pigeon_noise_responder_new(&l.responder, l.resp_priv, pair_prologue,
                                          sizeof(pair_prologue) - 1) == PIGEON_NOISE_OK;
    int rv = ok ? pigeon_noise_read_message1(l.responder, msg, msg_len, plain, sizeof(plain),
                                             &plain_len)
                : PIGEON_NOISE_OK;
    ok = ok && rv == PIGEON_NOISE_ERR_DECRYPT;
    live_free(&l);
    CHECK(ok, "wrong prologue: read_message1 returned %d", rv);
    return true;
}

// Flips one bit at each of these offsets of message 1: ephemeral key,
// encrypted static, static tag, encrypted payload, final tag byte.
static bool test_tampered_message1(void)
{
    const size_t offsets[] = {0, 31, 32, 63, 64, 79, 80, 0 /* last byte, set below */};
    const size_t count = sizeof(offsets) / sizeof(offsets[0]);
    for (size_t i = 0; i < count; i++) {
        live l;
        uint8_t msg[MSG_BUF_LEN];
        uint8_t plain[MSG_BUF_LEN];
        size_t msg_len = 0;
        size_t plain_len = 0;
        bool ok = live_setup(&l, false) && live_message1(&l, msg, &msg_len);
        size_t at = (i == count - 1) ? msg_len - 1 : offsets[i];
        msg[at] ^= 0x01;
        int rv = ok ? pigeon_noise_read_message1(l.responder, msg, msg_len, plain, sizeof(plain),
                                                 &plain_len)
                    : PIGEON_NOISE_OK;
        ok = ok && rv == PIGEON_NOISE_ERR_DECRYPT && check_ended(l.responder);
        live_free(&l);
        CHECK(ok, "tampered message 1 at byte %zu: read_message1 returned %d", at, rv);
    }
    // Truncated by one byte.
    live l;
    uint8_t msg[MSG_BUF_LEN];
    uint8_t plain[MSG_BUF_LEN];
    size_t msg_len = 0;
    size_t plain_len = 0;
    bool ok = live_setup(&l, false) && live_message1(&l, msg, &msg_len);
    int rv = ok ? pigeon_noise_read_message1(l.responder, msg, msg_len - 1, plain, sizeof(plain),
                                             &plain_len)
                : PIGEON_NOISE_OK;
    ok = ok && rv == PIGEON_NOISE_ERR_DECRYPT;
    live_free(&l);
    CHECK(ok, "truncated message 1: read_message1 returned %d", rv);
    return true;
}

// Flips one bit of message 2 in the ephemeral key and in the tag.
static bool test_tampered_message2(void)
{
    const size_t offsets[] = {0, 31, 32, PIGEON_NOISE_MESSAGE2_OVERHEAD - 1};
    for (size_t i = 0; i < sizeof(offsets) / sizeof(offsets[0]); i++) {
        live l;
        uint8_t msg[MSG_BUF_LEN];
        uint8_t plain[MSG_BUF_LEN];
        size_t msg_len = 0;
        size_t plain_len = 0;
        bool ok = live_setup(&l, false) && live_message1(&l, msg, &msg_len) &&
                  live_message2(&l, msg, &msg_len);
        msg[offsets[i]] ^= 0x01;
        int rv = ok ? pigeon_noise_read_message2(l.initiator, l.psk, msg, msg_len, plain,
                                                 sizeof(plain), &plain_len)
                    : PIGEON_NOISE_OK;
        ok = ok && rv == PIGEON_NOISE_ERR_DECRYPT && check_ended(l.initiator);
        live_free(&l);
        CHECK(ok, "tampered message 2 at byte %zu: read_message2 returned %d", offsets[i], rv);
    }
    return true;
}

// Short messages are rejected before any DH.
static bool test_short_messages(void)
{
    live l;
    uint8_t msg[MSG_BUF_LEN] = {0};
    uint8_t plain[MSG_BUF_LEN];
    size_t plain_len = 0;
    bool ok = live_setup(&l, false);
    int rv1 = pigeon_noise_read_message1(l.responder, msg, PIGEON_NOISE_MESSAGE1_OVERHEAD - 1,
                                         plain, sizeof(plain), &plain_len);
    size_t msg_len = 0;
    ok = ok && live_message1(&l, msg, &msg_len);
    int rv2 = pigeon_noise_read_message2(l.initiator, l.psk, msg, PIGEON_NOISE_MESSAGE2_OVERHEAD - 1,
                                         plain, sizeof(plain), &plain_len);
    live_free(&l);
    CHECK(ok && rv1 == PIGEON_NOISE_ERR_LENGTH && rv2 == PIGEON_NOISE_ERR_LENGTH,
          "short messages: %d %d", rv1, rv2);
    return true;
}

// --- All-zero DH output ---

// Curve25519 points of small order. With a clamped scalar, X25519 of
// each is all zero.
static const uint8_t k_low_order_points[][KEY_LEN] = {
    {0}, // u = 0
    {1}, // u = 1
};
#define LOW_ORDER_POINT_COUNT (sizeof(k_low_order_points) / sizeof(k_low_order_points[0]))

static bool test_zero_dh_initiator_rs(void)
{
    for (size_t i = 0; i < LOW_ORDER_POINT_COUNT; i++) {
        uint8_t priv[KEY_LEN];
        randombytes_buf(priv, sizeof(priv));
        pigeon_noise_handshake *hs = NULL;
        CHECK(pigeon_noise_initiator_new(&hs, priv, k_low_order_points[i], NULL, 0) == PIGEON_NOISE_OK,
              "initiator_new");
        uint8_t msg[MSG_BUF_LEN];
        memset(msg, 0xaa, sizeof(msg));
        size_t msg_len = 0;
        int rv = pigeon_noise_write_message1(hs, NULL, 0, msg, sizeof(msg), &msg_len);
        bool wiped = pigeon_noise_test_secrets_wiped(hs);
        bool out_zeroed = sodium_is_zero(msg, PIGEON_NOISE_MESSAGE1_OVERHEAD);
        pigeon_noise_handshake_free(hs);
        sodium_memzero(priv, sizeof(priv));
        CHECK(rv == PIGEON_NOISE_ERR_DH, "low-order rs %zu: write_message1 returned %d", i, rv);
        CHECK(wiped, "secrets not wiped after DH failure");
        CHECK(out_zeroed, "partial message 1 left in the output");
    }
    return true;
}

static bool test_zero_dh_message1_ephemeral(void)
{
    for (size_t i = 0; i < LOW_ORDER_POINT_COUNT; i++) {
        live l;
        uint8_t msg[MSG_BUF_LEN];
        uint8_t plain[MSG_BUF_LEN];
        size_t msg_len = 0;
        size_t plain_len = 0;
        bool ok = live_setup(&l, false) && live_message1(&l, msg, &msg_len);
        memcpy(msg, k_low_order_points[i], KEY_LEN);
        int rv = ok ? pigeon_noise_read_message1(l.responder, msg, msg_len, plain, sizeof(plain),
                                                 &plain_len)
                    : PIGEON_NOISE_OK;
        ok = ok && rv == PIGEON_NOISE_ERR_DH && check_ended(l.responder);
        live_free(&l);
        CHECK(ok, "low-order e in message 1: read_message1 returned %d", rv);
    }
    return true;
}

static bool test_zero_dh_message2_ephemeral(void)
{
    for (size_t i = 0; i < LOW_ORDER_POINT_COUNT; i++) {
        live l;
        uint8_t msg[MSG_BUF_LEN];
        uint8_t plain[MSG_BUF_LEN];
        size_t msg_len = 0;
        size_t plain_len = 0;
        bool ok = live_setup(&l, false) && live_message1(&l, msg, &msg_len) &&
                  live_message2(&l, msg, &msg_len);
        memcpy(msg, k_low_order_points[i], KEY_LEN);
        int rv = ok ? pigeon_noise_read_message2(l.initiator, l.psk, msg, msg_len, plain,
                                                 sizeof(plain), &plain_len)
                    : PIGEON_NOISE_OK;
        ok = ok && rv == PIGEON_NOISE_ERR_DH && check_ended(l.initiator);
        live_free(&l);
        CHECK(ok, "low-order e in message 2: read_message2 returned %d", rv);
    }
    return true;
}

// --- CipherState nonce exhaustion ---

static bool test_nonce_exhaustion(void)
{
    uint8_t key[PIGEON_NOISE_CIPHER_KEY_LEN];
    randombytes_buf(key, sizeof(key));
    pigeon_noise_cipherstate tx, rx;
    pigeon_noise_cs_init(&tx, key);
    pigeon_noise_cs_init(&rx, key);
    sodium_memzero(key, sizeof(key));

    // The last usable nonce is 2^64-2.
    tx.n = UINT64_MAX - 1;
    rx.n = UINT64_MAX - 1;
    static const uint8_t p[] = "last";
    uint8_t c[sizeof(p) + PIGEON_NOISE_TAG_LEN];
    uint8_t back[sizeof(p)];
    size_t c_len = 0;
    size_t back_len = 0;
    int rv = pigeon_noise_cs_encrypt(&tx, NULL, 0, p, sizeof(p), c, sizeof(c), &c_len);
    CHECK(rv == PIGEON_NOISE_OK, "encrypt at n = 2^64-2: %d", rv);

    // A forged record does not advance the receive nonce.
    uint8_t forged[sizeof(c)];
    memcpy(forged, c, sizeof(c));
    forged[0] ^= 0x01;
    rv = pigeon_noise_cs_decrypt(&rx, NULL, 0, forged, c_len, back, sizeof(back), &back_len);
    CHECK(rv == PIGEON_NOISE_ERR_DECRYPT, "forged record: %d", rv);
    CHECK(rx.n == UINT64_MAX - 1, "nonce advanced on a failed decrypt");
    CHECK(sodium_is_zero(back, sizeof(back)), "output not wiped after a failed decrypt");

    rv = pigeon_noise_cs_decrypt(&rx, NULL, 0, c, c_len, back, sizeof(back), &back_len);
    CHECK(rv == PIGEON_NOISE_OK && back_len == sizeof(p) && memcmp(back, p, sizeof(p)) == 0,
          "decrypt at n = 2^64-2: %d", rv);

    CHECK(tx.n == UINT64_MAX && rx.n == UINT64_MAX, "nonces at 2^64-1");
    rv = pigeon_noise_cs_encrypt(&tx, NULL, 0, p, sizeof(p), c, sizeof(c), &c_len);
    CHECK(rv == PIGEON_NOISE_ERR_NONCE_EXHAUSTED, "encrypt at 2^64-1 returned %d", rv);
    rv = pigeon_noise_cs_decrypt(&rx, NULL, 0, c, c_len, back, sizeof(back), &back_len);
    CHECK(rv == PIGEON_NOISE_ERR_NONCE_EXHAUSTED, "decrypt at 2^64-1 returned %d", rv);
    CHECK(tx.n == UINT64_MAX && rx.n == UINT64_MAX, "nonce wrapped");
    pigeon_noise_cs_wipe(&tx);
    pigeon_noise_cs_wipe(&rx);
    return true;
}

// --- API misuse ---

static bool test_wrong_order(void)
{
    live l;
    CHECK(live_setup(&l, false), "setup");
    uint8_t msg[MSG_BUF_LEN];
    size_t msg_len = 0;
    uint8_t plain[MSG_BUF_LEN];
    size_t plain_len = 0;

    // A responder cannot write message 1 or message 2 first.
    int rv1 = pigeon_noise_write_message2(l.responder, l.psk, NULL, 0, msg, sizeof(msg), &msg_len);
    // An initiator cannot read message 1.
    int rv2 = pigeon_noise_read_message1(l.initiator, msg, PIGEON_NOISE_MESSAGE1_OVERHEAD,
                                         plain, sizeof(plain), &plain_len);
    bool ended = pigeon_noise_test_secrets_wiped(l.responder) && pigeon_noise_test_secrets_wiped(l.initiator);
    live_free(&l);
    CHECK(rv1 == PIGEON_NOISE_ERR_STATE && rv2 == PIGEON_NOISE_ERR_STATE, "wrong order: %d %d", rv1, rv2);
    CHECK(ended, "misused handshakes not wiped");

    // finish before message 2.
    CHECK(live_setup(&l, false) && live_message1(&l, msg, &msg_len), "setup");
    pigeon_noise_result *r = NULL;
    int rv3 = pigeon_noise_handshake_finish(l.initiator, &r);
    // The ephemeral cannot be replaced once this side has written its e.
    int rv4 = pigeon_noise_test_set_ephemeral(l.initiator, l.init_priv);
    live_free(&l);
    CHECK(rv3 == PIGEON_NOISE_ERR_STATE && r == NULL, "early finish: %d", rv3);
    CHECK(rv4 == PIGEON_NOISE_ERR_STATE, "late set_ephemeral: %d", rv4);
    return true;
}

static bool test_output_too_small(void)
{
    live l;
    CHECK(live_setup(&l, false), "setup");
    uint8_t msg[MSG_BUF_LEN];
    size_t msg_len = 0;
    int rv = pigeon_noise_write_message1(l.initiator, k_route, ROUTE_PAYLOAD_LEN, msg,
                                         PIGEON_NOISE_MESSAGE1_OVERHEAD + ROUTE_PAYLOAD_LEN - 1,
                                         &msg_len);
    bool wiped = pigeon_noise_test_secrets_wiped(l.initiator);
    live_free(&l);
    CHECK(rv == PIGEON_NOISE_ERR_LENGTH, "small output: %d", rv);
    CHECK(wiped, "not wiped after a length error");
    return true;
}

static bool test_null_arguments(void)
{
    uint8_t key[KEY_LEN] = {0};
    pigeon_noise_handshake *hs = NULL;
    CHECK(pigeon_noise_initiator_new(NULL, key, key, NULL, 0) == PIGEON_NOISE_ERR_ARGUMENT, "out");
    CHECK(pigeon_noise_initiator_new(&hs, NULL, key, NULL, 0) == PIGEON_NOISE_ERR_ARGUMENT, "priv");
    CHECK(pigeon_noise_initiator_new(&hs, key, NULL, NULL, 0) == PIGEON_NOISE_ERR_ARGUMENT, "rs");
    CHECK(pigeon_noise_responder_new(&hs, key, NULL, 1) == PIGEON_NOISE_ERR_ARGUMENT, "prologue");
    CHECK(hs == NULL, "handshake created on bad arguments");
    pigeon_noise_handshake_free(NULL);
    pigeon_noise_result_free(NULL);
    return true;
}

int main(int argc, char **argv)
{
    const char *path = argc > 1 ? argv[1] : DEFAULT_VECTOR_PATH;
    if (sodium_init() < 0) {
        fprintf(stderr, "sodium_init failed\n");
        return 1;
    }

    printf("pigeon Noise_IKpsk2_25519_ChaChaPoly_SHA256 tests\n\n");

    TEST("published vectors (cacophony + flynn/noise)");
    if (test_published_vectors(path)) PASS();

    run("live handshake with random keys", test_live_roundtrip);
    run("wrong psk fails message 2", test_wrong_psk);
    run("wrong responder static fails message 1", test_wrong_responder_static);
    run("wrong prologue fails message 1", test_wrong_prologue);
    run("tampered message 1 fails", test_tampered_message1);
    run("tampered message 2 fails", test_tampered_message2);
    run("short messages rejected", test_short_messages);
    run("all-zero DH: low-order responder static", test_zero_dh_initiator_rs);
    run("all-zero DH: low-order ephemeral in message 1", test_zero_dh_message1_ephemeral);
    run("all-zero DH: low-order ephemeral in message 2", test_zero_dh_message2_ephemeral);
    run("nonce exhaustion", test_nonce_exhaustion);
    run("calls out of order end the handshake", test_wrong_order);
    run("output buffer too small", test_output_too_small);
    run("NULL arguments", test_null_arguments);

    printf("\n%d/%d tests passed\n", tests_passed, tests_run);
    return tests_passed == tests_run ? 0 : 1;
}
