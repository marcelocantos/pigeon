// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Noise_IKpsk2_25519_ChaChaPoly_SHA256 on libsodium: the CipherState,
// SymmetricState and HandshakeState of the Noise Protocol Framework
// (revision 34, sections 5.1-5.3) for exactly this one pattern, as
// instantiated in docs/protocol-v2.md section 6.
//
//   IKpsk2:
//     <- s
//     ...
//     -> e, es, s, ss
//     <- e, ee, se, psk
//
// Every secret (static and ephemeral private keys, DH outputs, ck, the
// cipher key, HKDF intermediates, the psk copy inside libsodium state)
// is wiped with sodium_memzero when it is no longer needed and on every
// error path.

#include "pigeon/noise.h"
#include "noise_internal.h"

#include <sodium.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

static const char k_noise_protocol_name[] = "Noise_IKpsk2_25519_ChaChaPoly_SHA256";
#define NOISE_PROTOCOL_NAME_LEN (sizeof(k_noise_protocol_name) - 1)

#define NOISE_HASHLEN crypto_hash_sha256_BYTES
#define NOISE_DHLEN crypto_scalarmult_BYTES
#define NOISE_NONCE_LEN crypto_aead_chacha20poly1305_ietf_NPUBBYTES

// The 96-bit ChaChaPoly nonce is 0^4 || LE64(n) (Noise section 12.3).
#define NOISE_NONCE_COUNTER_OFFSET 4

// Noise reserves n = 2^64-1 (section 5.1): reaching it is exhaustion.
#define NOISE_NONCE_MAX UINT64_MAX

// HKDF output block counters (Noise section 4.3).
#define NOISE_HKDF_BLOCK1 0x01
#define NOISE_HKDF_BLOCK2 0x02
#define NOISE_HKDF_BLOCK3 0x03

// An encrypted static key: the key plus its tag.
#define NOISE_ENCRYPTED_KEY_LEN (PIGEON_NOISE_KEY_LEN + PIGEON_NOISE_TAG_LEN)

// Message 1 layout (protocol-v2 section 6.5).
#define NOISE_MSG1_STATIC_OFFSET PIGEON_NOISE_KEY_LEN
#define NOISE_MSG1_PAYLOAD_OFFSET (NOISE_MSG1_STATIC_OFFSET + NOISE_ENCRYPTED_KEY_LEN)

// Message 2 layout (protocol-v2 section 6.6).
#define NOISE_MSG2_PAYLOAD_OFFSET PIGEON_NOISE_KEY_LEN

_Static_assert(NOISE_HASHLEN == PIGEON_NOISE_HASH_LEN, "SHA-256 output is HASHLEN");
_Static_assert(NOISE_DHLEN == PIGEON_NOISE_KEY_LEN, "X25519 output is DHLEN");
_Static_assert(crypto_scalarmult_SCALARBYTES == PIGEON_NOISE_KEY_LEN, "X25519 private key size");
_Static_assert(crypto_aead_chacha20poly1305_ietf_KEYBYTES == PIGEON_NOISE_CIPHER_KEY_LEN,
               "ChaChaPoly key size");
_Static_assert(PIGEON_NOISE_CIPHER_KEY_LEN == NOISE_HASHLEN, "HKDF outputs are cipher keys");
_Static_assert(crypto_aead_chacha20poly1305_ietf_ABYTES == PIGEON_NOISE_TAG_LEN, "Poly1305 tag size");
_Static_assert(PIGEON_NOISE_PSK_LEN == NOISE_HASHLEN, "psk is 32 bytes");
_Static_assert(NOISE_NONCE_COUNTER_OFFSET + sizeof(uint64_t) == NOISE_NONCE_LEN, "nonce layout");
// Longer than HASHLEN, so InitializeSymmetric hashes it (section 5.2).
_Static_assert(sizeof(k_noise_protocol_name) - 1 > NOISE_HASHLEN, "protocol name is hashed");

// A non-NULL stand-in for zero-length buffers handed to libsodium.
static const uint8_t k_noise_empty[1] = {0};

static const uint8_t *noise_nonnull(const uint8_t *p, size_t len)
{
    return len > 0 ? p : k_noise_empty;
}

// --- AEAD ---
//
// PIGEON_FUZZ_UNSAFE_ACCEPT_ANY_TAG (FUZZING ONLY): an identity cipher
// that accepts any tag, so a fuzzer reaches the payload parsers behind
// authentication (see record.c, which documents and guards the flag).
#if defined(PIGEON_FUZZ_UNSAFE_ACCEPT_ANY_TAG) && !defined(FUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION)
#error "PIGEON_FUZZ_UNSAFE_ACCEPT_ANY_TAG disables authentication; fuzzing builds only"
#endif

static void noise_aead_encrypt(uint8_t *c, unsigned long long *c_len,
                               const uint8_t *m, size_t m_len,
                               const uint8_t *ad, size_t ad_len,
                               const uint8_t *nonce, const uint8_t *key)
{
#if defined(PIGEON_FUZZ_UNSAFE_ACCEPT_ANY_TAG)
    (void)ad; (void)ad_len; (void)nonce; (void)key;
    if (m_len > 0) memmove(c, m, m_len);
    memset(c + m_len, 0, PIGEON_NOISE_TAG_LEN);
    *c_len = (unsigned long long)m_len + PIGEON_NOISE_TAG_LEN;
#else
    crypto_aead_chacha20poly1305_ietf_encrypt(c, c_len, m, m_len, ad, ad_len, NULL, nonce, key);
#endif
}

