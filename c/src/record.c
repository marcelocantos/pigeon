// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// The pigeon v2 record layer (docs/protocol-v2.md sections 11 and 12)
// on libsodium. See record_internal.h for the interface.

#include "record_internal.h"

#include <sodium.h>
#include <stdlib.h>
#include <string.h>

// Labels (section 1).
static const char k_record_stream_label[] = "pigeon/v2/stream";
static const char k_record_datagram_label[] = "pigeon/v2/datagram";
#define RECORD_STREAM_LABEL_LEN (sizeof(k_record_stream_label) - 1)
#define RECORD_DATAGRAM_LABEL_LEN (sizeof(k_record_datagram_label) - 1)

// info(O, N) = "pigeon/v2/stream" || O || LE64(N): 25 bytes.
#define RECORD_STREAM_INFO_LEN (RECORD_STREAM_LABEL_LEN + 1 + PIGEON_RECORD_STREAM_NUMBER_LEN)

// HKDF expand block counter for the single 32-byte output block.
#define RECORD_KDF_BLOCK1 0x01

// The 96-bit ChaChaPoly nonce is 0^4 || LE64(n), as in Noise.
#define RECORD_NONCE_LEN crypto_aead_chacha20poly1305_ietf_NPUBBYTES
#define RECORD_NONCE_COUNTER_OFFSET 4

// Datagram plaintext header field offsets (section 12.3).
#define DG_HDR_CHANNEL_OFFSET 0
#define DG_HDR_MSG_ID_OFFSET 8
#define DG_HDR_INDEX_OFFSET 12
#define DG_HDR_TOTAL_OFFSET 14

// Reserved stream names (section 11.5): 0x00 || label.
#define RECORD_RESERVED_NAME_PREFIX 0x00
static const char *const k_record_reserved_labels[] = {
    "pigeon.enumerate",
    "pigeon.lan",
    "pigeon.goaway",
};
#define RECORD_RESERVED_LABEL_COUNT \
    (sizeof(k_record_reserved_labels) / sizeof(k_record_reserved_labels[0]))

_Static_assert(crypto_aead_chacha20poly1305_ietf_KEYBYTES == PIGEON_RECORD_KEY_LEN, "key size");
_Static_assert(crypto_aead_chacha20poly1305_ietf_ABYTES == PIGEON_RECORD_TAG_LEN, "tag size");
_Static_assert(crypto_auth_hmacsha256_BYTES == PIGEON_RECORD_KEY_LEN, "HMAC output size");
_Static_assert(RECORD_NONCE_COUNTER_OFFSET + sizeof(uint64_t) == RECORD_NONCE_LEN, "nonce layout");
_Static_assert(RECORD_STREAM_INFO_LEN == 25, "section 11.1 info is 25 bytes");
_Static_assert(PIGEON_RECORD_OPEN_FRAME_OVERHEAD == 26, "section 11.5 first frame is 26 + L bytes");
_Static_assert(PIGEON_RECORD_DATAGRAM_OVERHEAD == 40, "section 12.6 datagram overhead");
_Static_assert(PIGEON_RECORD_STREAM_NUMBER_WINDOW % PIGEON_RECORD_WINDOW_WORD_BITS == 0,
               "windows are whole words");

// A non-NULL stand-in for zero-length buffers handed to libsodium.
static const uint8_t k_record_empty[1] = {0};

// --- AEAD ---
//
// Every record-layer seal and open goes through these two functions.
//
// PIGEON_FUZZ_UNSAFE_ACCEPT_ANY_TAG (FUZZING ONLY) turns them into an
// identity cipher: the "ciphertext" is the plaintext followed by 16 zero
// bytes, and open accepts any tag. That lets a fuzzer reach the parsers
// behind authentication. It must never be defined in a shipped build:
// it requires FUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION (the libFuzzer
// convention), and the default-build test "record: tags are verified"
// (c/test/test_record.c) fails if it is on.
#if defined(PIGEON_FUZZ_UNSAFE_ACCEPT_ANY_TAG) && !defined(FUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION)
#error "PIGEON_FUZZ_UNSAFE_ACCEPT_ANY_TAG disables authentication; fuzzing builds only"
#endif

