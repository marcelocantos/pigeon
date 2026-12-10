// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// The v2 session handshake (docs/protocol-v2.md sections 6, 7 and 10)
// through the real state code, as either side, on a scripted transport
// fed from the input; then the session's streams, datagrams and primary
// close (sections 11-13) on whatever the script carries after it.
//
// Input: [mode u8] then the transport script (fuzz_common.h). Mode bit 0
// picks the side (0 = responder, reading message 1 and the confirm
// record; 1 = initiator, reading message 2); the other bits steer the
// post-handshake driver.

#include "fuzz_common.h"

#include "pigeon/connect.h"
#include "pigeon/pairing.h"

#define FUZZ_SEED_INITIATOR 0x10
#define FUZZ_SEED_RESPONDER 0x40

static pigeon_keypair g_initiator, g_responder;
static uint8_t g_secret[32];

// The responder's lookup finds a record for any key: under the identity
// cipher the fuzzer chooses the initiator's static key, and a record for
// it lets the input reach the confirm record and the session.
static int fuzz_lookup(void *ud, const uint8_t peer_static[32], pigeon_pairing_record *out)
{
    (void)ud;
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
    fuzz_keypair(&g_initiator, FUZZ_SEED_INITIATOR);
    fuzz_keypair(&g_responder, FUZZ_SEED_RESPONDER);
    memset(g_secret, 0x5a, sizeof(g_secret));
    return 0;
}

// The relay's admission challenge for the initiator (any 32 bytes: the
// responder skips it, and the relay's check is not in this harness).
static const uint8_t k_fuzz_challenge[PIGEON_ADMIT_CHALLENGE_LEN] = {0x52};

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    fuzz_cursor c = {data, size, 0};
    uint8_t mode = fc_u8(&c);
    static fuzz_transport ft;
    ft_parse(&ft, &c);
    pigeon_transport vt;
    ft_vtable(&vt, &ft);

    pigeon_noise_static_key key;
    pigeon_session_handshake_args a = {
        .transport = &vt,
        .primary = (pigeon_stream_handle *)&ft.primary,
        .datagrams = k_fuzz_datagrams,
        .datagram_count = FUZZ_DG_COUNT,
    };
    pigeon_pairing_record rec;
    pigeon_session *s = NULL;
    int rv;
    if ((mode & 1) == 0) {
        pigeon_noise_static_key_from_keypair(&key, &g_responder);
        a.identity = &key;
        a.lookup = fuzz_lookup;
        rv = pigeon_session_accept(&a, &s);
    } else {
        memset(&rec, 0, sizeof(rec));
        rec.role = PIGEON_PAIRING_ROLE_INITIATOR;
        memcpy(rec.local_static_public, g_initiator.public_key, 32);
        memcpy(rec.peer_static_public, g_responder.public_key, 32);
        memcpy(rec.pairing_secret, g_secret, 32);
        if (pigeon_instance_id_from_public_key(g_responder.public_key, rec.peer_instance_id,
                                               sizeof(rec.peer_instance_id)) != 0) {
            abort();
        }
        pigeon_noise_static_key_from_keypair(&key, &g_initiator);
        a.identity = &key;
        a.record = &rec;
        a.route = (mode & 2) ? "svc" : NULL;
        a.challenge = k_fuzz_challenge; // the relay's R (section 5.5)
        rv = pigeon_session_connect(&a, &s);
    }
    if (rv == PIGEON_OK) {
        FUZZ_ASSERT(s != NULL);
        FUZZ_ASSERT(pigeon_session_route(s) != NULL);
        FUZZ_ASSERT(strlen(pigeon_session_peer_instance_id(s)) == PIGEON_INSTANCE_ID_LEN);
        fuzz_drive_session(s, (uint8_t)(mode >> 1));
        pigeon_session_free(s);
    } else {
        FUZZ_ASSERT(s == NULL);
    }
    return 0;
}