static int noise_aead_decrypt(uint8_t *m, unsigned long long *m_len,
                              const uint8_t *c, size_t c_len,
                              const uint8_t *ad, size_t ad_len,
                              const uint8_t *nonce, const uint8_t *key)
{
#if defined(PIGEON_FUZZ_UNSAFE_ACCEPT_ANY_TAG)
    (void)ad; (void)ad_len; (void)nonce; (void)key;
    if (c_len < PIGEON_NOISE_TAG_LEN) return -1;
    size_t n = c_len - PIGEON_NOISE_TAG_LEN;
    if (n > 0) memmove(m, c, n);
    *m_len = n;
    return 0;
#else
    return crypto_aead_chacha20poly1305_ietf_decrypt(m, m_len, NULL, c, c_len, ad, ad_len, nonce, key);
#endif
}

// --- CipherState (Noise section 5.1) ---

static void noise_nonce(uint8_t nonce[NOISE_NONCE_LEN], uint64_t n)
{
    memset(nonce, 0, NOISE_NONCE_LEN);
    for (size_t i = 0; i < sizeof(n); i++) {
        nonce[NOISE_NONCE_COUNTER_OFFSET + i] = (uint8_t)(n >> (8 * i));
    }
}

void pigeon_noise_cs_init(pigeon_noise_cipherstate *cs,
                          const uint8_t key[PIGEON_NOISE_CIPHER_KEY_LEN])
{
    memcpy(cs->k, key, PIGEON_NOISE_CIPHER_KEY_LEN);
    cs->n = 0;
}

void pigeon_noise_cs_wipe(pigeon_noise_cipherstate *cs)
{
    if (cs) sodium_memzero(cs, sizeof(*cs));
}

int pigeon_noise_cs_encrypt(pigeon_noise_cipherstate *cs,
                            const uint8_t *ad, size_t ad_len,
                            const uint8_t *p, size_t p_len,
                            uint8_t *out, size_t out_cap, size_t *out_len)
{
    if (!cs || !out || !out_len) return PIGEON_NOISE_ERR_ARGUMENT;
    if ((ad_len > 0 && !ad) || (p_len > 0 && !p)) return PIGEON_NOISE_ERR_ARGUMENT;
    if (cs->n == NOISE_NONCE_MAX) return PIGEON_NOISE_ERR_NONCE_EXHAUSTED;
    if (p_len > crypto_aead_chacha20poly1305_ietf_MESSAGEBYTES_MAX) return PIGEON_NOISE_ERR_LENGTH;
    if (out_cap < PIGEON_NOISE_TAG_LEN || out_cap - PIGEON_NOISE_TAG_LEN < p_len) {
        return PIGEON_NOISE_ERR_LENGTH;
    }

    uint8_t nonce[NOISE_NONCE_LEN];
    noise_nonce(nonce, cs->n);
    unsigned long long c_len = 0;
    noise_aead_encrypt(out, &c_len, noise_nonnull(p, p_len), p_len,
                       noise_nonnull(ad, ad_len), ad_len, nonce, cs->k);
    cs->n++;
    *out_len = (size_t)c_len;
    return PIGEON_NOISE_OK;
}

int pigeon_noise_cs_decrypt(pigeon_noise_cipherstate *cs,
                            const uint8_t *ad, size_t ad_len,
                            const uint8_t *c, size_t c_len,
                            uint8_t *out, size_t out_cap, size_t *out_len)
{
    if (!cs || !c || !out_len) return PIGEON_NOISE_ERR_ARGUMENT;
    if (ad_len > 0 && !ad) return PIGEON_NOISE_ERR_ARGUMENT;
    if (cs->n == NOISE_NONCE_MAX) return PIGEON_NOISE_ERR_NONCE_EXHAUSTED;
    if (c_len < PIGEON_NOISE_TAG_LEN) return PIGEON_NOISE_ERR_LENGTH;
    size_t p_len = c_len - PIGEON_NOISE_TAG_LEN;
    if (p_len > crypto_aead_chacha20poly1305_ietf_MESSAGEBYTES_MAX) return PIGEON_NOISE_ERR_LENGTH;
    if (out_cap < p_len) return PIGEON_NOISE_ERR_LENGTH;
    if (p_len > 0 && !out) return PIGEON_NOISE_ERR_ARGUMENT;

    // libsodium writes nothing for an empty plaintext but still wants a
    // destination pointer.
    uint8_t scratch[1];
    uint8_t *dest = p_len > 0 ? out : scratch;

    uint8_t nonce[NOISE_NONCE_LEN];
    noise_nonce(nonce, cs->n);
    unsigned long long m_len = 0;
    if (noise_aead_decrypt(dest, &m_len, c, c_len,
                           noise_nonnull(ad, ad_len), ad_len, nonce, cs->k) != 0) {
        if (p_len > 0) sodium_memzero(out, p_len);
        return PIGEON_NOISE_ERR_DECRYPT;
    }
    cs->n++;
    *out_len = (size_t)m_len;
    return PIGEON_NOISE_OK;
}

