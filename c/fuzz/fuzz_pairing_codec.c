// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Pairing token decode (binary and base64url text, docs/protocol-v2.md
// section 8.2) and stored pairing record decode (section 9).
//
// Input: [mode u8][bytes]. Mode % 3: 0 = binary token, 1 = token text,
// 2 = stored record. Each decoder is strict (exact lengths, canonical
// encodings, no trailing bytes), so a successful decode must re-encode
// to exactly the input: that round trip is checked, not just memory
// safety.

#include "fuzz_common.h"

#include "pigeon/pairing.h"

// Offset of the local static key in a stored record (section 9): the
// harness decodes with the key the record names, so the check passes
// and the rest of the decoder is reached.
#define FUZZ_RECORD_LOCAL_OFFSET 5

int LLVMFuzzerInitialize(int *argc, char ***argv)
{
    (void)argc; (void)argv;
    if (sodium_init() < 0) abort();
    return 0;
}

static void token_binary(const uint8_t *in, size_t len)
{
    pigeon_pairing_token *t = NULL;
    int rv = pigeon_pairing_token_decode(in, len, &t);
    if (rv != PIGEON_OK) {
        FUZZ_ASSERT(t == NULL);
        return;
    }
    uint8_t out[PIGEON_PAIRING_TOKEN_MAX_LEN];
    size_t n = 0;
    FUZZ_ASSERT(pigeon_pairing_token_encode(t, out, sizeof(out), &n) == PIGEON_OK);
    FUZZ_ASSERT(n == len && memcmp(out, in, len) == 0);
    FUZZ_ASSERT(strlen(pigeon_pairing_token_relay_instance_id(t)) <= PIGEON_PAIRING_RELAY_ID_MAX);
    FUZZ_ASSERT(strlen(pigeon_pairing_token_relay_url(t)) <= PIGEON_PAIRING_RELAY_URL_MAX);
    char text[PIGEON_PAIRING_TOKEN_TEXT_CAP];
    FUZZ_ASSERT(pigeon_pairing_token_encode_text(t, text, sizeof(text)) == PIGEON_OK);
    pigeon_pairing_token *u = NULL;
    FUZZ_ASSERT(pigeon_pairing_token_decode_text(text, strlen(text), &u) == PIGEON_OK);
    pigeon_pairing_token_free(u);
    pigeon_pairing_token_free(t);
}

static void token_text(const uint8_t *in, size_t len)
{
    // A heap copy without a NUL, so ASan sees any read past the end.
    char *text = (char *)malloc(len > 0 ? len : 1);
    if (!text) abort();
    if (len > 0) memcpy(text, in, len);
    pigeon_pairing_token *t = NULL;
    int rv = pigeon_pairing_token_decode_text(text, len, &t);
    if (rv == PIGEON_OK) {
        char out[PIGEON_PAIRING_TOKEN_TEXT_CAP];
        FUZZ_ASSERT(pigeon_pairing_token_encode_text(t, out, sizeof(out)) == PIGEON_OK);
        FUZZ_ASSERT(strlen(out) == len && memcmp(out, text, len) == 0);
        pigeon_pairing_token_free(t);
    } else {
        FUZZ_ASSERT(t == NULL);
    }
    free(text);
}

static void record(const uint8_t *in, size_t len)
{
    uint8_t local[32] = {0};
    if (len >= FUZZ_RECORD_LOCAL_OFFSET + sizeof(local)) {
        memcpy(local, in + FUZZ_RECORD_LOCAL_OFFSET, sizeof(local));
    }
    pigeon_pairing_record r;
    int rv = pigeon_pairing_record_decode(in, len, local, &r);
    if (rv != PIGEON_OK) return;
    FUZZ_ASSERT(r.role == PIGEON_PAIRING_ROLE_INITIATOR || r.role == PIGEON_PAIRING_ROLE_RESPONDER);
    FUZZ_ASSERT(strlen(r.peer_instance_id) == PIGEON_INSTANCE_ID_LEN);
    uint8_t out[PIGEON_PAIRING_RECORD_MAX_LEN];
    size_t n = 0;
    FUZZ_ASSERT(pigeon_pairing_record_encode(&r, out, sizeof(out), &n) == PIGEON_OK);
    FUZZ_ASSERT(n == len && memcmp(out, in, len) == 0);
    pigeon_pairing_record_wipe(&r);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size < 1) return 0;
    uint8_t mode = data[0];
    size_t len = size - 1;
    uint8_t *in = (uint8_t *)malloc(len > 0 ? len : 1);
    if (!in) abort();
    if (len > 0) memcpy(in, data + 1, len);
    switch (mode % 3) {
    case 0: token_binary(in, len); break;
    case 1: token_text(in, len); break;
    default: record(in, len); break;
    }
    free(in);
    return 0;
}