static void record_aead_encrypt(uint8_t *c, unsigned long long *c_len,
                                const uint8_t *m, size_t m_len,
                                const uint8_t *ad, size_t ad_len,
                                const uint8_t nonce[crypto_aead_chacha20poly1305_ietf_NPUBBYTES],
                                const uint8_t key[PIGEON_RECORD_KEY_LEN])
{
#if defined(PIGEON_FUZZ_UNSAFE_ACCEPT_ANY_TAG)
    (void)ad; (void)ad_len; (void)nonce; (void)key;
    if (m_len > 0) memmove(c, m, m_len);
    memset(c + m_len, 0, PIGEON_RECORD_TAG_LEN);
    *c_len = (unsigned long long)m_len + PIGEON_RECORD_TAG_LEN;
#else
    crypto_aead_chacha20poly1305_ietf_encrypt(c, c_len, m, m_len, ad, ad_len, NULL, nonce, key);
#endif
}

// Returns 0 when the tag verifies (and writes the plaintext), -1 otherwise.
static int record_aead_decrypt(uint8_t *m, unsigned long long *m_len,
                               const uint8_t *c, size_t c_len,
                               const uint8_t *ad, size_t ad_len,
                               const uint8_t nonce[crypto_aead_chacha20poly1305_ietf_NPUBBYTES],
                               const uint8_t key[PIGEON_RECORD_KEY_LEN])
{
#if defined(PIGEON_FUZZ_UNSAFE_ACCEPT_ANY_TAG)
    (void)ad; (void)ad_len; (void)nonce; (void)key;
    if (c_len < PIGEON_RECORD_TAG_LEN) return -1;
    size_t n = c_len - PIGEON_RECORD_TAG_LEN;
    if (n > 0) memmove(m, c, n);
    *m_len = n;
    return 0;
#else
    return crypto_aead_chacha20poly1305_ietf_decrypt(m, m_len, NULL, c, c_len, ad, ad_len, nonce, key);
#endif
}

static const uint8_t *record_nonnull(const uint8_t *p, size_t len)
{
    return len > 0 ? p : k_record_empty;
}

void pigeon_record_put_le64(uint8_t *out, uint64_t v)
{
    for (size_t i = 0; i < sizeof(v); i++) out[i] = (uint8_t)(v >> (8 * i));
}

uint64_t pigeon_record_get_le64(const uint8_t *in)
{
    uint64_t v = 0;
    for (size_t i = 0; i < sizeof(v); i++) v |= (uint64_t)in[i] << (8 * i);
    return v;
}

static void record_put_le32(uint8_t *out, uint32_t v)
{
    for (size_t i = 0; i < sizeof(v); i++) out[i] = (uint8_t)(v >> (8 * i));
}

static uint32_t record_get_le32(const uint8_t *in)
{
    uint32_t v = 0;
    for (size_t i = 0; i < sizeof(v); i++) v |= (uint32_t)in[i] << (8 * i);
    return v;
}

static void record_put_le16(uint8_t *out, uint16_t v)
{
    out[0] = (uint8_t)v;
    out[1] = (uint8_t)(v >> 8);
}

static uint16_t record_get_le16(const uint8_t *in)
{
    return (uint16_t)(in[0] | ((uint16_t)in[1] << 8));
}

static void record_nonce(uint8_t nonce[RECORD_NONCE_LEN], uint64_t n)
{
    memset(nonce, 0, RECORD_NONCE_LEN);
    pigeon_record_put_le64(nonce + RECORD_NONCE_COUNTER_OFFSET, n);
}

// --- KDF (section 2) ---