// --- SymmetricState (Noise section 5.2) ---

typedef struct {
    uint8_t ck[NOISE_HASHLEN];
    uint8_t h[NOISE_HASHLEN];
    pigeon_noise_cipherstate cs;
    bool has_key; // k is non-empty; false only before the first MixKey
} noise_symmetric;

// out = HASH(a || b). out may alias a.
static void noise_hash2(uint8_t out[NOISE_HASHLEN],
                        const uint8_t *a, size_t a_len,
                        const uint8_t *b, size_t b_len)
{
    crypto_hash_sha256_state st;
    crypto_hash_sha256_init(&st);
    if (a_len > 0) crypto_hash_sha256_update(&st, a, a_len);
    if (b_len > 0) crypto_hash_sha256_update(&st, b, b_len);
    crypto_hash_sha256_final(&st, out);
    sodium_memzero(&st, sizeof(st));
}

// out = HMAC-SHA256(key, a || b). out may alias key.
static void noise_hmac(uint8_t out[NOISE_HASHLEN], const uint8_t key[NOISE_HASHLEN],
                       const uint8_t *a, size_t a_len,
                       const uint8_t *b, size_t b_len)
{
    crypto_auth_hmacsha256_state st;
    crypto_auth_hmacsha256_init(&st, key, NOISE_HASHLEN);
    if (a_len > 0) crypto_auth_hmacsha256_update(&st, a, a_len);
    if (b_len > 0) crypto_auth_hmacsha256_update(&st, b, b_len);
    crypto_auth_hmacsha256_final(&st, out);
    sodium_memzero(&st, sizeof(st));
}

// HKDF(chaining_key, input_key_material, num_outputs) of Noise section
// 4.3. out3 is NULL for two outputs. out1 may alias ck.
static void noise_hkdf(const uint8_t ck[NOISE_HASHLEN],
                       const uint8_t *ikm, size_t ikm_len,
                       uint8_t out1[NOISE_HASHLEN], uint8_t out2[NOISE_HASHLEN],
                       uint8_t *out3)
{
    static const uint8_t block1 = NOISE_HKDF_BLOCK1;
    static const uint8_t block2 = NOISE_HKDF_BLOCK2;
    static const uint8_t block3 = NOISE_HKDF_BLOCK3;

    uint8_t temp_key[NOISE_HASHLEN];
    uint8_t o1[NOISE_HASHLEN];
    uint8_t o2[NOISE_HASHLEN];
    noise_hmac(temp_key, ck, ikm, ikm_len, NULL, 0);
    noise_hmac(o1, temp_key, &block1, 1, NULL, 0);
    noise_hmac(o2, temp_key, o1, NOISE_HASHLEN, &block2, 1);
    if (out3) noise_hmac(out3, temp_key, o2, NOISE_HASHLEN, &block3, 1);
    memcpy(out1, o1, NOISE_HASHLEN);
    memcpy(out2, o2, NOISE_HASHLEN);
    sodium_memzero(temp_key, sizeof(temp_key));
    sodium_memzero(o1, sizeof(o1));
    sodium_memzero(o2, sizeof(o2));
}

static void noise_mix_hash(noise_symmetric *ss, const uint8_t *data, size_t len)
{
    noise_hash2(ss->h, ss->h, NOISE_HASHLEN, data, len);
}

static void noise_mix_key(noise_symmetric *ss, const uint8_t ikm[NOISE_DHLEN])
{
    uint8_t k[NOISE_HASHLEN];
    noise_hkdf(ss->ck, ikm, NOISE_DHLEN, ss->ck, k, NULL);
    pigeon_noise_cs_init(&ss->cs, k);
    ss->has_key = true;
    sodium_memzero(k, sizeof(k));
}

static void noise_mix_key_and_hash(noise_symmetric *ss, const uint8_t ikm[PIGEON_NOISE_PSK_LEN])
{
    uint8_t th[NOISE_HASHLEN];
    uint8_t k[NOISE_HASHLEN];
    noise_hkdf(ss->ck, ikm, PIGEON_NOISE_PSK_LEN, ss->ck, th, k);
    noise_mix_hash(ss, th, sizeof(th));
    pigeon_noise_cs_init(&ss->cs, k);
    ss->has_key = true;
    sodium_memzero(th, sizeof(th));
    sodium_memzero(k, sizeof(k));
}

static int noise_encrypt_and_hash(noise_symmetric *ss,
                                  const uint8_t *p, size_t p_len,
                                  uint8_t *out, size_t out_cap, size_t *out_len)
{
    // This pattern always has k set before the first encryption; a
    // plaintext "encryption" would be a state-machine bug.
    if (!ss->has_key) return PIGEON_NOISE_ERR_STATE;
    int rv = pigeon_noise_cs_encrypt(&ss->cs, ss->h, NOISE_HASHLEN, p, p_len,
                                     out, out_cap, out_len);
    if (rv != PIGEON_NOISE_OK) return rv;
    noise_mix_hash(ss, out, *out_len);
    return PIGEON_NOISE_OK;
}

