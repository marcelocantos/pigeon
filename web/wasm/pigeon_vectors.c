// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// TEST ONLY: replays the published Noise_IKpsk2 vectors
// (c/test/noise_vectors.txt) through the C core compiled to WebAssembly
// (🎯T73.9). Built as web/src/wasm/pigeon_vectors.wasm with
// PIGEON_NOISE_TEST_HOOKS, which fixes the ephemeral keys; the shipped
// pigeon_core.wasm never defines it. web/src/vectors.test.ts drives it.
//
// Every step runs in noise.c. This file only holds both handshake
// sides and their transport CipherStates between calls.

#define PIGEON_NOISE_TEST_HOOKS 1
#include "pigeon.c"

#include <emscripten/emscripten.h>

#define PV_EXPORT EMSCRIPTEN_KEEPALIVE
#define PV_KEY 32
#define PV_MSG_CAP 65535

typedef struct {
    pigeon_noise_handshake  *init;
    pigeon_noise_handshake  *resp;
    pigeon_noise_result     *init_result;
    pigeon_noise_result     *resp_result;
    pigeon_noise_cipherstate init_send, init_recv, resp_send, resp_recv;
    uint8_t                  init_pub[PV_KEY];
    uint8_t                  resp_pub[PV_KEY];
} pv_vec;

PV_EXPORT void pv_free(pv_vec *v)
{
    if (!v) return;
    pigeon_noise_handshake_free(v->init);
    pigeon_noise_handshake_free(v->resp);
    pigeon_noise_result_free(v->init_result);
    pigeon_noise_result_free(v->resp_result);
    sodium_memzero(v, sizeof(*v));
    free(v);
}

PV_EXPORT pv_vec *pv_new(const uint8_t *init_static, const uint8_t *resp_static,
                         const uint8_t *init_eph, const uint8_t *resp_eph,
                         const uint8_t *prologue, size_t prologue_len)
{
    if (sodium_init() < 0) return NULL;
    pv_vec *v = (pv_vec *)calloc(1, sizeof(*v));
    if (!v) return NULL;
    if (crypto_scalarmult_base(v->init_pub, init_static) != 0 ||
        crypto_scalarmult_base(v->resp_pub, resp_static) != 0 ||
        pigeon_noise_initiator_new(&v->init, init_static, v->resp_pub, prologue, prologue_len) !=
            PIGEON_NOISE_OK ||
        pigeon_noise_responder_new(&v->resp, resp_static, prologue, prologue_len) != PIGEON_NOISE_OK ||
        pigeon_noise_test_set_ephemeral(v->init, init_eph) != PIGEON_NOISE_OK ||
        pigeon_noise_test_set_ephemeral(v->resp, resp_eph) != PIGEON_NOISE_OK) {
        pv_free(v);
        return NULL;
    }
    return v;
}

// The responder's public key (for checking init_remote_static).
PV_EXPORT const uint8_t *pv_resp_public(const pv_vec *v) { return v ? v->resp_pub : NULL; }

// Message 1: the initiator writes it into out; the responder reads it
// back, and its payload and the initiator static it saw must match.
// Returns the message length, or a negative step number on failure.
PV_EXPORT int pv_message1(pv_vec *v, const uint8_t *payload, size_t payload_len,
                          uint8_t *out, size_t cap)
{
    size_t n = 0;
    if (pigeon_noise_write_message1(v->init, payload, payload_len, out, cap, &n) != PIGEON_NOISE_OK) return -1;
    uint8_t *plain = (uint8_t *)malloc(PV_MSG_CAP);
    if (!plain) return -2;
    size_t plain_len = 0;
    int rv = (int)n;
    uint8_t seen[PV_KEY];
    if (pigeon_noise_read_message1(v->resp, out, n, plain, PV_MSG_CAP, &plain_len) != PIGEON_NOISE_OK) {
        rv = -3;
    } else if (plain_len != payload_len || (payload_len && memcmp(plain, payload, payload_len) != 0)) {
        rv = -4;
    } else if (pigeon_noise_remote_static(v->resp, seen) != PIGEON_NOISE_OK ||
               memcmp(seen, v->init_pub, PV_KEY) != 0) {
        rv = -5;
    }
    free(plain);
    return rv;
}

