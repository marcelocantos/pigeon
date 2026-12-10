// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// The v2 pairing ceremony (docs/protocol-v2.md sections 6-9, 11.4)
// through the real state code, as either side, on a scripted transport
// fed from the input: message 1 or 2, the confirm record, verdicts and
// the close exchange.
//
// Input: [mode u8] then the transport script (fuzz_common.h). Bit 0 picks
// the side (0 = responder, 1 = initiator); bit 1 is this side's verdict;
// bit 2 runs the step calls instead of pigeon_pairing_finish.

#include "fuzz_common.h"

#include "pigeon/pairing.h"

#include <time.h>

#define FUZZ_SEED_INITIATOR 0x10
#define FUZZ_SEED_RESPONDER 0x40
#define FUZZ_TOKEN_LIFETIME_S 3600

static pigeon_keypair g_initiator, g_responder;
static uint8_t g_token[PIGEON_PAIRING_TOKEN_MAX_LEN];
static size_t g_token_len;

int LLVMFuzzerInitialize(int *argc, char ***argv)
{
    (void)argc; (void)argv;
    if (sodium_init() < 0) abort();
    fuzz_keypair(&g_initiator, FUZZ_SEED_INITIATOR);
    fuzz_keypair(&g_responder, FUZZ_SEED_RESPONDER);
    // A token the initiator decodes each run. Its expiry is an hour past
    // the harness start; runs are far shorter.
    pigeon_pairing_token *t = NULL;
    pigeon_pairing_token_args ta = {
        .responder_static_public = g_responder.public_key,
        .relay_instance_id = "P",
        .relay_url = "https://relay.example",
        .expiry = (uint64_t)time(NULL) + FUZZ_TOKEN_LIFETIME_S,
    };
    if (pigeon_pairing_token_new(&ta, &t) != PIGEON_OK ||
        pigeon_pairing_token_encode(t, g_token, sizeof(g_token), &g_token_len) != PIGEON_OK) {
        abort();
    }
    pigeon_pairing_token_free(t);
    return 0;
}

// The relay's admission challenge for the initiator (section 5.5).
static const uint8_t k_fuzz_challenge[PIGEON_ADMIT_CHALLENGE_LEN] = {0x52};

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    fuzz_cursor c = {data, size, 0};
    uint8_t mode = fc_u8(&c);
    static fuzz_transport ft;
    ft_parse(&ft, &c);
    pigeon_transport vt;
    ft_vtable(&vt, &ft);

    bool initiator = (mode & 1) != 0;
    bool accept = (mode & 2) != 0;
    pigeon_pairing_token *token = NULL;
    if (pigeon_pairing_token_decode(g_token, g_token_len, &token) != PIGEON_OK) abort();
    pigeon_noise_static_key key;
    pigeon_noise_static_key_from_keypair(&key, initiator ? &g_initiator : &g_responder);
    pigeon_pairing_args a = {
        .token = token,
        .identity = &key,
        .transport = &vt,
        .primary = (pigeon_stream_handle *)&ft.primary,
        .challenge = k_fuzz_challenge, // the relay's R (section 5.5); the responder ignores it
    };
    pigeon_pairing *p = NULL;
    int rv = initiator ? pigeon_pairing_initiator_new(&a, &p) : pigeon_pairing_responder_new(&a, &p);
    if (rv != PIGEON_OK) abort();

    char code[PIGEON_PAIRING_CODE_LEN + 1];
    FUZZ_ASSERT(pigeon_pairing_code(p, code) == PIGEON_ERR_STATE); // no code before the handshake
    rv = pigeon_pairing_handshake(p);
    if (rv == PIGEON_OK) {
        FUZZ_ASSERT(pigeon_pairing_code(p, code) == PIGEON_OK && strlen(code) == PIGEON_PAIRING_CODE_LEN);
        uint8_t peer[32];
        FUZZ_ASSERT(pigeon_pairing_peer_static(p, peer) == PIGEON_OK);
        pigeon_pairing_record rec;
        if (mode & 4) {
            if (pigeon_pairing_send_verdict(p, accept) == PIGEON_OK) {
                int v = pigeon_pairing_read_verdict(p);
                FUZZ_ASSERT(v != PIGEON_OK || accept); // a local reject never pairs
                (void)pigeon_pairing_close(p);
                (void)pigeon_pairing_await_close(p);
                int g = pigeon_pairing_get_record(p, &rec);
                FUZZ_ASSERT((g == PIGEON_OK) == (v == PIGEON_OK));
            }
        } else {
            int f = pigeon_pairing_finish(p, accept, &rec);
            FUZZ_ASSERT(f != PIGEON_OK || accept);
            if (f == PIGEON_OK) {
                FUZZ_ASSERT(rec.role == (initiator ? PIGEON_PAIRING_ROLE_INITIATOR
                                                   : PIGEON_PAIRING_ROLE_RESPONDER));
                uint8_t enc[PIGEON_PAIRING_RECORD_MAX_LEN];
                size_t n = 0;
                FUZZ_ASSERT(pigeon_pairing_record_encode(&rec, enc, sizeof(enc), &n) == PIGEON_OK);
            }
        }
        pigeon_pairing_record_wipe(&rec);
    } else {
        FUZZ_ASSERT(pigeon_pairing_aborted(p));
        FUZZ_ASSERT(pigeon_pairing_code(p, code) != PIGEON_OK);
    }
    pigeon_pairing_free(p);
    pigeon_pairing_token_free(token);
    return 0;
}