static int noise_decrypt_and_hash(noise_symmetric *ss,
                                  const uint8_t *c, size_t c_len,
                                  uint8_t *out, size_t out_cap, size_t *out_len)
{
    if (!ss->has_key) return PIGEON_NOISE_ERR_STATE;
    // Hash the ciphertext first so that out may overlap c.
    uint8_t next_h[NOISE_HASHLEN];
    noise_hash2(next_h, ss->h, NOISE_HASHLEN, c, c_len);
    int rv = pigeon_noise_cs_decrypt(&ss->cs, ss->h, NOISE_HASHLEN, c, c_len,
                                     out, out_cap, out_len);
    if (rv == PIGEON_NOISE_OK) memcpy(ss->h, next_h, NOISE_HASHLEN);
    sodium_memzero(next_h, sizeof(next_h)); // a hash of the psk-mixed state: wiped on every path
    return rv;
}

// MixKey(DH(priv, pub)). All-zero DH output is rejected (protocol-v2
// section 2); crypto_scalarmult returns -1 for it.
static int noise_mix_dh(noise_symmetric *ss,
                        const uint8_t priv[PIGEON_NOISE_KEY_LEN],
                        const uint8_t pub[PIGEON_NOISE_KEY_LEN])
{
    uint8_t dh[NOISE_DHLEN];
    if (crypto_scalarmult(dh, priv, pub) != 0) {
        sodium_memzero(dh, sizeof(dh));
        return PIGEON_NOISE_ERR_DH;
    }
    noise_mix_key(ss, dh);
    sodium_memzero(dh, sizeof(dh));
    return PIGEON_NOISE_OK;
}

// --- HandshakeState (Noise section 5.3) ---

struct pigeon_noise_handshake;
static int noise_mix_static_dh(struct pigeon_noise_handshake *hs,
                               const uint8_t pub[PIGEON_NOISE_KEY_LEN]);

typedef enum {
    NOISE_HS_INITIATOR_WRITE_MESSAGE1,
    NOISE_HS_INITIATOR_READ_MESSAGE2,
    NOISE_HS_RESPONDER_READ_MESSAGE1,
    NOISE_HS_RESPONDER_WRITE_MESSAGE2,
    NOISE_HS_COMPLETE, // message 2 processed; waiting for finish
    NOISE_HS_ENDED,    // finished or failed; everything wiped
} noise_hs_state;

struct pigeon_noise_handshake {
    noise_hs_state state;
    bool initiator;
    bool has_remote_static;
    bool ephemeral_fixed; // test hook only
    noise_symmetric ss;
    // The static key: s_priv held here, or an identity store's DH
    // callback (external_static) when the private key stays outside.
    bool external_static;
    pigeon_noise_static_key external;
    uint8_t s_priv[PIGEON_NOISE_KEY_LEN];
    uint8_t s_pub[PIGEON_NOISE_KEY_LEN];
    uint8_t e_priv[PIGEON_NOISE_KEY_LEN];
    uint8_t e_pub[PIGEON_NOISE_KEY_LEN];
    uint8_t rs[PIGEON_NOISE_KEY_LEN];
    uint8_t re[PIGEON_NOISE_KEY_LEN];
};

struct pigeon_noise_result {
    uint8_t handshake_hash[PIGEON_NOISE_HASH_LEN];
    uint8_t remote_static[PIGEON_NOISE_KEY_LEN];
    uint8_t send_key[PIGEON_NOISE_CIPHER_KEY_LEN];
    uint8_t recv_key[PIGEON_NOISE_CIPHER_KEY_LEN];
    bool keys_taken;
    bool initiator;
};

// Wipes every field and leaves the handshake unusable.
static void noise_handshake_end(pigeon_noise_handshake *hs)
{
    sodium_memzero(hs, sizeof(*hs));
    hs->state = NOISE_HS_ENDED;
}

// Exactly one of static_private and static_key is set.
static int noise_handshake_new(pigeon_noise_handshake **out, bool initiator,
                               const uint8_t *static_private,
                               const pigeon_noise_static_key *static_key,
                               const uint8_t *responder_static_public,
                               const uint8_t *prologue, size_t prologue_len)
{
    if (!out) return PIGEON_NOISE_ERR_ARGUMENT;
    *out = NULL;
    if ((static_private == NULL) == (static_key == NULL)) return PIGEON_NOISE_ERR_ARGUMENT;
    if (static_key && !static_key->dh) return PIGEON_NOISE_ERR_ARGUMENT;
    if (prologue_len > 0 && !prologue) return PIGEON_NOISE_ERR_ARGUMENT;
    if (initiator && !responder_static_public) return PIGEON_NOISE_ERR_ARGUMENT;

    // The library's first use: sodium_init is idempotent and thread-safe.
    if (sodium_init() < 0) return PIGEON_NOISE_ERR_INIT;

    pigeon_noise_handshake *hs = calloc(1, sizeof(*hs));
    if (!hs) return PIGEON_NOISE_ERR_NOMEM;
    hs->initiator = initiator;
    if (static_key) {
        hs->external_static = true;
        hs->external = *static_key;
        memcpy(hs->s_pub, static_key->public_key, PIGEON_NOISE_KEY_LEN);
    } else {
        memcpy(hs->s_priv, static_private, PIGEON_NOISE_KEY_LEN);
        if (crypto_scalarmult_base(hs->s_pub, hs->s_priv) != 0) {
            pigeon_noise_handshake_free(hs);
            return PIGEON_NOISE_ERR_DH;
        }
    }

    // InitializeSymmetric(protocol_name): h = HASH(name), ck = h.
    crypto_hash_sha256(hs->ss.h, (const uint8_t *)k_noise_protocol_name, NOISE_PROTOCOL_NAME_LEN);
    memcpy(hs->ss.ck, hs->ss.h, NOISE_HASHLEN);
    hs->ss.has_key = false;

    noise_mix_hash(&hs->ss, prologue, prologue_len);

    // Pre-message "<- s": both sides hash the responder's static key.
    if (initiator) {
        memcpy(hs->rs, responder_static_public, PIGEON_NOISE_KEY_LEN);
        hs->has_remote_static = true;
        noise_mix_hash(&hs->ss, hs->rs, PIGEON_NOISE_KEY_LEN);
        hs->state = NOISE_HS_INITIATOR_WRITE_MESSAGE1;
    } else {
        noise_mix_hash(&hs->ss, hs->s_pub, PIGEON_NOISE_KEY_LEN);
        hs->state = NOISE_HS_RESPONDER_READ_MESSAGE1;
    }
    *out = hs;
    return PIGEON_NOISE_OK;
}

