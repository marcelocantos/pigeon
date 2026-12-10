// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Protocol v2 pairing (docs/protocol-v2.md sections 3, 6-9, 11.4, 14):
// the token, the Noise_IKpsk2 "pair" handshake on the bridged primary
// stream, the confirm record, the confirmation code, the verdict and
// close records, and the stored pairing record.
//
// 🎯T60.4: the transition SSoT is protocol/pairing.yaml →
// pairingceremony_gen.c. This file performs wire I/O and cryptography;
// every step of the generated machines goes through
// pairing_driver_fsm.c (also replayed by conformance tests).

#include "pigeon/pigeon.h"
#include "pigeon/noise.h"
#include "pigeon/pairing.h"
#include "pigeon/pairing_driver_fsm.h"
#include "noise_internal.h"
#include "record_internal.h"

#include <pthread.h>
#include <sodium.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

// --- Layouts ---

// Token (section 8.2): version || static || psk || LE64(expiry) ||
// N || P || U || relay URL.
#define TOKEN_VERSION_OFFSET  0
#define TOKEN_STATIC_OFFSET   1
#define TOKEN_PSK_OFFSET      (TOKEN_STATIC_OFFSET + PIGEON_NOISE_KEY_LEN)
#define TOKEN_EXPIRY_OFFSET   (TOKEN_PSK_OFFSET + PIGEON_NOISE_PSK_LEN)
#define TOKEN_EXPIRY_LEN      8
#define TOKEN_RELAY_ID_LEN_OFFSET (TOKEN_EXPIRY_OFFSET + TOKEN_EXPIRY_LEN)
#define TOKEN_RELAY_ID_OFFSET (TOKEN_RELAY_ID_LEN_OFFSET + 1)
#define TOKEN_FIXED_LEN       (TOKEN_RELAY_ID_OFFSET + 1) // 75: all but the two strings

_Static_assert(TOKEN_FIXED_LEN == 75, "token fixed fields are 75 bytes");
_Static_assert(TOKEN_FIXED_LEN + PIGEON_PAIRING_RELAY_ID_MAX + PIGEON_PAIRING_RELAY_URL_MAX ==
                   PIGEON_PAIRING_TOKEN_MAX_LEN,
               "token maximum length");

// Printable ASCII for the relay instance ID.
#define TOKEN_ID_CHAR_MIN 0x21
#define TOKEN_ID_CHAR_MAX 0x7E

// The longest token text (no NUL).
#define TOKEN_TEXT_MAX_LEN (PIGEON_PAIRING_TOKEN_TEXT_CAP - 1)

// Stored record (section 9).
static const uint8_t k_record_magic[] = {'P', 'G', 'R'};
#define RECORD_MAGIC_LEN       3
#define RECORD_VERSION_OFFSET  RECORD_MAGIC_LEN
#define RECORD_ROLE_OFFSET     (RECORD_VERSION_OFFSET + 1)
#define RECORD_LOCAL_OFFSET    (RECORD_ROLE_OFFSET + 1)
#define RECORD_PEER_OFFSET     (RECORD_LOCAL_OFFSET + PIGEON_NOISE_KEY_LEN)
#define RECORD_PEER_ID_OFFSET  (RECORD_PEER_OFFSET + PIGEON_NOISE_KEY_LEN)
#define RECORD_SECRET_OFFSET   (RECORD_PEER_ID_OFFSET + PIGEON_INSTANCE_ID_LEN)
#define RECORD_URL_LEN_OFFSET  (RECORD_SECRET_OFFSET + PIGEON_NOISE_PSK_LEN)
#define RECORD_URL_OFFSET      (RECORD_URL_LEN_OFFSET + 1)

_Static_assert(RECORD_URL_OFFSET == PIGEON_PAIRING_RECORD_MIN_LEN, "record fixed fields are 124 bytes");
_Static_assert(RECORD_URL_OFFSET + PIGEON_PAIRING_RELAY_URL_MAX == PIGEON_PAIRING_RECORD_MAX_LEN,
               "record maximum length");

// Handshake messages for the pairing purpose (section 6.7): message 1's
// payload is the relay's 32-byte admission challenge R (section 5.5);
// message 2 carries the 32-byte pairing secret.
#define PAIR_SECRET_LEN    PIGEON_NOISE_PSK_LEN
#define PAIR_CHALLENGE_LEN PIGEON_ADMIT_CHALLENGE_LEN
#define PAIR_MESSAGE1_LEN  (PIGEON_NOISE_MESSAGE1_OVERHEAD + PAIR_CHALLENGE_LEN)
#define PAIR_MESSAGE2_LEN  (PIGEON_NOISE_MESSAGE2_OVERHEAD + PAIR_SECRET_LEN)

_Static_assert(PAIR_MESSAGE1_LEN == 128, "pairing message 1 is 128 bytes");
_Static_assert(PAIR_MESSAGE2_LEN == 80, "pairing message 2 is 80 bytes");

// Primary-stream records (sections 7, 8.6, 11.4).
#define PAIR_CONFIRM_LEN        PIGEON_RECORD_OVERHEAD // data, empty
#define PAIR_VERDICT_LEN        1
#define PAIR_VERDICT_RECORD_LEN (PIGEON_RECORD_OVERHEAD + PAIR_VERDICT_LEN)
#define PAIR_CLOSE_LEN          PIGEON_RECORD_OVERHEAD // close, empty
#define PAIR_VERDICT_ACCEPT     0x01
#define PAIR_VERDICT_REJECT     0x00

// Every frame of the ceremony fits, with room to read (and refuse as a
// handshake failure) a session-shaped message 1; a larger one is
// refused by the transport (which never allocates more) and aborts the
// ceremony.
#define PAIR_FRAME_CAP 160

// Prologue (section 6.3): "pigeon/v2" || "pair" || P.
static const char k_prologue_version[] = "pigeon/v2";
static const char k_prologue_purpose[] = "pair";
#define PAIR_PROLOGUE_MAX \
    (sizeof(k_prologue_version) - 1 + sizeof(k_prologue_purpose) - 1 + PIGEON_PAIRING_RELAY_ID_MAX)

// Confirmation code (section 8.5).
static const char k_code_label[] = "pigeon/v2/pair-code";
#define PAIR_CODE_MODULUS 1000000u

// --- Token ---

struct pigeon_pairing_token {
    uint8_t         responder_static[PIGEON_NOISE_KEY_LEN];
    uint64_t        expiry;
    char            relay_instance_id[PIGEON_PAIRING_RELAY_ID_MAX + 1];
    char            relay_url[PIGEON_PAIRING_RELAY_URL_MAX + 1];

    // The psk and its single-use flag (section 8.4), under one lock so a
    // ceremony copying the psk never races the consume that wipes it.
    pthread_mutex_t mu;
    uint8_t         psk[PIGEON_NOISE_PSK_LEN];
    bool            used;
};

static uint64_t pairing_now(void)
{
    time_t t = time(NULL);
    return t < 0 ? 0 : (uint64_t)t;
}

#define PAIRING_MS_PER_SECOND 1000u

