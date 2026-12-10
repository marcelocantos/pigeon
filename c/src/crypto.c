// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#include "pigeon/pigeon.h"
#include <string.h>

// Key pairs, randomness, wiping, instance IDs and the relay ownership
// proof (🎯T73.10), on libsodium. The handshake is noise.c and the record
// layer record.c; v1's AES-256-GCM channel and raw-key session-key
// derivation are gone (🎯T73.12).

#if defined(PIGEON_CRYPTO_LIBSODIUM)
#include <sodium.h>

int pigeon_generate_keypair(pigeon_keypair *kp)
{
    if (!kp) return -1;
    if (sodium_init() < 0) return -1;
    randombytes_buf(kp->private_key, sizeof(kp->private_key));
    if (crypto_scalarmult_base(kp->public_key, kp->private_key) != 0) {
        sodium_memzero(kp, sizeof(*kp));
        return -1;
    }
    return 0;
}

int pigeon_keypair_from_private(pigeon_keypair *kp, const uint8_t *private_key)
{
    if (!kp || !private_key) return -1;
    if (sodium_init() < 0) return -1;
    memcpy(kp->private_key, private_key, sizeof(kp->private_key));
    if (crypto_scalarmult_base(kp->public_key, kp->private_key) != 0) {
        sodium_memzero(kp, sizeof(*kp));
        return -1;
    }
    return 0;
}

void pigeon_secure_zero(void *buf, size_t n)
{
    if (buf) sodium_memzero(buf, n);
}

void pigeon_random_bytes(uint8_t *buf, size_t n)
{
    if (!buf || n == 0) return;
    // sodium_init is idempotent; randombytes_buf also initialises itself.
    (void)sodium_init();
    randombytes_buf(buf, n);
}

// HKDF output and PRK size: one SHA-256 block.
#define HKDF_SHA256_LEN crypto_auth_hmacsha256_BYTES

// HKDF-SHA256 with an empty salt and one 32-byte output block (all this
// file needs). libsodium has no HKDF in this release, so it is built from
// HMAC-SHA256. Every intermediate is wiped.
static int hkdf_sha256(const uint8_t *ikm, size_t ikm_len,
                       const uint8_t *info, size_t info_len,
                       uint8_t *out, size_t out_len)
{
    if (!ikm || !out || out_len != HKDF_SHA256_LEN || (info_len > 0 && !info)) return -1;

    static const uint8_t salt[HKDF_SHA256_LEN] = {0};
    static const uint8_t block1 = 0x01;
    uint8_t prk[HKDF_SHA256_LEN];
    crypto_auth_hmacsha256_state st;

    // Extract: PRK = HMAC-SHA256(salt = 0^32, IKM)
    crypto_auth_hmacsha256_init(&st, salt, sizeof(salt));
    crypto_auth_hmacsha256_update(&st, ikm, ikm_len);
    crypto_auth_hmacsha256_final(&st, prk);

    // Expand: OKM = HMAC-SHA256(PRK, info || 0x01)
    crypto_auth_hmacsha256_init(&st, prk, sizeof(prk));
    if (info_len > 0) crypto_auth_hmacsha256_update(&st, info, info_len);
    crypto_auth_hmacsha256_update(&st, &block1, 1);
    crypto_auth_hmacsha256_final(&st, out);

    sodium_memzero(prk, sizeof(prk));
    sodium_memzero(&st, sizeof(st));
    return 0;
}

// Relay ownership proof (🎯T73.10). Keep in lockstep with relayauth.go.
static const uint8_t k_relay_auth_info[] = "pigeon/v2/relay-auth";

// Leading SHA-256 bytes that form an instance ID.
#define INSTANCE_ID_HASH_BYTES 16

// Maximum bytes of a uvarint encoding a size_t.
#define UVARINT_MAX_LEN 10

int pigeon_instance_id_from_public_key(const uint8_t *public_key,
                                       char *out, size_t out_cap)
{
    if (!public_key || !out || out_cap <= PIGEON_INSTANCE_ID_LEN) return -1;
    uint8_t sum[crypto_hash_sha256_BYTES];
    crypto_hash_sha256(sum, public_key, 32);
    sodium_bin2base64(out, out_cap, sum, INSTANCE_ID_HASH_BYTES,
                      sodium_base64_VARIANT_URLSAFE_NO_PADDING);
    return 0;
}

int pigeon_relay_auth_proof(const pigeon_keypair *identity,
                            uint8_t role,
                            const char *instance_id, size_t instance_id_len,
                            const uint8_t *challenge,
                            const uint8_t *binding,
                            uint8_t *out_proof)
{
    if (!identity || !instance_id || !challenge || !binding || !out_proof) return -1;
    if (role != PIGEON_RELAY_AUTH_ROLE_REGISTER &&
        role != PIGEON_RELAY_AUTH_ROLE_LISTEN) return -1;

    // key = HKDF(X25519(s, R), info). crypto_scalarmult fails on an
    // all-zero result (low-order R).
    uint8_t shared[32];
    if (crypto_scalarmult(shared, identity->private_key, challenge) != 0) {
        sodium_memzero(shared, sizeof(shared));
        return -1;
    }
    uint8_t key[32];
    int rv = hkdf_sha256(shared, sizeof(shared),
                         k_relay_auth_info, sizeof(k_relay_auth_info) - 1,
                         key, sizeof(key));
    sodium_memzero(shared, sizeof(shared));
    if (rv != 0) {
        sodium_memzero(key, sizeof(key));
        return -1;
    }

    uint8_t varint[UVARINT_MAX_LEN];
    size_t varint_len = 0;
    size_t n = instance_id_len;
    while (n >= 0x80) {
        varint[varint_len++] = (uint8_t)(n | 0x80);
        n >>= 7;
    }
    varint[varint_len++] = (uint8_t)n;

    // tag = HMAC(key, role || uvarint(len(id)) || id || R || S || E)
    crypto_auth_hmacsha256_state st;
    crypto_auth_hmacsha256_init(&st, key, sizeof(key));
    crypto_auth_hmacsha256_update(&st, &role, 1);
    crypto_auth_hmacsha256_update(&st, varint, varint_len);
    crypto_auth_hmacsha256_update(&st, (const uint8_t *)instance_id, instance_id_len);
    crypto_auth_hmacsha256_update(&st, challenge, PIGEON_RELAY_AUTH_CHALLENGE_LEN);
    crypto_auth_hmacsha256_update(&st, identity->public_key, 32);
    crypto_auth_hmacsha256_update(&st, binding, PIGEON_RELAY_AUTH_BINDING_LEN);
    memcpy(out_proof, identity->public_key, 32);
    crypto_auth_hmacsha256_final(&st, out_proof + 32);
    sodium_memzero(key, sizeof(key));
    sodium_memzero(&st, sizeof(st));
    return 0;
}

#else
#error "Define PIGEON_CRYPTO_LIBSODIUM or PIGEON_CRYPTO_OPENSSL to select a crypto backend"
#endif