int pigeon_noise_initiator_new(pigeon_noise_handshake **out,
                               const uint8_t static_private[PIGEON_NOISE_KEY_LEN],
                               const uint8_t responder_static_public[PIGEON_NOISE_KEY_LEN],
                               const uint8_t *prologue, size_t prologue_len)
{
    if (!static_private) return PIGEON_NOISE_ERR_ARGUMENT;
    return noise_handshake_new(out, true, static_private, NULL, responder_static_public,
                               prologue, prologue_len);
}

int pigeon_noise_responder_new(pigeon_noise_handshake **out,
                               const uint8_t static_private[PIGEON_NOISE_KEY_LEN],
                               const uint8_t *prologue, size_t prologue_len)
{
    if (!static_private) return PIGEON_NOISE_ERR_ARGUMENT;
    return noise_handshake_new(out, false, static_private, NULL, NULL, prologue, prologue_len);
}

int pigeon_noise_initiator_new_with_static(pigeon_noise_handshake **out,
                                           const pigeon_noise_static_key *static_key,
                                           const uint8_t responder_static_public[PIGEON_NOISE_KEY_LEN],
                                           const uint8_t *prologue, size_t prologue_len)
{
    if (!static_key) return PIGEON_NOISE_ERR_ARGUMENT;
    return noise_handshake_new(out, true, NULL, static_key, responder_static_public,
                               prologue, prologue_len);
}

int pigeon_noise_responder_new_with_static(pigeon_noise_handshake **out,
                                           const pigeon_noise_static_key *static_key,
                                           const uint8_t *prologue, size_t prologue_len)
{
    if (!static_key) return PIGEON_NOISE_ERR_ARGUMENT;
    return noise_handshake_new(out, false, NULL, static_key, NULL, prologue, prologue_len);
}

// MixKey(DH(s, pub)) for this side's static key, through the identity
// store's callback when the private key is held outside. An all-zero
// result is rejected exactly as for an in-core key.
static int noise_mix_static_dh(pigeon_noise_handshake *hs,
                               const uint8_t pub[PIGEON_NOISE_KEY_LEN])
{
    if (!hs->external_static) return noise_mix_dh(&hs->ss, hs->s_priv, pub);
    uint8_t dh[NOISE_DHLEN];
    if (hs->external.dh(hs->external.userdata, pub, dh) != 0 ||
        sodium_is_zero(dh, sizeof(dh))) {
        sodium_memzero(dh, sizeof(dh));
        return PIGEON_NOISE_ERR_DH;
    }
    noise_mix_key(&hs->ss, dh);
    sodium_memzero(dh, sizeof(dh));
    return PIGEON_NOISE_OK;
}

void pigeon_noise_handshake_free(pigeon_noise_handshake *hs)
{
    if (!hs) return;
    sodium_memzero(hs, sizeof(*hs));
    free(hs);
}

// The "e" token on the writing side: a fresh ephemeral key pair.
static int noise_generate_ephemeral(pigeon_noise_handshake *hs)
{
    if (!hs->ephemeral_fixed) randombytes_buf(hs->e_priv, PIGEON_NOISE_KEY_LEN);
    if (crypto_scalarmult_base(hs->e_pub, hs->e_priv) != 0) return PIGEON_NOISE_ERR_DH;
    return PIGEON_NOISE_OK;
}

