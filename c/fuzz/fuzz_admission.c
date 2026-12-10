// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Connect admission (docs/protocol-v2.md section 5.5): the backend's
// stateless checks on an admit request, and the loop that serves admit
// requests on a register control stream.
//
// Input: [mode u8][R: 32 bytes][rest]. Mode bit 0 picks the check (0 =
// pigeon_session_admit_check, 1 = pigeon_pairing_admit_check); bit 1
// feeds rest as message 1 directly (0) or as a transport script whose
// primary-stream frames are admit requests for pigeon_admission_serve
// (1); bit 2 makes the session lookup find no record. Under the identity
// cipher the fuzzer can reach the R comparison and the lookup.

#include "fuzz_common.h"

#include "pigeon/connect.h"
#include "pigeon/pairing.h"

#define FUZZ_SEED_RESPONDER 0x40

static pigeon_keypair g_responder;
static pigeon_pairing_token *g_token;
static uint8_t g_secret[32];
static bool g_no_record;

// A record for any key, unless the mode says there is none.
static int fuzz_lookup(void *ud, const uint8_t peer_static[32], pigeon_pairing_record *out)
{
    (void)ud;
    if (g_no_record) return -1;
    memset(out, 0, sizeof(*out));
    out->role = PIGEON_PAIRING_ROLE_RESPONDER;
    memcpy(out->local_static_public, g_responder.public_key, 32);
    memcpy(out->peer_static_public, peer_static, 32);
    memcpy(out->pairing_secret, g_secret, 32);
    return pigeon_instance_id_from_public_key(peer_static, out->peer_instance_id,
                                              sizeof(out->peer_instance_id));
}

int LLVMFuzzerInitialize(int *argc, char ***argv)
{
    (void)argc; (void)argv;
    if (sodium_init() < 0) abort();
    fuzz_keypair(&g_responder, FUZZ_SEED_RESPONDER);
    memset(g_secret, 0x5a, sizeof(g_secret));
    pigeon_pairing_token_args ta = {
        .responder_static_public = g_responder.public_key,
        .relay_instance_id = "0123456789abcdef0123456789abcdef",
        .relay_url = "https://relay.example",
        .expiry = UINT64_MAX / 2,
    };
    if (pigeon_pairing_token_new(&ta, &g_token) != PIGEON_OK) abort();
    return 0;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    fuzz_cursor c = {data, size, 0};
    uint8_t mode = fc_u8(&c);
    size_t got = 0;
    const uint8_t *r = fc_take(&c, PIGEON_ADMIT_CHALLENGE_LEN, &got);
    if (got != PIGEON_ADMIT_CHALLENGE_LEN) return 0;
    g_no_record = (mode & 4) != 0;

    pigeon_noise_static_key key;
    pigeon_noise_static_key_from_keypair(&key, &g_responder);
    pigeon_session_admit_args sa = {.identity = &key, .lookup = fuzz_lookup};
    pigeon_pairing_admit_args pa = {.token = g_token, .identity = &key};
    pigeon_admit_fn check = (mode & 1) ? pigeon_pairing_admit_check : pigeon_session_admit_check;
    void *args = (mode & 1) ? (void *)&pa : (void *)&sa;

    if ((mode & 2) == 0) {
        size_t n = fc_left(&c);
        const uint8_t *m = fc_take(&c, n, &got);
        int rv = check(args, r, m, got);
        // Only a message 1 of the purpose's exact length can be admitted.
        if (rv == PIGEON_OK) {
            FUZZ_ASSERT((mode & 1) ? got == 128 : (got >= 129 && got <= 257));
        }
        return 0;
    }

    static fuzz_transport ft;
    ft_parse(&ft, &c);
    pigeon_transport vt;
    ft_vtable(&vt, &ft);
    int rv = pigeon_admission_serve(&vt, (pigeon_stream_handle *)&ft.primary, check, args);
    FUZZ_ASSERT(rv == PIGEON_OK || rv == PIGEON_ERR);
    // Every answer is a 9-byte verdict.
    FUZZ_ASSERT(ft.sent_bytes == ft.sent_frames * PIGEON_ADMIT_VERDICT_LEN);
    return 0;
}
