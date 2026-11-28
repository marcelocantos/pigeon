// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Internal interface of the Noise handshake (noise.c). Not installed and
// not part of dist/pigeon.h: the amalgamation inlines it into
// dist/pigeon.c. Its callers are the record layer (🎯T73.3) and
// c/test/test_noise.c.
//
// It names the handshake types by struct tag only, so it can be
// included after either c/include/pigeon/noise.h or dist/pigeon.h.

#ifndef PIGEON_NOISE_INTERNAL_H
#define PIGEON_NOISE_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct pigeon_noise_handshake;
struct pigeon_noise_result;

#define PIGEON_NOISE_CIPHER_KEY_LEN 32

// A Noise CipherState (Noise section 5.1) with a key always set: this
// pattern has no plaintext case.
typedef struct {
    uint8_t k[PIGEON_NOISE_CIPHER_KEY_LEN];
    uint64_t n;
} pigeon_noise_cipherstate;

void pigeon_noise_cs_init(pigeon_noise_cipherstate *cs,
                          const uint8_t key[PIGEON_NOISE_CIPHER_KEY_LEN]);

// EncryptWithAd: out = ciphertext || tag, out_len = p_len + 16.
// Fails with PIGEON_NOISE_ERR_NONCE_EXHAUSTED once n reaches 2^64-1.
int pigeon_noise_cs_encrypt(pigeon_noise_cipherstate *cs,
                            const uint8_t *ad, size_t ad_len,
                            const uint8_t *p, size_t p_len,
                            uint8_t *out, size_t out_cap, size_t *out_len);

// DecryptWithAd: n advances only when the tag verifies. On failure out
// is zeroed.
int pigeon_noise_cs_decrypt(pigeon_noise_cipherstate *cs,
                            const uint8_t *ad, size_t ad_len,
                            const uint8_t *c, size_t c_len,
                            uint8_t *out, size_t out_cap, size_t *out_len);

void pigeon_noise_cs_wipe(pigeon_noise_cipherstate *cs);

// Moves the two Split() keys out of a result, oriented for this side
// (protocol-v2 section 6.8: the initiator sends with k1, the responder
// with k2). The copies in the result are wiped; a second call fails
// with PIGEON_NOISE_ERR_STATE.
int pigeon_noise_result_take_split_keys(struct pigeon_noise_result *r,
                                        uint8_t send_key[PIGEON_NOISE_CIPHER_KEY_LEN],
                                        uint8_t recv_key[PIGEON_NOISE_CIPHER_KEY_LEN]);

// The role of the side that produced this result: true for the Noise
// initiator. The record layer takes the session role from here, so a
// caller cannot pair a result with the wrong role.
int pigeon_noise_result_is_initiator(const struct pigeon_noise_result *r, bool *out);

#if defined(PIGEON_NOISE_TEST_HOOKS)
// TEST ONLY. Fixes the ephemeral private key the handshake will use, so
// a test can reproduce published vectors. Must be called before this
// side writes its message.
int pigeon_noise_test_set_ephemeral(struct pigeon_noise_handshake *hs,
                                    const uint8_t private_key[PIGEON_NOISE_CIPHER_KEY_LEN]);

// TEST ONLY. True when every secret field of the handshake is zero.
bool pigeon_noise_test_secrets_wiped(const struct pigeon_noise_handshake *hs);
#endif

#endif // PIGEON_NOISE_INTERNAL_H