// Wall-clock milliseconds, for the time left to a token's expiry.
static uint64_t pairing_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (uint64_t)ts.tv_sec * PAIRING_MS_PER_SECOND + (uint64_t)ts.tv_nsec / 1000000u;
}

static bool relay_id_valid(const char *id, size_t len)
{
    if (len < 1 || len > PIGEON_PAIRING_RELAY_ID_MAX) return false;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)id[i];
        if (c < TOKEN_ID_CHAR_MIN || c > TOKEN_ID_CHAR_MAX) return false;
    }
    return true;
}

static bool relay_url_valid(const char *url, size_t len, size_t min_len)
{
    if (len < min_len || len > PIGEON_PAIRING_RELAY_URL_MAX) return false;
    if (memchr(url, 0x00, len) != NULL) return false;
    return pigeon_record_utf8_valid((const uint8_t *)url, len);
}

static pigeon_pairing_token *token_alloc(void)
{
    pigeon_pairing_token *t = (pigeon_pairing_token *)calloc(1, sizeof(*t));
    if (!t) return NULL;
    pthread_mutex_init(&t->mu, NULL);
    return t;
}

int pigeon_pairing_token_new(const pigeon_pairing_token_args *a, pigeon_pairing_token **out)
{
    if (!out) return PIGEON_ERR;
    *out = NULL;
    if (!a || !a->responder_static_public || !a->relay_instance_id || !a->relay_url) return PIGEON_ERR;
    size_t id_len = strnlen(a->relay_instance_id, PIGEON_PAIRING_RELAY_ID_MAX + 1);
    size_t url_len = strnlen(a->relay_url, PIGEON_PAIRING_RELAY_URL_MAX + 1);
    if (!relay_id_valid(a->relay_instance_id, id_len)) return PIGEON_ERR_MALFORMED;
    if (!relay_url_valid(a->relay_url, url_len, 1)) return PIGEON_ERR_MALFORMED;
    if (sodium_init() < 0) return PIGEON_ERR;

    pigeon_pairing_token *t = token_alloc();
    if (!t) return PIGEON_ERR;
    memcpy(t->responder_static, a->responder_static_public, PIGEON_NOISE_KEY_LEN);
    randombytes_buf(t->psk, sizeof(t->psk));
    t->expiry = a->expiry;
    memcpy(t->relay_instance_id, a->relay_instance_id, id_len);
    memcpy(t->relay_url, a->relay_url, url_len);
    *out = t;
    return PIGEON_OK;
}

int pigeon_pairing_token_decode(const uint8_t *in, size_t in_len, pigeon_pairing_token **out)
{
    if (!out) return PIGEON_ERR;
    *out = NULL;
    if (!in) return PIGEON_ERR;
    if (in_len < PIGEON_PAIRING_TOKEN_MIN_LEN || in_len > PIGEON_PAIRING_TOKEN_MAX_LEN) {
        return PIGEON_ERR_MALFORMED;
    }
    if (in[TOKEN_VERSION_OFFSET] != PIGEON_PAIRING_TOKEN_VERSION) return PIGEON_ERR_MALFORMED;

    size_t id_len = in[TOKEN_RELAY_ID_LEN_OFFSET];
    if (TOKEN_RELAY_ID_OFFSET + id_len + 1 > in_len) return PIGEON_ERR_MALFORMED;
    const char *id = (const char *)in + TOKEN_RELAY_ID_OFFSET;
    if (!relay_id_valid(id, id_len)) return PIGEON_ERR_MALFORMED;

    size_t url_len_offset = TOKEN_RELAY_ID_OFFSET + id_len;
    size_t url_len = in[url_len_offset];
    // Exact length: no trailing bytes.
    if (url_len_offset + 1 + url_len != in_len) return PIGEON_ERR_MALFORMED;
    const char *url = (const char *)in + url_len_offset + 1;
    if (!relay_url_valid(url, url_len, 1)) return PIGEON_ERR_MALFORMED;

    pigeon_pairing_token *t = token_alloc();
    if (!t) return PIGEON_ERR;
    memcpy(t->responder_static, in + TOKEN_STATIC_OFFSET, PIGEON_NOISE_KEY_LEN);
    memcpy(t->psk, in + TOKEN_PSK_OFFSET, PIGEON_NOISE_PSK_LEN);
    t->expiry = pigeon_record_get_le64(in + TOKEN_EXPIRY_OFFSET);
    memcpy(t->relay_instance_id, id, id_len);
    memcpy(t->relay_url, url, url_len);
    *out = t;
    return PIGEON_OK;
}

int pigeon_pairing_token_decode_text(const char *text, size_t text_len, pigeon_pairing_token **out)
{
    if (!out) return PIGEON_ERR;
    *out = NULL;
    if (!text) return PIGEON_ERR;
    if (text_len == 0 || text_len > TOKEN_TEXT_MAX_LEN) return PIGEON_ERR_MALFORMED;
    if (sodium_init() < 0) return PIGEON_ERR;

    // libsodium rejects characters outside the alphabet (ignore = NULL
    // stops at the first one, caught by the end check), padding, and
    // non-canonical encodings (nonzero trailing bits).
    uint8_t bin[PIGEON_PAIRING_TOKEN_MAX_LEN];
    size_t bin_len = 0;
    const char *end = NULL;
    int rv = PIGEON_ERR_MALFORMED;
    if (sodium_base642bin(bin, sizeof(bin), text, text_len, NULL, &bin_len, &end,
                          sodium_base64_VARIANT_URLSAFE_NO_PADDING) == 0 &&
        end == text + text_len) {
        rv = pigeon_pairing_token_decode(bin, bin_len, out);
    }
    sodium_memzero(bin, sizeof(bin));
    return rv;
}

static size_t token_encoded_len(const pigeon_pairing_token *t)
{
    return TOKEN_FIXED_LEN + strlen(t->relay_instance_id) + strlen(t->relay_url);
}

int pigeon_pairing_token_encode(const pigeon_pairing_token *t,
                                uint8_t *out, size_t out_cap, size_t *out_len)
{
    if (!t || !out || !out_len) return PIGEON_ERR;
    size_t id_len = strlen(t->relay_instance_id);
    size_t url_len = strlen(t->relay_url);
    size_t len = token_encoded_len(t);
    if (out_cap < len) return PIGEON_ERR_TOO_LARGE;

    pigeon_pairing_token *mt = (pigeon_pairing_token *)t;
    pthread_mutex_lock(&mt->mu);
    bool used = mt->used;
    if (!used) memcpy(out + TOKEN_PSK_OFFSET, mt->psk, PIGEON_NOISE_PSK_LEN);
    pthread_mutex_unlock(&mt->mu);
    if (used) return PIGEON_ERR_TOKEN_USED;

    out[TOKEN_VERSION_OFFSET] = PIGEON_PAIRING_TOKEN_VERSION;
    memcpy(out + TOKEN_STATIC_OFFSET, t->responder_static, PIGEON_NOISE_KEY_LEN);
    pigeon_record_put_le64(out + TOKEN_EXPIRY_OFFSET, t->expiry);
    out[TOKEN_RELAY_ID_LEN_OFFSET] = (uint8_t)id_len;
    memcpy(out + TOKEN_RELAY_ID_OFFSET, t->relay_instance_id, id_len);
    out[TOKEN_RELAY_ID_OFFSET + id_len] = (uint8_t)url_len;
    memcpy(out + TOKEN_RELAY_ID_OFFSET + id_len + 1, t->relay_url, url_len);
    *out_len = len;
    return PIGEON_OK;
}