int pigeon_noise_write_message1(pigeon_noise_handshake *hs,
                                const uint8_t *payload, size_t payload_len,
                                uint8_t *out, size_t out_cap, size_t *out_len)
{
    if (!hs) return PIGEON_NOISE_ERR_ARGUMENT;
    int rv;
    size_t msg_len = 0;
    size_t written = 0; // bytes of out to wipe on failure
    size_t n = 0;

    if (hs->state != NOISE_HS_INITIATOR_WRITE_MESSAGE1) { rv = PIGEON_NOISE_ERR_STATE; goto fail; }
    if (!out || !out_len || (payload_len > 0 && !payload)) { rv = PIGEON_NOISE_ERR_ARGUMENT; goto fail; }
    if (payload_len > PIGEON_NOISE_MAX_MESSAGE_LEN - PIGEON_NOISE_MESSAGE1_OVERHEAD) {
        rv = PIGEON_NOISE_ERR_LENGTH;
        goto fail;
    }
    msg_len = PIGEON_NOISE_MESSAGE1_OVERHEAD + payload_len;
    if (out_cap < msg_len) { rv = PIGEON_NOISE_ERR_LENGTH; goto fail; }
    written = msg_len;

    // e (the psk modifier adds MixKey(e.pub))
    rv = noise_generate_ephemeral(hs);
    if (rv != PIGEON_NOISE_OK) goto fail;
    memcpy(out, hs->e_pub, PIGEON_NOISE_KEY_LEN);
    noise_mix_hash(&hs->ss, hs->e_pub, PIGEON_NOISE_KEY_LEN);
    noise_mix_key(&hs->ss, hs->e_pub);

    // es
    rv = noise_mix_dh(&hs->ss, hs->e_priv, hs->rs);
    if (rv != PIGEON_NOISE_OK) goto fail;

    // s
    rv = noise_encrypt_and_hash(&hs->ss, hs->s_pub, PIGEON_NOISE_KEY_LEN,
                                out + NOISE_MSG1_STATIC_OFFSET,
                                out_cap - NOISE_MSG1_STATIC_OFFSET, &n);
    if (rv != PIGEON_NOISE_OK) goto fail;

    // ss
    rv = noise_mix_static_dh(hs, hs->rs);
    if (rv != PIGEON_NOISE_OK) goto fail;

    // payload
    rv = noise_encrypt_and_hash(&hs->ss, payload, payload_len,
                                out + NOISE_MSG1_PAYLOAD_OFFSET,
                                out_cap - NOISE_MSG1_PAYLOAD_OFFSET, &n);
    if (rv != PIGEON_NOISE_OK) goto fail;

    *out_len = msg_len;
    hs->state = NOISE_HS_INITIATOR_READ_MESSAGE2;
    return PIGEON_NOISE_OK;

fail:
    if (written > 0) sodium_memzero(out, written);
    noise_handshake_end(hs);
    return rv;
}

int pigeon_noise_read_message1(pigeon_noise_handshake *hs,
                               const uint8_t *msg, size_t msg_len,
                               uint8_t *payload_out, size_t payload_cap,
                               size_t *payload_len)
{
    if (!hs) return PIGEON_NOISE_ERR_ARGUMENT;
    int rv;
    size_t n = 0;

    if (hs->state != NOISE_HS_RESPONDER_READ_MESSAGE1) { rv = PIGEON_NOISE_ERR_STATE; goto fail; }
    if (!msg || !payload_len || (payload_cap > 0 && !payload_out)) {
        rv = PIGEON_NOISE_ERR_ARGUMENT;
        goto fail;
    }
    if (msg_len < PIGEON_NOISE_MESSAGE1_OVERHEAD || msg_len > PIGEON_NOISE_MAX_MESSAGE_LEN) {
        rv = PIGEON_NOISE_ERR_LENGTH;
        goto fail;
    }
    if (payload_cap < msg_len - PIGEON_NOISE_MESSAGE1_OVERHEAD) { rv = PIGEON_NOISE_ERR_LENGTH; goto fail; }

    // e
    memcpy(hs->re, msg, PIGEON_NOISE_KEY_LEN);
    noise_mix_hash(&hs->ss, hs->re, PIGEON_NOISE_KEY_LEN);
    noise_mix_key(&hs->ss, hs->re);

    // es
    rv = noise_mix_static_dh(hs, hs->re);
    if (rv != PIGEON_NOISE_OK) goto fail;

    // s
    rv = noise_decrypt_and_hash(&hs->ss, msg + NOISE_MSG1_STATIC_OFFSET, NOISE_ENCRYPTED_KEY_LEN,
                                hs->rs, sizeof(hs->rs), &n);
    if (rv != PIGEON_NOISE_OK) goto fail;
    hs->has_remote_static = true;

    // ss
    rv = noise_mix_static_dh(hs, hs->rs);
    if (rv != PIGEON_NOISE_OK) goto fail;

    // payload
    rv = noise_decrypt_and_hash(&hs->ss, msg + NOISE_MSG1_PAYLOAD_OFFSET,
                                msg_len - NOISE_MSG1_PAYLOAD_OFFSET,
                                payload_out, payload_cap, &n);
    if (rv != PIGEON_NOISE_OK) goto fail;

    *payload_len = n;
    hs->state = NOISE_HS_RESPONDER_WRITE_MESSAGE2;
    return PIGEON_NOISE_OK;

fail:
    noise_handshake_end(hs);
    return rv;
}

int pigeon_noise_remote_static(const pigeon_noise_handshake *hs,
                               uint8_t out[PIGEON_NOISE_KEY_LEN])
{
    if (!hs || !out) return PIGEON_NOISE_ERR_ARGUMENT;
    if (hs->state == NOISE_HS_ENDED || !hs->has_remote_static) return PIGEON_NOISE_ERR_STATE;
    memcpy(out, hs->rs, PIGEON_NOISE_KEY_LEN);
    return PIGEON_NOISE_OK;
}

