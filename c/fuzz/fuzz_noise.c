// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Noise_IKpsk2 message processing (docs/protocol-v2.md section 6) with
// fixed keys, as the responder reading message 1 and as the initiator
// reading message 2.
//
// Input: [mode u8][payload capacity u8][message]. Mode bit 0 picks the
// side (0 = responder reads message 1, 1 = initiator reads message 2
// after writing its own message 1). The capacity byte bounds the
// payload buffer, so too-small buffers are exercised too.
//
// Built with the fuzzing-only identity cipher (fuzz_common.h), so a
// mutated message gets past the tag checks into payload handling, the
// remote-static bookkeeping, Split() and the handshake hash.

#include "fuzz_common.h"

#include "pigeon/noise.h"
#include "noise_internal.h"

#define FUZZ_SEED_INITIATOR 0x10
#define FUZZ_SEED_RESPONDER 0x40
#define FUZZ_SEED_EPHEMERAL 0x70

static pigeon_keypair g_initiator, g_responder;
static uint8_t g_ephemeral[32];
static uint8_t g_psk[PIGEON_NOISE_PSK_LEN];
static const uint8_t k_prologue[] = "pigeon/v2sessionAAAAAAAAAAAAAAAAAAAAAA";

int LLVMFuzzerInitialize(int *argc, char ***argv)
{
    (void)argc; (void)argv;
    if (sodium_init() < 0) abort();
    fuzz_keypair(&g_initiator, FUZZ_SEED_INITIATOR);
    fuzz_keypair(&g_responder, FUZZ_SEED_RESPONDER);
    for (size_t i = 0; i < sizeof(g_ephemeral); i++) g_ephemeral[i] = (uint8_t)(FUZZ_SEED_EPHEMERAL + i);
    memset(g_psk, 0x33, sizeof(g_psk));
    return 0;
}

// Finish a completed handshake and check its result.
static void finish(pigeon_noise_handshake *hs, bool initiator)
{
    pigeon_noise_result *r = NULL;
    int rv = pigeon_noise_handshake_finish(hs, &r);
    FUZZ_ASSERT(rv == PIGEON_NOISE_OK && r != NULL);
    uint8_t h[PIGEON_NOISE_HASH_LEN], rs[PIGEON_NOISE_KEY_LEN];
    uint8_t k1[PIGEON_NOISE_CIPHER_KEY_LEN], k2[PIGEON_NOISE_CIPHER_KEY_LEN];
    bool ini = !initiator;
    FUZZ_ASSERT(pigeon_noise_result_handshake_hash(r, h) == PIGEON_NOISE_OK);
    FUZZ_ASSERT(pigeon_noise_result_remote_static(r, rs) == PIGEON_NOISE_OK);
    FUZZ_ASSERT(pigeon_noise_result_is_initiator(r, &ini) == PIGEON_NOISE_OK && ini == initiator);
    FUZZ_ASSERT(pigeon_noise_result_take_split_keys(r, k1, k2) == PIGEON_NOISE_OK);
    FUZZ_ASSERT(pigeon_noise_result_take_split_keys(r, k1, k2) == PIGEON_NOISE_ERR_STATE);
    pigeon_noise_result_free(r);
    // A finished handshake refuses further use.
    FUZZ_ASSERT(pigeon_noise_handshake_finish(hs, &r) == PIGEON_NOISE_ERR_STATE && r == NULL);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    fuzz_cursor c = {data, size, 0};
    uint8_t mode = fc_u8(&c);
    size_t cap = fc_u8(&c);
    size_t msg_len = 0;
    const uint8_t *msg = fc_take(&c, fc_left(&c), &msg_len);
    // A heap copy, so ASan sees reads past the message's end.
    uint8_t *m = (uint8_t *)malloc(msg_len > 0 ? msg_len : 1);
    uint8_t *payload = (uint8_t *)malloc(cap > 0 ? cap : 1);
    if (!m || !payload) abort();
    if (msg_len > 0) memcpy(m, msg, msg_len);

    pigeon_noise_handshake *hs = NULL;
    size_t plen = 0;
    if ((mode & 1) == 0) {
        if (pigeon_noise_responder_new(&hs, g_responder.private_key, k_prologue,
                                       sizeof(k_prologue) - 1) != PIGEON_NOISE_OK) {
            abort();
        }
        int rv = pigeon_noise_read_message1(hs, m, msg_len, cap > 0 ? payload : NULL, cap, &plen);
        if (rv == PIGEON_NOISE_OK) {
            FUZZ_ASSERT(plen == msg_len - PIGEON_NOISE_MESSAGE1_OVERHEAD && plen <= cap);
            uint8_t rs[32];
            FUZZ_ASSERT(pigeon_noise_remote_static(hs, rs) == PIGEON_NOISE_OK);
            FUZZ_ASSERT(pigeon_noise_test_set_ephemeral(hs, g_ephemeral) == PIGEON_NOISE_OK);
            uint8_t out[PIGEON_NOISE_MESSAGE2_OVERHEAD + 32];
            size_t n = 0;
            rv = pigeon_noise_write_message2(hs, g_psk, payload, plen < 32 ? plen : 32,
                                             out, sizeof(out), &n);
            if (rv == PIGEON_NOISE_OK) finish(hs, false);
        } else {
            // A failed read ends the handshake for good.
            FUZZ_ASSERT(pigeon_noise_test_secrets_wiped(hs));
            FUZZ_ASSERT(pigeon_noise_read_message1(hs, m, msg_len, payload, cap, &plen) ==
                        PIGEON_NOISE_ERR_STATE);
        }
    } else {
        if (pigeon_noise_initiator_new(&hs, g_initiator.private_key, g_responder.public_key,
                                       k_prologue, sizeof(k_prologue) - 1) != PIGEON_NOISE_OK ||
            pigeon_noise_test_set_ephemeral(hs, g_ephemeral) != PIGEON_NOISE_OK) {
            abort();
        }
        uint8_t m1[PIGEON_NOISE_MESSAGE1_OVERHEAD + 8];
        size_t n = 0;
        if (pigeon_noise_write_message1(hs, (const uint8_t *)"route", 5, m1, sizeof(m1), &n) !=
            PIGEON_NOISE_OK) {
            abort();
        }
        int rv = pigeon_noise_read_message2(hs, g_psk, m, msg_len, cap > 0 ? payload : NULL, cap, &plen);
        if (rv == PIGEON_NOISE_OK) {
            FUZZ_ASSERT(plen == msg_len - PIGEON_NOISE_MESSAGE2_OVERHEAD && plen <= cap);
            finish(hs, true);
        } else {
            FUZZ_ASSERT(pigeon_noise_test_secrets_wiped(hs));
        }
    }
    pigeon_noise_handshake_free(hs);
    free(m);
    free(payload);
    return 0;
}
