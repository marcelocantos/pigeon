// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Protocol v1 code kept for the not-yet-migrated v1 callers: the legacy
// single-stream pigeon_ctx API and the v1 datagram framing. Declared in
// the internal v1_internal.h, never in a public header (🎯T73 decision
// 7). Deleted with the rest of v1 by 🎯T73.4-🎯T73.8.

#include "pigeon/pigeon.h"
#include "v1_internal.h"
#include <stdlib.h>
#include <string.h>

void pigeon_init(pigeon_ctx *ctx, const pigeon_transport *transport)
{
    memset(ctx, 0, sizeof(*ctx));
    if (transport) {
        ctx->transport = *transport;
    }
}

int pigeon_send(pigeon_ctx *ctx, const uint8_t *data, size_t len)
{
    if (!ctx->transport.send_stream) return -1;
    if (len > PIGEON_MAX_MSG) return -1;

    const uint8_t *payload = data;
    size_t payload_len = len;

    if (ctx->stream_channel.established) {
        // Encrypt into write_buf+4, leaving room for the 4-byte length prefix.
        // Maximum ciphertext: 8 (seq) + len + 16 (tag).
        if (8 + len + 16 + 4 > sizeof(ctx->write_buf)) return -1;
        int ct_len = pigeon_channel_encrypt(&ctx->stream_channel,
                                            data, len,
                                            ctx->write_buf + 4,
                                            sizeof(ctx->write_buf) - 4);
        if (ct_len < 0) return -1;
        // Write the 4-byte BE length prefix in front of the ciphertext.
        uint32_t ulen = (uint32_t)ct_len;
        ctx->write_buf[0] = (uint8_t)(ulen >> 24);
        ctx->write_buf[1] = (uint8_t)(ulen >> 16);
        ctx->write_buf[2] = (uint8_t)(ulen >> 8);
        ctx->write_buf[3] = (uint8_t)(ulen);
        return ctx->transport.send_stream(ctx->transport.userdata,
                                          ctx->write_buf, (size_t)(4 + ct_len));
    }

    // No encryption: frame plaintext.
    int frame_len = pigeon_frame_message(payload, payload_len,
                                         ctx->write_buf, sizeof(ctx->write_buf));
    if (frame_len < 0) return -1;

    return ctx->transport.send_stream(ctx->transport.userdata,
                                      ctx->write_buf, (size_t)frame_len);
}

int pigeon_recv(pigeon_ctx *ctx, uint8_t *out, size_t out_len)
{
    if (!ctx->transport.recv_stream) return -1;

    // Read 4-byte length prefix.
    uint8_t hdr[4];
    size_t got = 0;
    int err = ctx->transport.recv_stream(ctx->transport.userdata, hdr, 4, &got);
    if (err || got != 4) return -1;

    uint32_t frame_payload_len = pigeon_read_frame_length(hdr);
    if (frame_payload_len > PIGEON_MAX_MSG) return -1;

    if (ctx->stream_channel.established) {
        // Read ciphertext into read_buf, then decrypt into out.
        if (frame_payload_len > sizeof(ctx->read_buf)) return -1;
        got = 0;
        err = ctx->transport.recv_stream(ctx->transport.userdata,
                                         ctx->read_buf, frame_payload_len, &got);
        if (err || got != frame_payload_len) return -1;
        return pigeon_channel_decrypt(&ctx->stream_channel,
                                      ctx->read_buf, frame_payload_len,
                                      out, out_len);
    }

    // No encryption: read plaintext directly into out.
    if (frame_payload_len > out_len) return -1;
    got = 0;
    err = ctx->transport.recv_stream(ctx->transport.userdata, out, frame_payload_len, &got);
    if (err || got != frame_payload_len) return -1;

    return (int)frame_payload_len;
}