int pigeon_noise_write_message2(pigeon_noise_handshake *hs,
                                const uint8_t psk[PIGEON_NOISE_PSK_LEN],
                                const uint8_t *payload, size_t payload_len,
                                uint8_t *out, size_t out_cap, size_t *out_len)
{
    if (!hs) return PIGEON_NOISE_ERR_ARGUMENT;
    int rv;
    size_t msg_len = 0;
    size_t written = 0; // bytes of out to wipe on failure
    size_t n = 0;

    if (hs->state != NOISE_HS_RESPONDER_WRITE_MESSAGE2) { rv = PIGEON_NOISE_ERR_STATE; goto fail; }
    if (!psk || !out || !out_len || (payload_len > 0 && !payload)) {
        rv = PIGEON_NOISE_ERR_ARGUMENT;
        goto fail;
    }
    if (payload_len > PIGEON_NOISE_MAX_MESSAGE_LEN - PIGEON_NOISE_MESSAGE2_OVERHEAD) {
        rv = PIGEON_NOISE_ERR_LENGTH;
        goto fail;
    }
    msg_len = PIGEON_NOISE_MESSAGE2_OVERHEAD + payload_len;
    if (out_cap < msg_len) { rv = PIGEON_NOISE_ERR_LENGTH; goto fail; }
    written = msg_len;

    // e (with the psk modifier's MixKey)
    rv = noise_generate_ephemeral(hs);
    if (rv != PIGEON_NOISE_OK) goto fail;
    memcpy(out, hs->e_pub, PIGEON_NOISE_KEY_LEN);
    noise_mix_hash(&hs->ss, hs->e_pub, PIGEON_NOISE_KEY_LEN);
    noise_mix_key(&hs->ss, hs->e_pub);

    // ee
    rv = noise_mix_dh(&hs->ss, hs->e_priv, hs->re);
    if (rv != PIGEON_NOISE_OK) goto fail;

    // se: the responder's ephemeral with the initiator's static
    rv = noise_mix_dh(&hs->ss, hs->e_priv, hs->rs);
    if (rv != PIGEON_NOISE_OK) goto fail;

    // psk
    noise_mix_key_and_hash(&hs->ss, psk);

    // payload
    rv = noise_encrypt_and_hash(&hs->ss, payload, payload_len,
                                out + NOISE_MSG2_PAYLOAD_OFFSET,
                                out_cap - NOISE_MSG2_PAYLOAD_OFFSET, &n);
    if (rv != PIGEON_NOISE_OK) goto fail;

    *out_len = msg_len;
    sodium_memzero(hs->e_priv, sizeof(hs->e_priv));
    sodium_memzero(hs->s_priv, sizeof(hs->s_priv));
    sodium_memzero(&hs->external, sizeof(hs->external)); // last use of the static key
    hs->state = NOISE_HS_COMPLETE;
    return PIGEON_NOISE_OK;

fail:
    if (written > 0) sodium_memzero(out, written);
    noise_handshake_end(hs);
    return rv;
}

int pigeon_noise_read_message2(pigeon_noise_handshake *hs,
                               const uint8_t psk[PIGEON_NOISE_PSK_LEN],
                               const uint8_t *msg, size_t msg_len,
                               uint8_t *payload_out, size_t payload_cap,
                               size_t *payload_len)
{
    if (!hs) return PIGEON_NOISE_ERR_ARGUMENT;
    int rv;
    size_t n = 0;

    if (hs->state != NOISE_HS_INITIATOR_READ_MESSAGE2) { rv = PIGEON_NOISE_ERR_STATE; goto fail; }
    if (!psk || !msg || !payload_len || (payload_cap > 0 && !payload_out)) {
        rv = PIGEON_NOISE_ERR_ARGUMENT;
        goto fail;
    }
    if (msg_len < PIGEON_NOISE_MESSAGE2_OVERHEAD || msg_len > PIGEON_NOISE_MAX_MESSAGE_LEN) {
        rv = PIGEON_NOISE_ERR_LENGTH;
        goto fail;
    }
    if (payload_cap < msg_len - PIGEON_NOISE_MESSAGE2_OVERHEAD) { rv = PIGEON_NOISE_ERR_LENGTH; goto fail; }

    // e
    memcpy(hs->re, msg, PIGEON_NOISE_KEY_LEN);
    noise_mix_hash(&hs->ss, hs->re, PIGEON_NOISE_KEY_LEN);
    noise_mix_key(&hs->ss, hs->re);

    // ee
    rv = noise_mix_dh(&hs->ss, hs->e_priv, hs->re);
    if (rv != PIGEON_NOISE_OK) goto fail;

    // se: the initiator's static with the responder's ephemeral
    rv = noise_mix_static_dh(hs, hs->re);
    if (rv != PIGEON_NOISE_OK) goto fail;

    // psk
    noise_mix_key_and_hash(&hs->ss, psk);

    // payload
    rv = noise_decrypt_and_hash(&hs->ss, msg + NOISE_MSG2_PAYLOAD_OFFSET,
                                msg_len - NOISE_MSG2_PAYLOAD_OFFSET,
                                payload_out, payload_cap, &n);
    if (rv != PIGEON_NOISE_OK) goto fail;

    *payload_len = n;
    sodium_memzero(hs->e_priv, sizeof(hs->e_priv));
    sodium_memzero(hs->s_priv, sizeof(hs->s_priv));
    sodium_memzero(&hs->external, sizeof(hs->external)); // last use of the static key
    hs->state = NOISE_HS_COMPLETE;
    return PIGEON_NOISE_OK;

fail:
    noise_handshake_end(hs);
    return rv;
}