int pigeon_pairing_token_encode_text(const pigeon_pairing_token *t, char *out, size_t out_cap)
{
    if (!t || !out) return PIGEON_ERR;
    uint8_t bin[PIGEON_PAIRING_TOKEN_MAX_LEN];
    size_t bin_len = 0;
    int rv = pigeon_pairing_token_encode(t, bin, sizeof(bin), &bin_len);
    if (rv == PIGEON_OK) {
        if (out_cap < sodium_base64_ENCODED_LEN(bin_len, sodium_base64_VARIANT_URLSAFE_NO_PADDING)) {
            rv = PIGEON_ERR_TOO_LARGE;
        } else {
            sodium_bin2base64(out, out_cap, bin, bin_len, sodium_base64_VARIANT_URLSAFE_NO_PADDING);
        }
    }
    sodium_memzero(bin, sizeof(bin));
    return rv;
}

uint64_t pigeon_pairing_token_expiry(const pigeon_pairing_token *t)
{
    return t ? t->expiry : 0;
}

bool pigeon_pairing_token_expired(const pigeon_pairing_token *t, uint64_t now)
{
    return !t || now >= t->expiry;
}

bool pigeon_pairing_token_used(const pigeon_pairing_token *t)
{
    if (!t) return true;
    pigeon_pairing_token *mt = (pigeon_pairing_token *)t;
    pthread_mutex_lock(&mt->mu);
    bool used = mt->used;
    pthread_mutex_unlock(&mt->mu);
    return used;
}

const char *pigeon_pairing_token_relay_instance_id(const pigeon_pairing_token *t)
{
    return t ? t->relay_instance_id : NULL;
}

const char *pigeon_pairing_token_relay_url(const pigeon_pairing_token *t)
{
    return t ? t->relay_url : NULL;
}

int pigeon_pairing_token_responder_static(const pigeon_pairing_token *t,
                                          uint8_t out[PIGEON_NOISE_KEY_LEN])
{
    if (!t || !out) return PIGEON_ERR;
    memcpy(out, t->responder_static, PIGEON_NOISE_KEY_LEN);
    return PIGEON_OK;
}

void pigeon_pairing_token_free(pigeon_pairing_token *t)
{
    if (!t) return;
    pthread_mutex_destroy(&t->mu);
    sodium_memzero(t, sizeof(*t));
    free(t);
}

// Copies the psk out for one ceremony, unless the token is used or
// expired (sections 8.3 and 8.4).
static int token_take_psk(pigeon_pairing_token *t, uint8_t psk[PIGEON_NOISE_PSK_LEN])
{
    if (pigeon_pairing_token_expired(t, pairing_now())) return PIGEON_ERR_TOKEN_EXPIRED;
    pthread_mutex_lock(&t->mu);
    bool used = t->used;
    if (!used) memcpy(psk, t->psk, PIGEON_NOISE_PSK_LEN);
    pthread_mutex_unlock(&t->mu);
    return used ? PIGEON_ERR_TOKEN_USED : PIGEON_OK;
}

// The first verified confirm record consumes the psk; every later one
// is refused (section 8.4).
static int token_consume(pigeon_pairing_token *t)
{
    if (pigeon_pairing_token_expired(t, pairing_now())) return PIGEON_ERR_TOKEN_EXPIRED;
    pthread_mutex_lock(&t->mu);
    bool was_used = t->used;
    t->used = true;
    sodium_memzero(t->psk, sizeof(t->psk));
    pthread_mutex_unlock(&t->mu);
    return was_used ? PIGEON_ERR_TOKEN_USED : PIGEON_OK;
}

// --- Stored record ---

static bool record_peer_id_matches(const pigeon_pairing_record *r)
{
    char id[PIGEON_INSTANCE_ID_LEN + 1];
    if (pigeon_instance_id_from_public_key(r->peer_static_public, id, sizeof(id)) != 0) return false;
    return memcmp(id, r->peer_instance_id, PIGEON_INSTANCE_ID_LEN + 1) == 0;
}

static bool record_role_valid(uint8_t role)
{
    return role == PIGEON_PAIRING_ROLE_INITIATOR || role == PIGEON_PAIRING_ROLE_RESPONDER;
}

int pigeon_pairing_record_encode(const pigeon_pairing_record *r,
                                 uint8_t *out, size_t out_cap, size_t *out_len)
{
    if (!r || !out || !out_len) return PIGEON_ERR;
    size_t url_len = strnlen(r->relay_url, sizeof(r->relay_url));
    if (!record_role_valid(r->role)) return PIGEON_ERR_MALFORMED;
    if (!relay_url_valid(r->relay_url, url_len, 0)) return PIGEON_ERR_MALFORMED;
    if (!record_peer_id_matches(r)) return PIGEON_ERR_MALFORMED;
    size_t len = RECORD_URL_OFFSET + url_len;
    if (out_cap < len) return PIGEON_ERR_TOO_LARGE;

    memcpy(out, k_record_magic, RECORD_MAGIC_LEN);
    out[RECORD_VERSION_OFFSET] = PIGEON_PAIRING_RECORD_VERSION;
    out[RECORD_ROLE_OFFSET] = r->role;
    memcpy(out + RECORD_LOCAL_OFFSET, r->local_static_public, PIGEON_NOISE_KEY_LEN);
    memcpy(out + RECORD_PEER_OFFSET, r->peer_static_public, PIGEON_NOISE_KEY_LEN);
    memcpy(out + RECORD_PEER_ID_OFFSET, r->peer_instance_id, PIGEON_INSTANCE_ID_LEN);
    memcpy(out + RECORD_SECRET_OFFSET, r->pairing_secret, PIGEON_NOISE_PSK_LEN);
    out[RECORD_URL_LEN_OFFSET] = (uint8_t)url_len;
    memcpy(out + RECORD_URL_OFFSET, r->relay_url, url_len);
    *out_len = len;
    return PIGEON_OK;
}

