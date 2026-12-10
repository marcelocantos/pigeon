// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Every generated wire decoder in c/src/wire_gen.c (protocol/
// wireformats.yaml: the relay greeting) and the uvarint decoder, plus the
// generated pairing and session machines (their inputs are enum values,
// not bytes, so they are fed arbitrary integers).
//
// Input: [mode u8][output capacity u8][bytes]. Mode % 4: 0 = uvarint,
// 1 = relay greeting, 2 = machines, 3 = frame header. The capacity bounds the
// decoders' output buffers so short buffers are exercised. Each decode
// that succeeds is checked for consistency (lengths within the input and
// the buffer, NUL termination, a value round trip through the encoder).

#include "fuzz_common.h"

#include "pigeon/pairing_driver_fsm.h"

#define FUZZ_FRAME_BUF 4096

int LLVMFuzzerInitialize(int *argc, char ***argv)
{
    (void)argc; (void)argv;
    return 0;
}

static void uvarint(const uint8_t *in, size_t len)
{
    uint64_t v = 0;
    int n = pigeon_uvarint_decode(in, len, &v);
    FUZZ_ASSERT(n >= -1 && n <= PIGEON_MAX_VARINT_LEN && (size_t)(n > 0 ? n : 0) <= len);
    if (n > 0) {
        uint8_t enc[PIGEON_MAX_VARINT_LEN];
        int m = pigeon_uvarint_encode(v, enc, sizeof(enc));
        FUZZ_ASSERT(m > 0 && m <= n);
        uint64_t w = 0;
        FUZZ_ASSERT(pigeon_uvarint_decode(enc, (size_t)m, &w) == m && w == v);
    }
}

static void relay_greeting(const uint8_t *in, size_t len, size_t cap)
{
    char *id = (char *)malloc(cap > 0 ? cap : 1);
    char *token = (char *)malloc(cap > 0 ? cap : 1);
    if (!id || !token) abort();
    pigeon_wire_relay_greeting_variant variant = RELAY_GREETING_UNKNOWN;
    size_t id_len = 0, token_len = 0;
    int n = pigeon_wire_relay_greeting_decode(in, len, &variant, id, cap, &id_len,
                                              token, cap, &token_len);
    if (n >= 0) {
        FUZZ_ASSERT((size_t)n == len && variant != RELAY_GREETING_UNKNOWN);
        FUZZ_ASSERT(id_len <= len && token_len <= len);
        if (id_len > 0) FUZZ_ASSERT(id_len < cap && id[id_len] == '\0');
        if (token_len > 0) FUZZ_ASSERT(token_len < cap && token[token_len] == '\0');
    }
    free(id);
    free(token);
}