int pigeon_record_kdf(const uint8_t ikm[PIGEON_RECORD_KEY_LEN],
                      const uint8_t *info, size_t info_len,
                      uint8_t out[PIGEON_RECORD_KEY_LEN])
{
    if (!ikm || !out || (info_len > 0 && !info)) return PIGEON_RECORD_ERR_ARGUMENT;
    if (info_len > PIGEON_RECORD_KDF_INFO_MAX) return PIGEON_RECORD_ERR_ARGUMENT;

    // PRK = HMAC(0^32, ikm)
    static const uint8_t zero_salt[PIGEON_RECORD_KEY_LEN] = {0};
    uint8_t prk[PIGEON_RECORD_KEY_LEN];
    crypto_auth_hmacsha256_state st;
    crypto_auth_hmacsha256_init(&st, zero_salt, sizeof(zero_salt));
    crypto_auth_hmacsha256_update(&st, ikm, PIGEON_RECORD_KEY_LEN);
    crypto_auth_hmacsha256_final(&st, prk);

    // OKM = HMAC(PRK, info || 0x01)
    const uint8_t block = RECORD_KDF_BLOCK1;
    crypto_auth_hmacsha256_init(&st, prk, sizeof(prk));
    crypto_auth_hmacsha256_update(&st, record_nonnull(info, info_len), info_len);
    crypto_auth_hmacsha256_update(&st, &block, 1);
    crypto_auth_hmacsha256_final(&st, out);

    sodium_memzero(prk, sizeof(prk));
    sodium_memzero(&st, sizeof(st));
    return PIGEON_RECORD_OK;
}

void pigeon_record_cipher_wipe(pigeon_record_cipher *c)
{
    if (c) sodium_memzero(c, sizeof(*c));
}

int pigeon_record_stream_ciphers(const uint8_t send_master[PIGEON_RECORD_KEY_LEN],
                                 const uint8_t recv_master[PIGEON_RECORD_KEY_LEN],
                                 uint8_t opener_role, uint64_t number,
                                 pigeon_record_cipher *send,
                                 pigeon_record_cipher *recv)
{
    if (!send_master || !recv_master || !send || !recv) return PIGEON_RECORD_ERR_ARGUMENT;
    if (opener_role != PIGEON_RECORD_ROLE_INITIATOR &&
        opener_role != PIGEON_RECORD_ROLE_RESPONDER) {
        return PIGEON_RECORD_ERR_ARGUMENT;
    }

    uint8_t info[RECORD_STREAM_INFO_LEN];
    memcpy(info, k_record_stream_label, RECORD_STREAM_LABEL_LEN);
    info[RECORD_STREAM_LABEL_LEN] = opener_role;
    pigeon_record_put_le64(info + RECORD_STREAM_LABEL_LEN + 1, number);

    int rv = pigeon_record_kdf(send_master, info, sizeof(info), send->key);
    if (rv == PIGEON_RECORD_OK) rv = pigeon_record_kdf(recv_master, info, sizeof(info), recv->key);
    send->counter = 0;
    recv->counter = 0;
    if (rv != PIGEON_RECORD_OK) {
        pigeon_record_cipher_wipe(send);
        pigeon_record_cipher_wipe(recv);
    }
    return rv;
}

int pigeon_record_datagram_key(const uint8_t master[PIGEON_RECORD_KEY_LEN],
                               uint8_t out[PIGEON_RECORD_KEY_LEN])
{
    return pigeon_record_kdf(master, (const uint8_t *)k_record_datagram_label,
                             RECORD_DATAGRAM_LABEL_LEN, out);
}

// --- Stream records (section 11.3) ---

static bool record_type_known(uint8_t type)
{
    return type == PIGEON_RECORD_TYPE_DATA || type == PIGEON_RECORD_TYPE_CLOSE;
}

int pigeon_record_seal(pigeon_record_cipher *c, uint8_t type,
                       const uint8_t *p, size_t p_len,
                       uint8_t *out, size_t out_cap, size_t *out_len)
{
    if (!c || !out || !out_len || (p_len > 0 && !p)) return PIGEON_RECORD_ERR_ARGUMENT;
    if (!record_type_known(type)) return PIGEON_RECORD_ERR_ARGUMENT;
    if (out_cap < PIGEON_RECORD_OVERHEAD || out_cap - PIGEON_RECORD_OVERHEAD < p_len) {
        return PIGEON_RECORD_ERR_ARGUMENT;
    }
    if (c->counter == PIGEON_RECORD_COUNTER_RESERVED) return PIGEON_RECORD_ERR_EXHAUSTED;

    uint8_t nonce[RECORD_NONCE_LEN];
    record_nonce(nonce, c->counter);
    out[0] = type;
    unsigned long long c_len = 0;
    record_aead_encrypt(out + PIGEON_RECORD_TYPE_LEN, &c_len,
                        record_nonnull(p, p_len), p_len,
                        out, PIGEON_RECORD_TYPE_LEN, nonce, c->key);
    c->counter++;
    *out_len = PIGEON_RECORD_TYPE_LEN + (size_t)c_len;
    return PIGEON_RECORD_OK;
}