int pigeon_pairing_record_decode(const uint8_t *in, size_t in_len,
                                 const uint8_t local_static_public[PIGEON_NOISE_KEY_LEN],
                                 pigeon_pairing_record *out)
{
    if (!in || !local_static_public || !out) return PIGEON_ERR;
    memset(out, 0, sizeof(*out));
    if (in_len < PIGEON_PAIRING_RECORD_MIN_LEN || in_len > PIGEON_PAIRING_RECORD_MAX_LEN) {
        return PIGEON_ERR_MALFORMED;
    }
    if (memcmp(in, k_record_magic, RECORD_MAGIC_LEN) != 0) return PIGEON_ERR_MALFORMED;
    // v1 records carry version 0x01 and are rejected (section 15).
    if (in[RECORD_VERSION_OFFSET] != PIGEON_PAIRING_RECORD_VERSION) return PIGEON_ERR_MALFORMED;
    if (!record_role_valid(in[RECORD_ROLE_OFFSET])) return PIGEON_ERR_MALFORMED;
    size_t url_len = in[RECORD_URL_LEN_OFFSET];
    if (RECORD_URL_OFFSET + url_len != in_len) return PIGEON_ERR_MALFORMED; // no trailing bytes
    const char *url = (const char *)in + RECORD_URL_OFFSET;
    if (!relay_url_valid(url, url_len, 0)) return PIGEON_ERR_MALFORMED;
    if (sodium_memcmp(in + RECORD_LOCAL_OFFSET, local_static_public, PIGEON_NOISE_KEY_LEN) != 0) {
        return PIGEON_ERR_MALFORMED;
    }

    out->role = in[RECORD_ROLE_OFFSET];
    memcpy(out->local_static_public, in + RECORD_LOCAL_OFFSET, PIGEON_NOISE_KEY_LEN);
    memcpy(out->peer_static_public, in + RECORD_PEER_OFFSET, PIGEON_NOISE_KEY_LEN);
    memcpy(out->peer_instance_id, in + RECORD_PEER_ID_OFFSET, PIGEON_INSTANCE_ID_LEN);
    out->peer_instance_id[PIGEON_INSTANCE_ID_LEN] = '\0';
    memcpy(out->pairing_secret, in + RECORD_SECRET_OFFSET, PIGEON_NOISE_PSK_LEN);
    memcpy(out->relay_url, url, url_len);
    out->relay_url[url_len] = '\0';
    // The stored ID is lookup convenience only; it must be recomputable.
    if (!record_peer_id_matches(out)) {
        pigeon_pairing_record_wipe(out);
        return PIGEON_ERR_MALFORMED;
    }
    return PIGEON_OK;
}

void pigeon_pairing_record_wipe(pigeon_pairing_record *r)
{
    if (r) sodium_memzero(r, sizeof(*r));
}

// --- Static keys ---

static int keypair_dh(void *userdata, const uint8_t peer_public[PIGEON_NOISE_KEY_LEN],
                      uint8_t out[PIGEON_NOISE_KEY_LEN])
{
    const pigeon_keypair *kp = (const pigeon_keypair *)userdata;
    return crypto_scalarmult(out, kp->private_key, peer_public) == 0 ? 0 : -1;
}

void pigeon_noise_static_key_from_keypair(pigeon_noise_static_key *out, const pigeon_keypair *kp)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!kp) return;
    memcpy(out->public_key, kp->public_key, PIGEON_NOISE_KEY_LEN);
    out->dh = keypair_dh;
    out->userdata = (void *)kp;
}

// --- Ceremony ---

struct pigeon_pairing {
    uint8_t                 role; // PIGEON_PAIRING_ROLE_*
    pigeon_pairing_token   *token;
    pigeon_transport        transport;
    pigeon_stream_handle   *primary;
    pigeon_noise_handshake *hs;

    uint8_t  psk[PIGEON_NOISE_PSK_LEN]; // wiped once the handshake has used it
    uint8_t  challenge[PAIR_CHALLENGE_LEN]; // initiator: the relay's R
    uint8_t  local_static[PIGEON_NOISE_KEY_LEN];
    uint8_t  peer_static[PIGEON_NOISE_KEY_LEN];
    uint8_t  pairing_secret[PAIR_SECRET_LEN];
    char     relay_url[PIGEON_PAIRING_RELAY_URL_MAX + 1];

    // The primary stream after message 2 (section 11.4): O = initiator, N = 0.
    pigeon_record_cipher send;
    pigeon_record_cipher recv;

    bool     handshake_done; // code exists
    char     code[PIGEON_PAIRING_CODE_LEN + 1];
    bool     verdict_sent;
    bool     local_accept;
    bool     peer_verdict_read;
    bool     paired;
    bool     close_sent;
    bool     aborted;

    pigeon_responder_machine responder_fsm;
    pigeon_initiator_machine initiator_fsm;
};

// Arms (timeout_ms > 0) or clears (0) the transport's read deadline,
// when it has one (section 14).
static void pairing_deadline(pigeon_pairing *p, uint32_t timeout_ms, unsigned flags)
{
    if (p->transport.set_read_deadline) {
        (void)p->transport.set_read_deadline(p->transport.userdata, timeout_ms, flags);
    }
}

// Bounds the responder's blocking reads by the token's expiry (section
// 8.3): a listen parked before the first byte, or a handshake waiting for
// its next message, wakes when the token expires and fails with
// PIGEON_ERR_TOKEN_EXPIRED. This is independent of the handshake
// deadline, which does not start before the first byte (section 14).
// timeout_ms is clamped to what the hook takes; a wake before the expiry
// (a clamped wait) is a timeout, not an expiry (see pairing_recv).
static void pairing_arm_expiry(pigeon_pairing *p)
{
    if (!p->transport.set_read_cap) return;
    uint64_t now_ms = pairing_now_ms();
    uint64_t expiry = p->token->expiry;
    uint64_t left_ms = 0;
    if (expiry >= UINT64_MAX / PAIRING_MS_PER_SECOND) {
        left_ms = UINT32_MAX;
    } else if (expiry * PAIRING_MS_PER_SECOND > now_ms) {
        left_ms = expiry * PAIRING_MS_PER_SECOND - now_ms;
    }
    if (left_ms == 0) left_ms = 1; // already due: wake at once
    if (left_ms > UINT32_MAX) left_ms = UINT32_MAX;
    (void)p->transport.set_read_cap(p->transport.userdata, (uint32_t)left_ms);
}

static void pairing_clear_expiry(pigeon_pairing *p)
{
    if (p->transport.set_read_cap) (void)p->transport.set_read_cap(p->transport.userdata, 0);
}

// Aborts (section 14): wipes every key, steps the generated machine to
// Aborted, closes the connection with application error 0x1 through the
// transport's abort hook, and makes every later call fail. Returns rv
// for tail calls.
static int pairing_abort(pigeon_pairing *p, int rv)
{
    if (!p->aborted) {
        p->aborted = true;
        pairing_deadline(p, 0, 0);
        pairing_clear_expiry(p);
        if (p->transport.abort) p->transport.abort(p->transport.userdata, PIGEON_ABORT_ERROR_CODE);
        if (p->role == PIGEON_PAIRING_ROLE_RESPONDER) {
            (void)pigeon_pair_driver_responder_abort(&p->responder_fsm);
        } else {
            (void)pigeon_pair_driver_initiator_abort(&p->initiator_fsm);
        }
    }
    pigeon_noise_handshake_free(p->hs);
    p->hs = NULL;
    sodium_memzero(p->psk, sizeof(p->psk));
    sodium_memzero(p->pairing_secret, sizeof(p->pairing_secret));
    pigeon_record_cipher_wipe(&p->send);
    pigeon_record_cipher_wipe(&p->recv);
    p->paired = false;
    return rv;
}