// The generated machines take enum values; feed them every integer the
// input names, including out-of-range ones a caller could pass.
static void machines(const uint8_t *in, size_t len)
{
    pigeon_responder_machine r;
    pigeon_initiator_machine i;
    pigeon_backend_machine b;
    pigeon_client_machine c;
    pigeon_relay_machine y;
    pigeon_responder_machine_init(&r);
    pigeon_initiator_machine_init(&i);
    pigeon_backend_machine_init(&b);
    pigeon_client_machine_init(&c);
    pigeon_relay_machine_init(&y);
    for (size_t k = 0; k + 1 < len; k += 2) {
        int v = (int)(int8_t)in[k + 1];
        switch (in[k] % 10) {
        case 0: (void)pigeon_responder_handle_message(&r, (pairing_ceremony_msg_type)v); break;
        case 1: (void)pigeon_responder_step(&r, (pairing_ceremony_event_id)v); break;
        case 2: (void)pigeon_initiator_handle_message(&i, (pairing_ceremony_msg_type)v); break;
        case 3: (void)pigeon_initiator_step(&i, (pairing_ceremony_event_id)v); break;
        case 4: (void)pigeon_backend_handle_message(&b, (session_msg_type)v); break;
        case 5: (void)pigeon_backend_step(&b, (session_event_id)v); break;
        case 6: (void)pigeon_client_handle_message(&c, (session_msg_type)v); break;
        case 7: (void)pigeon_client_step(&c, (session_event_id)v); break;
        case 8: (void)pigeon_relay_handle_message(&y, (session_msg_type)v); break;
        default: (void)pigeon_relay_step(&y, (session_event_id)v); break;
        }
        FUZZ_ASSERT((int)r.state >= 0 && r.state < PIGEON_RESPONDER_STATE_COUNT);
        FUZZ_ASSERT((int)i.state >= 0 && i.state < PIGEON_INITIATOR_STATE_COUNT);
        FUZZ_ASSERT((int)b.state >= 0 && b.state < PIGEON_BACKEND_STATE_COUNT);
        FUZZ_ASSERT((int)c.state >= 0 && c.state < PIGEON_CLIENT_STATE_COUNT);
        FUZZ_ASSERT((int)y.state >= 0 && y.state < PIGEON_RELAY_STATE_COUNT);
    }
    // The pairing driver steps the machines through their wire order.
    pigeon_responder_machine dr;
    pigeon_initiator_machine di;
    pigeon_responder_machine_init(&dr);
    pigeon_initiator_machine_init(&di);
    for (size_t k = 0; k < len; k++) {
        bool accept = (in[k] & 0x10) != 0;
        switch (in[k] % 12) {
        case 0: (void)pigeon_pair_driver_responder_setup(&dr); break;
        case 1: (void)pigeon_pair_driver_responder_on_message1(&dr); break;
        case 2: (void)pigeon_pair_driver_responder_on_confirm(&dr); break;
        case 3: (void)pigeon_pair_driver_responder_user_verdict(&dr, accept); break;
        case 4: (void)pigeon_pair_driver_responder_peer_verdict(&dr, accept); break;
        case 5: (void)pigeon_pair_driver_responder_abort(&dr); break;
        case 6: (void)pigeon_pair_driver_initiator_setup(&di); break;
        case 7: (void)pigeon_pair_driver_initiator_before_message1(&di); break;
        case 8: (void)pigeon_pair_driver_initiator_on_message2(&di); break;
        case 9: (void)pigeon_pair_driver_initiator_user_verdict(&di, accept); break;
        case 10: (void)pigeon_pair_driver_initiator_peer_verdict(&di, accept); break;
        default: (void)pigeon_pair_driver_initiator_abort(&di); break;
        }
    }
}

// The 4-byte big-endian frame length header (section 4) and its encoder.
static void frame_header(const uint8_t *in, size_t len)
{
    if (len < 4) return;
    uint32_t n = pigeon_read_frame_length(in);
    FUZZ_ASSERT(n == (((uint32_t)in[0] << 24) | ((uint32_t)in[1] << 16) |
                      ((uint32_t)in[2] << 8) | (uint32_t)in[3]));
    // A frame the encoder builds reads back as the length it was given.
    uint8_t out[FUZZ_FRAME_BUF];
    size_t pl = len - 4 < sizeof(out) - 4 ? len - 4 : sizeof(out) - 4;
    int w = pigeon_frame_message(in + 4, pl, out, sizeof(out));
    FUZZ_ASSERT(w == (int)(pl + 4) && pigeon_read_frame_length(out) == (uint32_t)pl);
    FUZZ_ASSERT(memcmp(out + 4, in + 4, pl) == 0);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size < 2) return 0;
    uint8_t mode = data[0];
    size_t cap = data[1];
    size_t len = size - 2;
    uint8_t *in = (uint8_t *)malloc(len > 0 ? len : 1);
    if (!in) abort();
    if (len > 0) memcpy(in, data + 2, len);
    switch (mode % 4) {
    case 0: uvarint(in, len); break;
    case 1: relay_greeting(in, len, cap); break;
    case 2: machines(in, len); break;
    default: frame_header(in, len); break;
    }
    free(in);
    return 0;
}