int pigeon_send_datagram(pigeon_ctx *ctx, const uint8_t *data, size_t len)
{
    if (!ctx->transport.send_datagram) return -1;

    if (ctx->datagram_channel.established) {
        if (8 + len + 16 > sizeof(ctx->write_buf)) return -1;
        int ct_len = pigeon_channel_encrypt(&ctx->datagram_channel,
                                            data, len,
                                            ctx->write_buf,
                                            sizeof(ctx->write_buf));
        if (ct_len < 0) return -1;
        return ctx->transport.send_datagram(ctx->transport.userdata,
                                            ctx->write_buf, (size_t)ct_len);
    }

    return ctx->transport.send_datagram(ctx->transport.userdata, data, len);
}

int pigeon_recv_datagram(pigeon_ctx *ctx, uint8_t *out, size_t out_len)
{
    if (!ctx->transport.recv_datagram) return -1;

    if (ctx->datagram_channel.established) {
        // Receive into read_buf, then decrypt into out.
        size_t got = 0;
        int err = ctx->transport.recv_datagram(ctx->transport.userdata,
                                               ctx->read_buf, sizeof(ctx->read_buf), &got);
        if (err) return -1;
        return pigeon_channel_decrypt(&ctx->datagram_channel,
                                      ctx->read_buf, got,
                                      out, out_len);
    }

    size_t got = 0;
    int err = ctx->transport.recv_datagram(ctx->transport.userdata, out, out_len, &got);
    if (err) return -1;
    return (int)got;
}

// AEAD-wrapped datagram: wire = AEAD(plaintext). The *plaintext* layout
// is protogen-generated (pigeon_wire_datagram_plaintext_encode); this
// wrapper layers AEAD on top. Under T45 there is no clientTag prefix —
// each session owns its own QUIC pipe, so the pipe is the demux.
int pigeon_encode_datagram(pigeon_channel *ch,
                           uint64_t channel_id,
                           const uint8_t *payload, size_t payload_len,
                           uint8_t *out, size_t out_len)
{
    if (!ch || !ch->established) return -1;
    if (payload_len > PIGEON_MAX_MSG) return -1;

    // Compose the AEAD-plaintext (the protogen byte format) on the
    // heap: a per-call 1 MiB stack would overflow every host runtime
    // (see T38 in the audit log).
    size_t plain_cap = PIGEON_MAX_VARINT_LEN + PIGEON_MAX_MSG;
    uint8_t *plain = (uint8_t *)malloc(plain_cap);
    if (!plain) return -1;
    int plain_len = pigeon_wire_datagram_plaintext_encode(channel_id,
                                                          payload, payload_len,
                                                          plain, plain_cap);
    if (plain_len < 0) { free(plain); return -1; }

    int ct = pigeon_channel_encrypt(ch, plain, (size_t)plain_len,
                                    out, out_len);
    free(plain);
    if (ct < 0) return -1;
    return ct;
}

int pigeon_decode_datagram(pigeon_channel *ch,
                           const uint8_t *wire, size_t wire_len,
                           uint64_t *channel_id,
                           uint8_t *payload_buf, size_t payload_buf_len)
{
    if (!ch || !ch->established) return -1;

    // AEAD-decrypt into a heap scratch buffer, then decode the
    // protogen plaintext format. Heap-allocated for the same reason as
    // pigeon_encode_datagram above (T38).
    uint8_t *plain = (uint8_t *)malloc(PIGEON_MAX_MSG);
    if (!plain) return -1;
    int pn = pigeon_channel_decrypt(ch, wire, wire_len,
                                    plain, PIGEON_MAX_MSG);
    if (pn < 0) { free(plain); return -1; }

    uint64_t cid = 0;
    size_t payload_len = 0;
    int dn = pigeon_wire_datagram_plaintext_decode(plain, (size_t)pn,
                                                   &cid,
                                                   payload_buf, payload_buf_len,
                                                   &payload_len);
    free(plain);
    if (dn < 0) return -1;
    if (channel_id) *channel_id = cid;
    return (int)payload_len;
}