static size_t pairing_prologue(const char *relay_id, uint8_t out[PAIR_PROLOGUE_MAX])
{
    size_t off = 0;
    size_t id_len = strlen(relay_id);
    memcpy(out + off, k_prologue_version, sizeof(k_prologue_version) - 1);
    off += sizeof(k_prologue_version) - 1;
    memcpy(out + off, k_prologue_purpose, sizeof(k_prologue_purpose) - 1);
    off += sizeof(k_prologue_purpose) - 1;
    memcpy(out + off, relay_id, id_len);
    return off + id_len;
}

static int pairing_send(pigeon_pairing *p, const uint8_t *frame, size_t len)
{
    return p->transport.send_on_stream(p->transport.userdata, p->primary, frame, len) == 0
               ? PIGEON_OK : PIGEON_ERR;
}

// Reads one frame. A clean end of stream is PIGEON_ERR_SESSION_LOST, the
// deadline passing PIGEON_ERR_TIMEOUT (PIGEON_ERR_TOKEN_EXPIRED on a
// responder whose token has expired, section 8.3); a reset, a failure or
// a frame over PAIR_FRAME_CAP is PIGEON_ERR.
static int pairing_recv(pigeon_pairing *p, uint8_t frame[PAIR_FRAME_CAP], size_t *len)
{
    int rv = p->transport.recv_on_stream(p->transport.userdata, p->primary,
                                         frame, PAIR_FRAME_CAP, len);
    if (rv == PIGEON_TRANSPORT_STREAM_END) return PIGEON_ERR_SESSION_LOST;
    if (rv == PIGEON_TRANSPORT_TIMEOUT) {
        bool expired = p->role == PIGEON_PAIRING_ROLE_RESPONDER &&
                       pigeon_pairing_token_expired(p->token, pairing_now());
        return expired ? PIGEON_ERR_TOKEN_EXPIRED : PIGEON_ERR_TIMEOUT;
    }
    return rv == 0 ? PIGEON_OK : PIGEON_ERR;
}

static int pairing_new(const pigeon_pairing_args *a, uint8_t role, pigeon_pairing **out)
{
    if (!out) return PIGEON_ERR;
    *out = NULL;
    if (!a || !a->token || !a->identity || !a->identity->dh || !a->transport || !a->primary) {
        return PIGEON_ERR;
    }
    if (!a->transport->send_on_stream || !a->transport->recv_on_stream) return PIGEON_ERR;
    // The initiator's message 1 carries the relay's admission challenge.
    if (role == PIGEON_PAIRING_ROLE_INITIATOR && !a->challenge) return PIGEON_ERR;
    if (sodium_init() < 0) return PIGEON_ERR;
    // The responder's token names its own static key.
    if (role == PIGEON_PAIRING_ROLE_RESPONDER &&
        sodium_memcmp(a->token->responder_static, a->identity->public_key, PIGEON_NOISE_KEY_LEN) != 0) {
        return PIGEON_ERR;
    }

    pigeon_pairing *p = (pigeon_pairing *)calloc(1, sizeof(*p));
    if (!p) return PIGEON_ERR;
    p->role = role;
    p->token = a->token;
    p->transport = *a->transport;
    p->primary = a->primary;
    memcpy(p->local_static, a->identity->public_key, PIGEON_NOISE_KEY_LEN);
    memcpy(p->relay_url, a->token->relay_url, sizeof(p->relay_url));
    if (role == PIGEON_PAIRING_ROLE_INITIATOR) memcpy(p->challenge, a->challenge, PAIR_CHALLENGE_LEN);
    pigeon_responder_machine_init(&p->responder_fsm);
    pigeon_initiator_machine_init(&p->initiator_fsm);

    int rv = token_take_psk(a->token, p->psk);
    if (rv != PIGEON_OK) {
        pigeon_pairing_free(p);
        return rv;
    }

    uint8_t prologue[PAIR_PROLOGUE_MAX];
    size_t prologue_len = pairing_prologue(a->token->relay_instance_id, prologue);
    int nrv;
    if (role == PIGEON_PAIRING_ROLE_INITIATOR) {
        nrv = pigeon_noise_initiator_new_with_static(&p->hs, a->identity, a->token->responder_static,
                                                     prologue, prologue_len);
        rv = pigeon_pair_driver_initiator_setup(&p->initiator_fsm);
    } else {
        nrv = pigeon_noise_responder_new_with_static(&p->hs, a->identity, prologue, prologue_len);
        rv = pigeon_pair_driver_responder_setup(&p->responder_fsm);
    }
    if (nrv != PIGEON_NOISE_OK || rv != 0) {
        pigeon_pairing_free(p);
        return PIGEON_ERR;
    }
    *out = p;
    return PIGEON_OK;
}

int pigeon_pairing_initiator_new(const pigeon_pairing_args *args, pigeon_pairing **out)
{
    return pairing_new(args, PIGEON_PAIRING_ROLE_INITIATOR, out);
}

int pigeon_pairing_responder_new(const pigeon_pairing_args *args, pigeon_pairing **out)
{
    return pairing_new(args, PIGEON_PAIRING_ROLE_RESPONDER, out);
}

// After message 2 on either side: Split(), the handshake hash, the
// primary-stream ciphers and the code (sections 6.8, 8.5, 11.4).
static int pairing_finish_handshake(pigeon_pairing *p)
{
    pigeon_noise_result *result = NULL;
    uint8_t send_master[PIGEON_RECORD_KEY_LEN];
    uint8_t recv_master[PIGEON_RECORD_KEY_LEN];
    uint8_t hash[PIGEON_NOISE_HASH_LEN];
    uint8_t c[PIGEON_RECORD_KEY_LEN];
    int rv = PIGEON_ERR_HANDSHAKE;

    if (pigeon_noise_handshake_finish(p->hs, &result) != PIGEON_NOISE_OK) goto out;
    if (pigeon_noise_result_handshake_hash(result, hash) != PIGEON_NOISE_OK) goto out;
    if (pigeon_noise_result_take_split_keys(result, send_master, recv_master) != PIGEON_NOISE_OK) {
        goto out;
    }
    if (pigeon_record_stream_ciphers(send_master, recv_master, PIGEON_RECORD_ROLE_INITIATOR,
                                     PIGEON_RECORD_PRIMARY_STREAM_NUMBER,
                                     &p->send, &p->recv) != PIGEON_RECORD_OK) {
        goto out;
    }
    // code = LE64(KDF(h, "pigeon/v2/pair-code")[0:8]) mod 10^6, 6 digits.
    if (pigeon_record_kdf(hash, (const uint8_t *)k_code_label, sizeof(k_code_label) - 1, c) !=
        PIGEON_RECORD_OK) {
        goto out;
    }
    unsigned v = (unsigned)(pigeon_record_get_le64(c) % PAIR_CODE_MODULUS);
    snprintf(p->code, sizeof(p->code), "%06u", v);
    rv = PIGEON_OK;
out:
    pigeon_noise_result_free(result);
    pigeon_noise_handshake_free(p->hs);
    p->hs = NULL;
    sodium_memzero(p->psk, sizeof(p->psk));
    sodium_memzero(send_master, sizeof(send_master));
    sodium_memzero(recv_master, sizeof(recv_master));
    sodium_memzero(hash, sizeof(hash)); // kept only until the code exists
    sodium_memzero(c, sizeof(c));
    return rv;
}

