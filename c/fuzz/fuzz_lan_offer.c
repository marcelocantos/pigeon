// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// The LAN offer parser (c/src/listener_ngtcp2.c, 🎯T94): the hand-written
// JSON reader a client runs on the sealed "pigeon.lan" library stream
// before it dials the address the offer names. The offer comes from the
// peer (authenticated, but a compromised or hostile backend is within
// the threat model), so every byte of it is attacker-chosen. It #includes
// the translation unit for its static parsers; c/src/ngtcp2_transport.c
// is linked beside it.
//
// Input: the offer bytes. A successful parse is checked field by field
// and against a round trip through a canonical encoder, which is how the
// check that the parser accepts exactly what Go's encoding/json emits
// is made differential rather than just memory-safe.

#include "../src/listener_ngtcp2.c"

#include "fuzz_common.h"

int LLVMFuzzerInitialize(int *argc, char ***argv)
{
    (void)argc; (void)argv;
    if (sodium_init() < 0) abort();
    return 0;
}

// Emits {"addr":"..","challenge":"..","cert_hash":".."} with the
// escaping the parser admits. Returns the length, or 0 if the address
// holds a byte the canonical form would need an escape for.
static size_t canonical(const lan_offer *o, char *out, size_t cap)
{
    for (const char *q = o->addr; *q; q++) {
        if (*q == '"' || *q == '\\' || (unsigned char)*q < 0x20) return 0;
    }
    char chal[sodium_base64_ENCODED_LEN(LAN_CHALLENGE_MAX, sodium_base64_VARIANT_ORIGINAL)];
    sodium_bin2base64(chal, sizeof(chal), o->challenge, o->challenge_len,
                      sodium_base64_VARIANT_ORIGINAL);
    char hash[sodium_base64_ENCODED_LEN(PIGEON_LAN_CERT_HASH_LEN, sodium_base64_VARIANT_ORIGINAL)];
    sodium_bin2base64(hash, sizeof(hash), o->cert_hash, sizeof(o->cert_hash),
                      sodium_base64_VARIANT_ORIGINAL);
    int n = o->has_cert_hash
        ? snprintf(out, cap, "{\"addr\":\"%s\",\"challenge\":\"%s\",\"cert_hash\":\"%s\"}", o->addr, chal, hash)
        : snprintf(out, cap, "{\"addr\":\"%s\",\"challenge\":\"%s\"}", o->addr, chal);
    FUZZ_ASSERT(n > 0 && (size_t)n < cap);
    return (size_t)n;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    // A heap copy without a NUL, so ASan sees any read past the end.
    uint8_t *in = (uint8_t *)malloc(size > 0 ? size : 1);
    if (!in) abort();
    if (size > 0) memcpy(in, data, size);

    lan_offer o;
    if (parse_lan_offer(in, size, &o) == 0) {
        FUZZ_ASSERT(memchr(o.addr, '\0', sizeof(o.addr)) != NULL);
        FUZZ_ASSERT(memchr(o.host, '\0', sizeof(o.host)) != NULL);
        FUZZ_ASSERT(memchr(o.port, '\0', sizeof(o.port)) != NULL);
        FUZZ_ASSERT(o.host[0] != '\0' && o.port[0] != '\0');
        for (const char *p = o.port; *p; p++) FUZZ_ASSERT(*p >= '0' && *p <= '9');
        FUZZ_ASSERT(o.challenge_len >= 1 && o.challenge_len <= LAN_CHALLENGE_MAX);
        FUZZ_ASSERT(strlen(o.host) + strlen(o.port) + 1 <= strlen(o.addr) + 2);

        char json[1024];
        size_t jl = canonical(&o, json, sizeof(json));
        if (jl > 0) {
            lan_offer again;
            FUZZ_ASSERT(parse_lan_offer((const uint8_t *)json, jl, &again) == 0);
            FUZZ_ASSERT(strcmp(again.addr, o.addr) == 0 && strcmp(again.host, o.host) == 0 &&
                        strcmp(again.port, o.port) == 0);
            FUZZ_ASSERT(again.challenge_len == o.challenge_len &&
                        memcmp(again.challenge, o.challenge, o.challenge_len) == 0);
            FUZZ_ASSERT(again.has_cert_hash == o.has_cert_hash &&
                        (!o.has_cert_hash || memcmp(again.cert_hash, o.cert_hash, sizeof(o.cert_hash)) == 0));
        }
        // The reply the client sends back names this challenge.
        uint8_t reply[PIGEON_LAN_GREETING_MAX];
        size_t rl = 0;
        int rv = build_lan_verify(&o, "AbCdEf-_09", reply, sizeof(reply), &rl);
        FUZZ_ASSERT(rv == 0 && rl < sizeof(reply) && reply[rl] == '\0');
    }
    free(in);
    return 0;
}