// Message 2, the same way round.
PV_EXPORT int pv_message2(pv_vec *v, const uint8_t *psk, const uint8_t *payload, size_t payload_len,
                          uint8_t *out, size_t cap)
{
    size_t n = 0;
    if (pigeon_noise_write_message2(v->resp, psk, payload, payload_len, out, cap, &n) != PIGEON_NOISE_OK) {
        return -1;
    }
    uint8_t *plain = (uint8_t *)malloc(PV_MSG_CAP);
    if (!plain) return -2;
    size_t plain_len = 0;
    int rv = (int)n;
    if (pigeon_noise_read_message2(v->init, psk, out, n, plain, PV_MSG_CAP, &plain_len) != PIGEON_NOISE_OK) {
        rv = -3;
    } else if (plain_len != payload_len || (payload_len && memcmp(plain, payload, payload_len) != 0)) {
        rv = -4;
    }
    free(plain);
    return rv;
}

// Split() on both sides. Writes the initiator's handshake hash into
// hash_out (it must equal the responder's) and keys both sides'
// transport CipherStates. Returns 0 or a negative step number.
PV_EXPORT int pv_finish(pv_vec *v, uint8_t *hash_out)
{
    uint8_t resp_h[PIGEON_NOISE_HASH_LEN];
    uint8_t seen[PV_KEY];
    uint8_t send_key[PV_KEY], recv_key[PV_KEY];
    if (pigeon_noise_handshake_finish(v->init, &v->init_result) != PIGEON_NOISE_OK) return -1;
    if (pigeon_noise_handshake_finish(v->resp, &v->resp_result) != PIGEON_NOISE_OK) return -2;
    if (pigeon_noise_result_handshake_hash(v->init_result, hash_out) != PIGEON_NOISE_OK ||
        pigeon_noise_result_handshake_hash(v->resp_result, resp_h) != PIGEON_NOISE_OK ||
        memcmp(hash_out, resp_h, sizeof(resp_h)) != 0) {
        return -3;
    }
    if (pigeon_noise_result_remote_static(v->init_result, seen) != PIGEON_NOISE_OK ||
        memcmp(seen, v->resp_pub, PV_KEY) != 0 ||
        pigeon_noise_result_remote_static(v->resp_result, seen) != PIGEON_NOISE_OK ||
        memcmp(seen, v->init_pub, PV_KEY) != 0) {
        return -4;
    }
    if (pigeon_noise_result_take_split_keys(v->init_result, send_key, recv_key) != PIGEON_NOISE_OK) return -5;
    pigeon_noise_cs_init(&v->init_send, send_key);
    pigeon_noise_cs_init(&v->init_recv, recv_key);
    if (pigeon_noise_result_take_split_keys(v->resp_result, send_key, recv_key) != PIGEON_NOISE_OK) return -6;
    pigeon_noise_cs_init(&v->resp_send, send_key);
    pigeon_noise_cs_init(&v->resp_recv, recv_key);
    sodium_memzero(send_key, sizeof(send_key));
    sodium_memzero(recv_key, sizeof(recv_key));
    return 0;
}

// One transport message (empty AD): encrypt on the sender into out,
// decrypt on the receiver and compare. Returns the ciphertext length or
// a negative step number.
PV_EXPORT int pv_transport(pv_vec *v, int from_initiator, const uint8_t *payload, size_t payload_len,
                           uint8_t *out, size_t cap)
{
    pigeon_noise_cipherstate *tx = from_initiator ? &v->init_send : &v->resp_send;
    pigeon_noise_cipherstate *rx = from_initiator ? &v->resp_recv : &v->init_recv;
    size_t n = 0;
    if (pigeon_noise_cs_encrypt(tx, NULL, 0, payload, payload_len, out, cap, &n) != PIGEON_NOISE_OK) return -1;
    uint8_t *plain = (uint8_t *)malloc(PV_MSG_CAP);
    if (!plain) return -2;
    size_t plain_len = 0;
    int rv = (int)n;
    if (pigeon_noise_cs_decrypt(rx, NULL, 0, out, n, plain, PV_MSG_CAP, &plain_len) != PIGEON_NOISE_OK) {
        rv = -3;
    } else if (plain_len != payload_len || (payload_len && memcmp(plain, payload, payload_len) != 0)) {
        rv = -4;
    }
    free(plain);
    return rv;
}