int pigeon_pairing_write_message1(pigeon_pairing *p)
{
    if (!p) return PIGEON_ERR;
    if (p->aborted) return PIGEON_ERR_ABORTED;
    if (p->role != PIGEON_PAIRING_ROLE_INITIATOR ||
        p->initiator_fsm.state != PIGEON_INITIATOR_CONNECTING_RELAY) {
        return PIGEON_ERR_STATE;
    }
    // The payload is the relay's admission challenge (section 5.5).
    uint8_t msg[PAIR_MESSAGE1_LEN];
    size_t n = 0;
    if (pigeon_noise_write_message1(p->hs, p->challenge, sizeof(p->challenge), msg, sizeof(msg),
                                    &n) != PIGEON_NOISE_OK ||
        n != PAIR_MESSAGE1_LEN) {
        return pairing_abort(p, PIGEON_ERR_HANDSHAKE);
    }
    // The initiator's deadline runs from the relay's challenge, just
    // before this call (section 14).
    pairing_deadline(p, PIGEON_PAIRING_DEADLINE_MS, 0);
    if (pairing_send(p, msg, n) != PIGEON_OK) return pairing_abort(p, PIGEON_ERR);
    if (pigeon_pair_driver_initiator_before_message1(&p->initiator_fsm) != 0) {
        return pairing_abort(p, PIGEON_ERR_STATE);
    }
    return PIGEON_OK;
}

int pigeon_pairing_read_message1(pigeon_pairing *p)
{
    if (!p) return PIGEON_ERR;
    if (p->aborted) return PIGEON_ERR_ABORTED;
    if (p->role != PIGEON_PAIRING_ROLE_RESPONDER ||
        p->responder_fsm.state != PIGEON_RESPONDER_WAITING_FOR_MESSAGE1) {
        return PIGEON_ERR_STATE;
    }
    // The relay does not signal a match: the responder's deadline runs
    // from the first byte it reads (section 14).
    pairing_deadline(p, PIGEON_PAIRING_DEADLINE_MS, PIGEON_TRANSPORT_DEADLINE_FROM_FIRST_BYTE);
    pairing_arm_expiry(p);
    uint8_t frame[PAIR_FRAME_CAP];
    size_t n = 0;
    int rv = pairing_recv(p, frame, &n);
    if (rv != PIGEON_OK) return pairing_abort(p, rv == PIGEON_ERR_SESSION_LOST ? PIGEON_ERR_HANDSHAKE : rv);
    // The exact length is checked before any DH (section 6.7).
    if (n != PAIR_MESSAGE1_LEN) return pairing_abort(p, PIGEON_ERR_HANDSHAKE);

    // The read may have waited past the expiry, or another ceremony may
    // have consumed the psk meanwhile.
    if (pigeon_pairing_token_expired(p->token, pairing_now())) {
        return pairing_abort(p, PIGEON_ERR_TOKEN_EXPIRED);
    }
    if (pigeon_pairing_token_used(p->token)) return pairing_abort(p, PIGEON_ERR_TOKEN_USED);

    // The payload is the relay's admission challenge: the responder
    // checked it before the relay matched this listen
    // (pigeon_pairing_admit_check) and cannot know it here.
    uint8_t challenge[PAIR_CHALLENGE_LEN];
    size_t payload_len = 0;
    if (pigeon_noise_read_message1(p->hs, frame, n, challenge, sizeof(challenge), &payload_len) !=
            PIGEON_NOISE_OK ||
        payload_len != PAIR_CHALLENGE_LEN ||
        pigeon_noise_remote_static(p->hs, p->peer_static) != PIGEON_NOISE_OK) {
        return pairing_abort(p, PIGEON_ERR_HANDSHAKE);
    }

    // Message 2 carries a fresh pairing secret (section 6.7).
    randombytes_buf(p->pairing_secret, sizeof(p->pairing_secret));
    uint8_t msg[PAIR_MESSAGE2_LEN];
    if (pigeon_noise_write_message2(p->hs, p->psk, p->pairing_secret, sizeof(p->pairing_secret),
                                    msg, sizeof(msg), &n) != PIGEON_NOISE_OK ||
        n != PAIR_MESSAGE2_LEN) {
        return pairing_abort(p, PIGEON_ERR_HANDSHAKE);
    }
    rv = pairing_finish_handshake(p);
    if (rv != PIGEON_OK) {
        sodium_memzero(msg, sizeof(msg));
        return pairing_abort(p, rv);
    }
    if (pairing_send(p, msg, n) != PIGEON_OK) return pairing_abort(p, PIGEON_ERR);
    if (pigeon_pair_driver_responder_on_message1(&p->responder_fsm) != 0) {
        return pairing_abort(p, PIGEON_ERR_STATE);
    }
    return PIGEON_OK;
}

int pigeon_pairing_read_message2(pigeon_pairing *p)
{
    if (!p) return PIGEON_ERR;
    if (p->aborted) return PIGEON_ERR_ABORTED;
    if (p->role != PIGEON_PAIRING_ROLE_INITIATOR ||
        p->initiator_fsm.state != PIGEON_INITIATOR_AWAITING_MESSAGE2) {
        return PIGEON_ERR_STATE;
    }
    uint8_t frame[PAIR_FRAME_CAP];
    size_t n = 0;
    int rv = pairing_recv(p, frame, &n);
    if (rv != PIGEON_OK) return pairing_abort(p, rv == PIGEON_ERR_SESSION_LOST ? PIGEON_ERR_HANDSHAKE : rv);
    if (n != PAIR_MESSAGE2_LEN) return pairing_abort(p, PIGEON_ERR_HANDSHAKE);

    size_t payload_len = 0;
    if (pigeon_noise_read_message2(p->hs, p->psk, frame, n, p->pairing_secret,
                                   sizeof(p->pairing_secret), &payload_len) != PIGEON_NOISE_OK ||
        payload_len != PAIR_SECRET_LEN) {
        return pairing_abort(p, PIGEON_ERR_HANDSHAKE);
    }
    // The peer is the token's responder static key, which the handshake
    // just authenticated.
    memcpy(p->peer_static, p->token->responder_static, PIGEON_NOISE_KEY_LEN);
    rv = pairing_finish_handshake(p);
    if (rv != PIGEON_OK) return pairing_abort(p, rv);

    // The confirm record, before anything else (section 7).
    uint8_t confirm[PAIR_CONFIRM_LEN];
    if (pigeon_record_seal(&p->send, PIGEON_RECORD_TYPE_DATA, NULL, 0,
                           confirm, sizeof(confirm), &n) != PIGEON_RECORD_OK) {
        return pairing_abort(p, PIGEON_ERR);
    }
    if (pairing_send(p, confirm, n) != PIGEON_OK) return pairing_abort(p, PIGEON_ERR);
    if (pigeon_pair_driver_initiator_on_message2(&p->initiator_fsm) != 0) {
        return pairing_abort(p, PIGEON_ERR_STATE);
    }
    p->handshake_done = true;
    pairing_deadline(p, 0, 0); // the verdicts wait on people, not the network
    return PIGEON_OK;
}