int pigeon_record_open(pigeon_record_cipher *c,
                       const uint8_t *rec, size_t rec_len,
                       uint8_t *out_type,
                       uint8_t *out, size_t out_cap, size_t *out_len)
{
    if (!c || !rec || !out_type || !out_len) return PIGEON_RECORD_ERR_ARGUMENT;
    if (rec_len < PIGEON_RECORD_OVERHEAD) return PIGEON_RECORD_ERR_PROTOCOL;
    uint8_t type = rec[0];
    if (!record_type_known(type)) return PIGEON_RECORD_ERR_PROTOCOL;
    // A receiver aborts on a record that would need counter 2^64-1.
    if (c->counter == PIGEON_RECORD_COUNTER_RESERVED) return PIGEON_RECORD_ERR_EXHAUSTED;

    size_t p_len = rec_len - PIGEON_RECORD_OVERHEAD;
    if (out_cap < p_len || (p_len > 0 && !out)) return PIGEON_RECORD_ERR_ARGUMENT;

    // libsodium writes nothing for an empty plaintext but still wants a
    // destination pointer.
    uint8_t scratch[1];
    uint8_t *dest = p_len > 0 ? out : scratch;
    uint8_t nonce[RECORD_NONCE_LEN];
    record_nonce(nonce, c->counter);
    unsigned long long m_len = 0;
    if (record_aead_decrypt(dest, &m_len,
                            rec + PIGEON_RECORD_TYPE_LEN, rec_len - PIGEON_RECORD_TYPE_LEN,
                            rec, PIGEON_RECORD_TYPE_LEN, nonce, c->key) != 0) {
        if (p_len > 0) sodium_memzero(out, p_len);
        return PIGEON_RECORD_ERR_AUTH;
    }
    c->counter++;
    *out_type = type;
    *out_len = (size_t)m_len;
    return PIGEON_RECORD_OK;
}

// --- Names (section 11.5) ---