int pigeon_noise_handshake_finish(pigeon_noise_handshake *hs, pigeon_noise_result **out)
{
    if (!hs || !out) return PIGEON_NOISE_ERR_ARGUMENT;
    *out = NULL;
    if (hs->state != NOISE_HS_COMPLETE) {
        noise_handshake_end(hs);
        return PIGEON_NOISE_ERR_STATE;
    }
    pigeon_noise_result *r = calloc(1, sizeof(*r));
    if (!r) {
        noise_handshake_end(hs);
        return PIGEON_NOISE_ERR_NOMEM;
    }

    // Split(): k1 is the initiator-to-responder key (section 6.8).
    uint8_t k1[PIGEON_NOISE_CIPHER_KEY_LEN];
    uint8_t k2[PIGEON_NOISE_CIPHER_KEY_LEN];
    noise_hkdf(hs->ss.ck, NULL, 0, k1, k2, NULL);
    memcpy(r->send_key, hs->initiator ? k1 : k2, PIGEON_NOISE_CIPHER_KEY_LEN);
    memcpy(r->recv_key, hs->initiator ? k2 : k1, PIGEON_NOISE_CIPHER_KEY_LEN);
    memcpy(r->handshake_hash, hs->ss.h, PIGEON_NOISE_HASH_LEN);
    memcpy(r->remote_static, hs->rs, PIGEON_NOISE_KEY_LEN);
    r->initiator = hs->initiator;
    sodium_memzero(k1, sizeof(k1));
    sodium_memzero(k2, sizeof(k2));
    noise_handshake_end(hs);
    *out = r;
    return PIGEON_NOISE_OK;
}

int pigeon_noise_result_handshake_hash(const pigeon_noise_result *r,
                                       uint8_t out[PIGEON_NOISE_HASH_LEN])
{
    if (!r || !out) return PIGEON_NOISE_ERR_ARGUMENT;
    memcpy(out, r->handshake_hash, PIGEON_NOISE_HASH_LEN);
    return PIGEON_NOISE_OK;
}

int pigeon_noise_result_remote_static(const pigeon_noise_result *r,
                                      uint8_t out[PIGEON_NOISE_KEY_LEN])
{
    if (!r || !out) return PIGEON_NOISE_ERR_ARGUMENT;
    memcpy(out, r->remote_static, PIGEON_NOISE_KEY_LEN);
    return PIGEON_NOISE_OK;
}

void pigeon_noise_result_free(pigeon_noise_result *r)
{
    if (!r) return;
    sodium_memzero(r, sizeof(*r));
    free(r);
}

int pigeon_noise_result_take_split_keys(pigeon_noise_result *r,
                                        uint8_t send_key[PIGEON_NOISE_CIPHER_KEY_LEN],
                                        uint8_t recv_key[PIGEON_NOISE_CIPHER_KEY_LEN])
{
    if (!r || !send_key || !recv_key) return PIGEON_NOISE_ERR_ARGUMENT;
    if (r->keys_taken) return PIGEON_NOISE_ERR_STATE;
    memcpy(send_key, r->send_key, PIGEON_NOISE_CIPHER_KEY_LEN);
    memcpy(recv_key, r->recv_key, PIGEON_NOISE_CIPHER_KEY_LEN);
    sodium_memzero(r->send_key, sizeof(r->send_key));
    sodium_memzero(r->recv_key, sizeof(r->recv_key));
    r->keys_taken = true;
    return PIGEON_NOISE_OK;
}

int pigeon_noise_result_is_initiator(const pigeon_noise_result *r, bool *out)
{
    if (!r || !out) return PIGEON_NOISE_ERR_ARGUMENT;
    *out = r->initiator;
    return PIGEON_NOISE_OK;
}

#if defined(PIGEON_NOISE_TEST_HOOKS)
int pigeon_noise_test_set_ephemeral(pigeon_noise_handshake *hs,
                                    const uint8_t private_key[PIGEON_NOISE_CIPHER_KEY_LEN])
{
    if (!hs || !private_key) return PIGEON_NOISE_ERR_ARGUMENT;
    bool before_own_e = hs->state == NOISE_HS_INITIATOR_WRITE_MESSAGE1 ||
                        hs->state == NOISE_HS_RESPONDER_READ_MESSAGE1 ||
                        hs->state == NOISE_HS_RESPONDER_WRITE_MESSAGE2;
    if (!before_own_e) return PIGEON_NOISE_ERR_STATE;
    memcpy(hs->e_priv, private_key, PIGEON_NOISE_KEY_LEN);
    hs->ephemeral_fixed = true;
    return PIGEON_NOISE_OK;
}

bool pigeon_noise_test_secrets_wiped(const pigeon_noise_handshake *hs)
{
    return sodium_is_zero(hs->s_priv, sizeof(hs->s_priv)) &&
           sodium_is_zero(hs->e_priv, sizeof(hs->e_priv)) &&
           sodium_is_zero(hs->ss.ck, sizeof(hs->ss.ck)) &&
           sodium_is_zero(hs->ss.cs.k, sizeof(hs->ss.cs.k));
}
#endif