int pigeon_pairing_read_confirm(pigeon_pairing *p)
{
    if (!p) return PIGEON_ERR;
    if (p->aborted) return PIGEON_ERR_ABORTED;
    if (p->role != PIGEON_PAIRING_ROLE_RESPONDER ||
        p->responder_fsm.state != PIGEON_RESPONDER_AWAITING_CONFIRM) {
        return PIGEON_ERR_STATE;
    }
    uint8_t frame[PAIR_FRAME_CAP];
    size_t n = 0;
    int rv = pairing_recv(p, frame, &n);
    if (rv != PIGEON_OK) return pairing_abort(p, rv == PIGEON_ERR_SESSION_LOST ? PIGEON_ERR_HANDSHAKE : rv);
    if (n != PAIR_CONFIRM_LEN) return pairing_abort(p, PIGEON_ERR_HANDSHAKE);

    uint8_t type = 0;
    size_t plain_len = 0;
    uint8_t plain[1];
    if (pigeon_record_open(&p->recv, frame, n, &type, plain, sizeof(plain), &plain_len) !=
            PIGEON_RECORD_OK ||
        type != PIGEON_RECORD_TYPE_DATA || plain_len != 0) {
        return pairing_abort(p, PIGEON_ERR_HANDSHAKE);
    }
    // Only now does this handshake use up the token (section 8.4).
    rv = token_consume(p->token);
    if (rv != PIGEON_OK) return pairing_abort(p, rv);
    if (pigeon_pair_driver_responder_on_confirm(&p->responder_fsm) != 0) {
        return pairing_abort(p, PIGEON_ERR_STATE);
    }
    p->handshake_done = true;
    pairing_deadline(p, 0, 0); // the verdicts wait on people, not the network
    pairing_clear_expiry(p);
    return PIGEON_OK;
}

int pigeon_pairing_handshake(pigeon_pairing *p)
{
    if (!p) return PIGEON_ERR;
    int rv;
    if (p->role == PIGEON_PAIRING_ROLE_INITIATOR) {
        rv = pigeon_pairing_write_message1(p);
        if (rv == PIGEON_OK) rv = pigeon_pairing_read_message2(p);
    } else {
        rv = pigeon_pairing_read_message1(p);
        if (rv == PIGEON_OK) rv = pigeon_pairing_read_confirm(p);
    }
    return rv;
}

int pigeon_pairing_code(const pigeon_pairing *p, char out[PIGEON_PAIRING_CODE_LEN + 1])
{
    if (!p || !out) return PIGEON_ERR;
    if (p->aborted) return PIGEON_ERR_ABORTED;
    if (!p->handshake_done) return PIGEON_ERR_STATE;
    memcpy(out, p->code, PIGEON_PAIRING_CODE_LEN + 1);
    return PIGEON_OK;
}

int pigeon_pairing_peer_static(const pigeon_pairing *p, uint8_t out[PIGEON_NOISE_KEY_LEN])
{
    if (!p || !out) return PIGEON_ERR;
    if (p->aborted) return PIGEON_ERR_ABORTED;
    if (!p->handshake_done) return PIGEON_ERR_STATE;
    memcpy(out, p->peer_static, PIGEON_NOISE_KEY_LEN);
    return PIGEON_OK;
}

static int fsm_user_verdict(pigeon_pairing *p, bool accept)
{
    return p->role == PIGEON_PAIRING_ROLE_RESPONDER
               ? pigeon_pair_driver_responder_user_verdict(&p->responder_fsm, accept)
               : pigeon_pair_driver_initiator_user_verdict(&p->initiator_fsm, accept);
}

static int fsm_peer_verdict(pigeon_pairing *p, bool accept)
{
    return p->role == PIGEON_PAIRING_ROLE_RESPONDER
               ? pigeon_pair_driver_responder_peer_verdict(&p->responder_fsm, accept)
               : pigeon_pair_driver_initiator_peer_verdict(&p->initiator_fsm, accept);
}

int pigeon_pairing_send_verdict(pigeon_pairing *p, bool accept)
{
    if (!p) return PIGEON_ERR;
    if (p->aborted) return PIGEON_ERR_ABORTED;
    if (!p->handshake_done || p->verdict_sent) return PIGEON_ERR_STATE;
    uint8_t verdict = accept ? PAIR_VERDICT_ACCEPT : PAIR_VERDICT_REJECT;
    uint8_t rec[PAIR_VERDICT_RECORD_LEN];
    size_t n = 0;
    if (pigeon_record_seal(&p->send, PIGEON_RECORD_TYPE_DATA, &verdict, sizeof(verdict),
                           rec, sizeof(rec), &n) != PIGEON_RECORD_OK) {
        return pairing_abort(p, PIGEON_ERR);
    }
    if (pairing_send(p, rec, n) != PIGEON_OK) return pairing_abort(p, PIGEON_ERR);
    if (fsm_user_verdict(p, accept) != 0) return pairing_abort(p, PIGEON_ERR_STATE);
    p->verdict_sent = true;
    p->local_accept = accept;
    if (!accept) {
        // Nothing will be stored; the pairing secret is no longer needed.
        sodium_memzero(p->pairing_secret, sizeof(p->pairing_secret));
    }
    return PIGEON_OK;
}

int pigeon_pairing_read_verdict(pigeon_pairing *p)
{
    if (!p) return PIGEON_ERR;
    if (p->aborted) return PIGEON_ERR_ABORTED;
    if (!p->verdict_sent || p->peer_verdict_read) return PIGEON_ERR_STATE;

    uint8_t frame[PAIR_FRAME_CAP];
    size_t n = 0;
    int rv = pairing_recv(p, frame, &n);
    if (rv != PIGEON_OK) return pairing_abort(p, rv);
    uint8_t type = 0;
    uint8_t verdict = 0;
    size_t plain_len = 0;
    int orv = pigeon_record_open(&p->recv, frame, n, &type, &verdict, sizeof(verdict), &plain_len);
    if (orv == PIGEON_RECORD_ERR_AUTH) return pairing_abort(p, PIGEON_ERR_AUTH);
    // Anything but one data record holding 0x00 or 0x01 aborts (section 8.6).
    if (orv != PIGEON_RECORD_OK || type != PIGEON_RECORD_TYPE_DATA ||
        plain_len != PAIR_VERDICT_LEN ||
        (verdict != PAIR_VERDICT_ACCEPT && verdict != PAIR_VERDICT_REJECT)) {
        return pairing_abort(p, PIGEON_ERR_PROTOCOL);
    }
    bool peer_accept = verdict == PAIR_VERDICT_ACCEPT;
    p->peer_verdict_read = true;
    // After a local reject the machine is already Rejected (terminal);
    // the peer's verdict is read only to keep the stream in order.
    if (!p->local_accept) return PIGEON_ERR_REJECTED;
    if (fsm_peer_verdict(p, peer_accept) != 0) return pairing_abort(p, PIGEON_ERR_STATE);
    if (!peer_accept) {
        sodium_memzero(p->pairing_secret, sizeof(p->pairing_secret));
        return PIGEON_ERR_REJECTED;
    }
    p->paired = true;
    return PIGEON_OK;
}