// Strict UTF-8 (RFC 3629): no overlong forms, no surrogates, nothing
// above U+10FFFF.
bool pigeon_record_utf8_valid(const uint8_t *s, size_t len)
{
    size_t i = 0;
    while (i < len) {
        uint8_t b = s[i];
        size_t extra;
        uint32_t cp;
        uint32_t min;
        if (b < 0x80) { i++; continue; }
        if ((b & 0xE0) == 0xC0)      { extra = 1; cp = b & 0x1F; min = 0x80; }
        else if ((b & 0xF0) == 0xE0) { extra = 2; cp = b & 0x0F; min = 0x800; }
        else if ((b & 0xF8) == 0xF0) { extra = 3; cp = b & 0x07; min = 0x10000; }
        else return false;
        if (len - i <= extra) return false;
        for (size_t k = 1; k <= extra; k++) {
            uint8_t cb = s[i + k];
            if ((cb & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (cb & 0x3F);
        }
        if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
        i += extra + 1;
    }
    return true;
}

bool pigeon_record_app_name_valid(const uint8_t *name, size_t len)
{
    if (!name || len < PIGEON_RECORD_NAME_MIN || len > PIGEON_RECORD_NAME_MAX) return false;
    if (memchr(name, 0x00, len) != NULL) return false;
    return pigeon_record_utf8_valid(name, len);
}

bool pigeon_record_reserved_name(const uint8_t *name, size_t len)
{
    if (!name || len < 1 || name[0] != RECORD_RESERVED_NAME_PREFIX) return false;
    for (size_t i = 0; i < RECORD_RESERVED_LABEL_COUNT; i++) {
        size_t label_len = strlen(k_record_reserved_labels[i]);
        if (len == 1 + label_len && memcmp(name + 1, k_record_reserved_labels[i], label_len) == 0) {
            return true;
        }
    }
    return false;
}

// --- Stream-open frame (section 11.5) ---

int pigeon_record_open_frame_seal(pigeon_record_cipher *send, uint64_t number,
                                  const uint8_t *name, size_t name_len,
                                  uint8_t *out, size_t out_cap, size_t *out_len)
{
    if (!send || !name || !out || !out_len) return PIGEON_RECORD_ERR_ARGUMENT;
    if (name_len < PIGEON_RECORD_NAME_MIN || name_len > PIGEON_RECORD_NAME_MAX) {
        return PIGEON_RECORD_ERR_ARGUMENT;
    }
    if (out_cap < PIGEON_RECORD_OPEN_FRAME_OVERHEAD + name_len) return PIGEON_RECORD_ERR_ARGUMENT;
    if (send->counter != 0) return PIGEON_RECORD_ERR_ARGUMENT; // the open body is counter 0

    uint8_t body[PIGEON_RECORD_OPEN_BODY_MAX];
    body[0] = (uint8_t)name_len;
    memcpy(body + PIGEON_RECORD_NAME_LEN_LEN, name, name_len);

    pigeon_record_put_le64(out, number);
    size_t rec_len = 0;
    int rv = pigeon_record_seal(send, PIGEON_RECORD_TYPE_DATA,
                                body, PIGEON_RECORD_NAME_LEN_LEN + name_len,
                                out + PIGEON_RECORD_STREAM_NUMBER_LEN,
                                out_cap - PIGEON_RECORD_STREAM_NUMBER_LEN, &rec_len);
    sodium_memzero(body, sizeof(body));
    if (rv != PIGEON_RECORD_OK) return rv;
    *out_len = PIGEON_RECORD_STREAM_NUMBER_LEN + rec_len;
    return PIGEON_RECORD_OK;
}

int pigeon_record_open_frame_number(const uint8_t *frame, size_t frame_len,
                                    uint64_t *out_number)
{
    if (!frame || !out_number) return PIGEON_RECORD_ERR_ARGUMENT;
    if (frame_len < PIGEON_RECORD_OPEN_FRAME_OVERHEAD + PIGEON_RECORD_NAME_MIN ||
        frame_len > PIGEON_RECORD_OPEN_FRAME_MAX) {
        return PIGEON_RECORD_ERR_PROTOCOL;
    }
    *out_number = pigeon_record_get_le64(frame);
    return PIGEON_RECORD_OK;
}

int pigeon_record_open_frame_open(pigeon_record_cipher *recv,
                                  const uint8_t *frame, size_t frame_len,
                                  uint8_t name_out[PIGEON_RECORD_NAME_MAX],
                                  size_t *name_len)
{
    if (!recv || !frame || !name_out || !name_len) return PIGEON_RECORD_ERR_ARGUMENT;
    uint64_t number = 0;
    int rv = pigeon_record_open_frame_number(frame, frame_len, &number);
    if (rv != PIGEON_RECORD_OK) return rv;
    if (frame[PIGEON_RECORD_STREAM_NUMBER_LEN] != PIGEON_RECORD_TYPE_DATA) {
        return PIGEON_RECORD_ERR_PROTOCOL;
    }

    uint8_t body[PIGEON_RECORD_OPEN_BODY_MAX];
    uint8_t type = 0;
    size_t body_len = 0;
    rv = pigeon_record_open(recv, frame + PIGEON_RECORD_STREAM_NUMBER_LEN,
                            frame_len - PIGEON_RECORD_STREAM_NUMBER_LEN,
                            &type, body, sizeof(body), &body_len);
    if (rv != PIGEON_RECORD_OK) return rv;

    rv = PIGEON_RECORD_ERR_PROTOCOL;
    size_t len = body[0];
    if (body_len == PIGEON_RECORD_NAME_LEN_LEN + len) {
        const uint8_t *name = body + PIGEON_RECORD_NAME_LEN_LEN;
        if (pigeon_record_app_name_valid(name, len) || pigeon_record_reserved_name(name, len)) {
            memcpy(name_out, name, len);
            *name_len = len;
            rv = PIGEON_RECORD_OK;
        }
    }
    sodium_memzero(body, sizeof(body));
    return rv;
}

// --- Replay window (sections 11.6 and 12.4) ---

void pigeon_record_window_init(pigeon_record_window *w, unsigned size)
{
    memset(w, 0, sizeof(*w));
    w->size = size;
}

static unsigned window_words(const pigeon_record_window *w)
{
    return w->size / PIGEON_RECORD_WINDOW_WORD_BITS;
}

static bool window_bit(const pigeon_record_window *w, uint64_t d)
{
    return (w->bitmap[d / PIGEON_RECORD_WINDOW_WORD_BITS] >>
            (d % PIGEON_RECORD_WINDOW_WORD_BITS)) & 1u;
}

bool pigeon_record_window_check(const pigeon_record_window *w, uint64_t q)
{
    if (q == PIGEON_RECORD_COUNTER_RESERVED) return false;
    if (q > w->top) return true;
    uint64_t d = w->top - q;
    if (d >= w->size) return false; // too old
    return !window_bit(w, d);       // a set bit is a duplicate
}

// bitmap <<= s, for 0 < s < size. Bit i moves to bit i + s.
static void window_shift(pigeon_record_window *w, uint64_t s)
{
    unsigned words = window_words(w);
    unsigned word_shift = (unsigned)(s / PIGEON_RECORD_WINDOW_WORD_BITS);
    unsigned bit_shift = (unsigned)(s % PIGEON_RECORD_WINDOW_WORD_BITS);
    for (unsigned j = words; j-- > 0;) {
        uint64_t v = 0;
        if (j >= word_shift) {
            unsigned src = j - word_shift;
            v = w->bitmap[src] << bit_shift;
            if (bit_shift != 0 && src > 0) {
                v |= w->bitmap[src - 1] >> (PIGEON_RECORD_WINDOW_WORD_BITS - bit_shift);
            }
        }
        w->bitmap[j] = v;
    }
}

bool pigeon_record_window_commit(pigeon_record_window *w, uint64_t q)
{
    if (!pigeon_record_window_check(w, q)) return false;
    if (q > w->top) {
        uint64_t s = q - w->top;
        if (s >= w->size) {
            memset(w->bitmap, 0, sizeof(w->bitmap));
        } else {
            window_shift(w, s);
        }
        w->bitmap[0] |= 1u;
        w->top = q;
    } else {
        uint64_t d = w->top - q;
        w->bitmap[d / PIGEON_RECORD_WINDOW_WORD_BITS] |=
            (uint64_t)1 << (d % PIGEON_RECORD_WINDOW_WORD_BITS);
    }
    return true;
}

// --- Datagrams (section 12) ---

int pigeon_record_datagram_seal(const uint8_t key[PIGEON_RECORD_KEY_LEN], uint64_t q,
                                const pigeon_record_datagram_header *hdr,
                                const uint8_t *chunk, size_t chunk_len,
                                uint8_t *out, size_t out_cap, size_t *out_len)
{
    if (!key || !hdr || !out || !out_len || (chunk_len > 0 && !chunk)) {
        return PIGEON_RECORD_ERR_ARGUMENT;
    }
    if (out_cap < PIGEON_RECORD_DATAGRAM_OVERHEAD ||
        out_cap - PIGEON_RECORD_DATAGRAM_OVERHEAD < chunk_len) {
        return PIGEON_RECORD_ERR_ARGUMENT;
    }
    if (q == PIGEON_RECORD_COUNTER_RESERVED) return PIGEON_RECORD_ERR_EXHAUSTED;

    // Lay the plaintext out after the sequence number and the header,
    // then encrypt it in one call from a separate buffer: libsodium's
    // AEAD output must not overlap its input.
    size_t p_len = PIGEON_RECORD_DATAGRAM_HEADER_LEN + chunk_len;
    uint8_t *plain = (uint8_t *)malloc(p_len);
    if (!plain) return PIGEON_RECORD_ERR_ARGUMENT;
    pigeon_record_put_le64(plain + DG_HDR_CHANNEL_OFFSET, hdr->channel_id);
    record_put_le32(plain + DG_HDR_MSG_ID_OFFSET, hdr->msg_id);
    record_put_le16(plain + DG_HDR_INDEX_OFFSET, hdr->index);
    record_put_le16(plain + DG_HDR_TOTAL_OFFSET, hdr->total);
    if (chunk_len > 0) memcpy(plain + PIGEON_RECORD_DATAGRAM_HEADER_LEN, chunk, chunk_len);

    pigeon_record_put_le64(out, q);
    uint8_t nonce[RECORD_NONCE_LEN];
    record_nonce(nonce, q);
    unsigned long long c_len = 0;
    record_aead_encrypt(out + PIGEON_RECORD_DATAGRAM_SEQ_LEN, &c_len,
                        plain, p_len,
                        out, PIGEON_RECORD_DATAGRAM_SEQ_LEN, nonce, key);
    sodium_memzero(plain, p_len);
    free(plain);
    *out_len = PIGEON_RECORD_DATAGRAM_SEQ_LEN + (size_t)c_len;
    return PIGEON_RECORD_OK;
}

// Section 12.3 rules, checked after the tag verifies.
static bool datagram_header_valid(const pigeon_record_datagram_header *h)
{
    if (h->channel_id == 0 || h->total == 0) return false;
    if (h->total == 1) return h->index == 0 && h->msg_id == 0;
    return h->index < h->total && h->msg_id != 0;
}

int pigeon_record_datagram_open(const uint8_t key[PIGEON_RECORD_KEY_LEN],
                                pigeon_record_window *w,
                                const uint8_t *in, size_t in_len,
                                pigeon_record_datagram_header *hdr_out,
                                uint8_t *chunk_out, size_t chunk_cap,
                                size_t *chunk_len)
{
    if (!key || !w || !in || !hdr_out || !chunk_len) return PIGEON_RECORD_ERR_ARGUMENT;
    if (in_len < PIGEON_RECORD_DATAGRAM_SEQ_LEN + PIGEON_RECORD_TAG_LEN) {
        return PIGEON_RECORD_ERR_PROTOCOL;
    }
    uint64_t q = pigeon_record_get_le64(in);
    if (!pigeon_record_window_check(w, q)) return PIGEON_RECORD_ERR_REPLAY;

    size_t c_len = in_len - PIGEON_RECORD_DATAGRAM_SEQ_LEN;
    size_t p_len = c_len - PIGEON_RECORD_TAG_LEN;
    size_t want_chunk = p_len >= PIGEON_RECORD_DATAGRAM_HEADER_LEN
                            ? p_len - PIGEON_RECORD_DATAGRAM_HEADER_LEN : 0;
    if (want_chunk > chunk_cap || (want_chunk > 0 && !chunk_out)) return PIGEON_RECORD_ERR_ARGUMENT;

    uint8_t *plain = (uint8_t *)malloc(p_len > 0 ? p_len : 1);
    if (!plain) return PIGEON_RECORD_ERR_ARGUMENT;
    uint8_t nonce[RECORD_NONCE_LEN];
    record_nonce(nonce, q);
    unsigned long long m_len = 0;
    if (record_aead_decrypt(plain, &m_len,
                            in + PIGEON_RECORD_DATAGRAM_SEQ_LEN, c_len,
                            in, PIGEON_RECORD_DATAGRAM_SEQ_LEN, nonce, key) != 0) {
        sodium_memzero(plain, p_len > 0 ? p_len : 1);
        free(plain);
        return PIGEON_RECORD_ERR_AUTH;
    }
    // The tag verified: only now may the window change. commit() repeats
    // the check, so a copy that raced ahead of this one is still caught.
    if (!pigeon_record_window_commit(w, q)) {
        sodium_memzero(plain, p_len);
        free(plain);
        return PIGEON_RECORD_ERR_REPLAY;
    }

    int rv = PIGEON_RECORD_ERR_PROTOCOL;
    if (p_len >= PIGEON_RECORD_DATAGRAM_HEADER_LEN) {
        pigeon_record_datagram_header h;
        h.channel_id = pigeon_record_get_le64(plain + DG_HDR_CHANNEL_OFFSET);
        h.msg_id = record_get_le32(plain + DG_HDR_MSG_ID_OFFSET);
        h.index = record_get_le16(plain + DG_HDR_INDEX_OFFSET);
        h.total = record_get_le16(plain + DG_HDR_TOTAL_OFFSET);
        if (datagram_header_valid(&h)) {
            *hdr_out = h;
            if (want_chunk > 0) {
                memcpy(chunk_out, plain + PIGEON_RECORD_DATAGRAM_HEADER_LEN, want_chunk);
            }
            *chunk_len = want_chunk;
            rv = PIGEON_RECORD_OK;
        }
    }
    sodium_memzero(plain, p_len);
    free(plain);
    return rv;
}