int pigeon_pairing_close(pigeon_pairing *p)
{
    if (!p) return PIGEON_ERR;
    if (p->aborted) return PIGEON_ERR_ABORTED;
    if (!p->verdict_sent || p->close_sent) return PIGEON_ERR_STATE;
    uint8_t rec[PAIR_CLOSE_LEN];
    size_t n = 0;
    if (pigeon_record_seal(&p->send, PIGEON_RECORD_TYPE_CLOSE, NULL, 0,
                           rec, sizeof(rec), &n) != PIGEON_RECORD_OK ||
        pairing_send(p, rec, n) != PIGEON_OK) {
        return PIGEON_ERR;
    }
    p->close_sent = true;
    return PIGEON_OK;
}

int pigeon_pairing_await_close(pigeon_pairing *p)
{
    if (!p) return PIGEON_ERR;
    if (p->aborted) return PIGEON_ERR_ABORTED;
    if (!p->verdict_sent) return PIGEON_ERR_STATE;
    uint8_t frame[PAIR_FRAME_CAP];
    size_t n = 0;
    int rv = pairing_recv(p, frame, &n);
    if (rv != PIGEON_OK) return rv;
    uint8_t type = 0;
    size_t plain_len = 0;
    uint8_t plain[1];
    int orv = pigeon_record_open(&p->recv, frame, n, &type, plain, sizeof(plain), &plain_len);
    if (orv == PIGEON_RECORD_ERR_AUTH) return PIGEON_ERR_AUTH;
    if (orv != PIGEON_RECORD_OK || type != PIGEON_RECORD_TYPE_CLOSE || plain_len != 0) {
        return PIGEON_ERR_PROTOCOL;
    }
    return PIGEON_OK;
}

int pigeon_pairing_finish(pigeon_pairing *p, bool accept, pigeon_pairing_record *out)
{
    if (!p) return PIGEON_ERR;
    if (out) memset(out, 0, sizeof(*out));
    int rv = pigeon_pairing_send_verdict(p, accept);
    if (rv != PIGEON_OK) return rv;
    if (!accept) {
        // A reject decides the outcome now; the close may follow at once.
        (void)pigeon_pairing_close(p);
    }
    // The peer's verdict comes next on the stream either way. After a
    // local reject the read only keeps the exchange in order (and fails
    // harmlessly when the peer gives up first): the outcome is fixed.
    int peer = pigeon_pairing_read_verdict(p);
    if (accept) {
        rv = peer;
        if (rv != PIGEON_OK && rv != PIGEON_ERR_REJECTED) return rv;
    } else {
        rv = PIGEON_ERR_REJECTED;
    }

    // Both verdicts are known, so the close exchange is best effort
    // (section 8.6). The stream ends only after the peer's close record
    // has arrived: once either primary stream ends the relay keeps the
    // bridge up only for a bounded drain, and a peer that closes early
    // could still lose a verdict in flight.
    // A rejecting side therefore waits until the peer, once its own
    // user has decided, has read the reject and closed; the transport's
    // deadline bounds that wait.
    (void)pigeon_pairing_close(p);
    (void)pigeon_pairing_await_close(p);
    if (p->transport.close_stream) {
        (void)p->transport.close_stream(p->transport.userdata, p->primary);
    }
    if (rv == PIGEON_OK && out) rv = pigeon_pairing_get_record(p, out);
    return rv;
}

int pigeon_pairing_get_record(const pigeon_pairing *p, pigeon_pairing_record *out)
{
    if (!p || !out) return PIGEON_ERR;
    memset(out, 0, sizeof(*out));
    if (p->aborted) return PIGEON_ERR_ABORTED;
    if (!p->paired) return PIGEON_ERR_STATE;
    out->role = p->role;
    memcpy(out->local_static_public, p->local_static, PIGEON_NOISE_KEY_LEN);
    memcpy(out->peer_static_public, p->peer_static, PIGEON_NOISE_KEY_LEN);
    // Computed from the authenticated static key, never read from the
    // wire (section 3).
    if (pigeon_instance_id_from_public_key(p->peer_static, out->peer_instance_id,
                                           sizeof(out->peer_instance_id)) != 0) {
        pigeon_pairing_record_wipe(out);
        return PIGEON_ERR;
    }
    memcpy(out->pairing_secret, p->pairing_secret, PAIR_SECRET_LEN);
    memcpy(out->relay_url, p->relay_url, sizeof(out->relay_url));
    return PIGEON_OK;
}

bool pigeon_pairing_aborted(const pigeon_pairing *p)
{
    return !p || p->aborted;
}

void pigeon_pairing_free(pigeon_pairing *p)
{
    if (!p) return;
    pigeon_noise_handshake_free(p->hs);
    sodium_memzero(p, sizeof(*p));
    free(p);
}

// --- Connect admission (🎯T97.7, section 5.5) ---

int pigeon_pairing_admit_check(void *userdata,
                               const uint8_t challenge[PIGEON_ADMIT_CHALLENGE_LEN],
                               const uint8_t *message1, size_t message1_len)
{
    const pigeon_pairing_admit_args *a = (const pigeon_pairing_admit_args *)userdata;
    if (!a || !a->token || !a->identity || !a->identity->dh || !challenge || !message1) {
        return PIGEON_ERR;
    }
    if (sodium_memcmp(a->token->responder_static, a->identity->public_key, PIGEON_NOISE_KEY_LEN) != 0) {
        return PIGEON_ERR;
    }
    // The exact length is checked before any DH (section 6.7).
    if (message1_len != PAIR_MESSAGE1_LEN) return PIGEON_ERR_HANDSHAKE;
    // The ceremony must be open: psk unconsumed, token unexpired.
    if (pigeon_pairing_token_expired(a->token, pairing_now())) return PIGEON_ERR_TOKEN_EXPIRED;
    if (pigeon_pairing_token_used(a->token)) return PIGEON_ERR_TOKEN_USED;
    if (sodium_init() < 0) return PIGEON_ERR;

    uint8_t prologue[PAIR_PROLOGUE_MAX];
    size_t prologue_len = pairing_prologue(a->token->relay_instance_id, prologue);
    pigeon_noise_handshake *hs = NULL;
    if (pigeon_noise_responder_new_with_static(&hs, a->identity, prologue, prologue_len) !=
        PIGEON_NOISE_OK) {
        return PIGEON_ERR;
    }
    // The responder's message 1 processing, as a pure check: the psk is
    // not needed until message 2, and nothing is written.
    uint8_t payload[PAIR_CHALLENGE_LEN];
    size_t payload_len = 0;
    int nrv = pigeon_noise_read_message1(hs, message1, message1_len, payload, sizeof(payload),
                                         &payload_len);
    pigeon_noise_handshake_free(hs);
    bool ok = nrv == PIGEON_NOISE_OK && payload_len == PAIR_CHALLENGE_LEN &&
              sodium_memcmp(payload, challenge, PAIR_CHALLENGE_LEN) == 0;
    sodium_memzero(payload, sizeof(payload));
    return ok ? PIGEON_OK : PIGEON_ERR_HANDSHAKE;
}
