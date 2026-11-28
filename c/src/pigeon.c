// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#include "pigeon/pigeon.h"
#include "pigeon/wire_gen.h"
#include <stdlib.h>
#include <string.h>

int pigeon_frame_message(const uint8_t *payload, size_t len,
                         uint8_t *buf, size_t buf_len)
{
    if (4 + len > buf_len) return -1;
    buf[0] = (uint8_t)(len >> 24);
    buf[1] = (uint8_t)(len >> 16);
    buf[2] = (uint8_t)(len >> 8);
    buf[3] = (uint8_t)(len);
    memcpy(buf + 4, payload, len);
    return (int)(4 + len);
}

uint32_t pigeon_read_frame_length(const uint8_t *buf)
{
    return ((uint32_t)buf[0] << 24) |
           ((uint32_t)buf[1] << 16) |
           ((uint32_t)buf[2] << 8)  |
           ((uint32_t)buf[3]);
}

// --- Multi-channel wire helpers ---

int pigeon_uvarint_encode(uint64_t v, uint8_t *buf, size_t buf_len)
{
    size_t i = 0;
    while (v >= 0x80) {
        if (i >= buf_len) return -1;
        buf[i++] = (uint8_t)(v) | 0x80u;
        v >>= 7;
    }
    if (i >= buf_len) return -1;
    buf[i++] = (uint8_t)(v);
    return (int)i;
}

int pigeon_uvarint_decode(const uint8_t *buf, size_t buf_len, uint64_t *out)
{
    uint64_t v = 0;
    unsigned shift = 0;
    for (size_t i = 0; i < buf_len; i++) {
        uint8_t b = buf[i];
        if (i == 9 && b > 1) {
            // 10th byte may only contribute 1 bit (uint64 max).
            return -1;
        }
        v |= (uint64_t)(b & 0x7fu) << shift;
        if ((b & 0x80u) == 0) {
            *out = v;
            return (int)(i + 1);
        }
        shift += 7;
        if (shift >= 64) return -1;
    }
    return 0; // truncated
}

// Stream-header encoder/decoder are protogen-generated in
// c/src/wire_gen.c — pigeon_wire_stream_header_{encode,decode}. Under
// T45's remote-Listen L1 model each accepted client rides its own
// end-to-end QUIC pipe, so the header is just [varint name-len][name]
// with no backend/client variant and no 4-byte clientTag prefix. Call
// sites use the generated names directly; we no longer hand-roll them
// here.

// --- Pairing pipe ---

int pigeon_pairing_pipe_connect(pigeon_pairing_pipe *out,
                                const pigeon_transport *transport,
                                pigeon_stream_handle *primary)
{
    if (!out || !transport || !primary) return -1;
    if (!transport->send_on_stream || !transport->recv_on_stream) return -1;
    memset(out, 0, sizeof(*out));
    out->transport = *transport;
    out->primary = primary;
    // v1 arrival marker: an empty message that lets the acceptor's
    // listen worker know a client is bridged onto it.
    return transport->send_on_stream(transport->userdata, primary, NULL, 0) == 0 ? 0 : -1;
}

int pigeon_pairing_pipe_send(const pigeon_pairing_pipe *p,
                             const uint8_t *msg, size_t len)
{
    if (!p || !p->primary || (len > 0 && !msg)) return -1;
    return p->transport.send_on_stream(p->transport.userdata, p->primary, msg, len) == 0 ? 0 : -1;
}

int pigeon_pairing_pipe_recv(const pigeon_pairing_pipe *p,
                             uint8_t *buf, size_t buf_len)
{
    if (!p || !p->primary || (buf_len > 0 && !buf)) return -1;
    size_t got = 0;
    if (p->transport.recv_on_stream(p->transport.userdata, p->primary, buf, buf_len, &got) != 0) {
        return -1;
    }
    return got > (size_t)INT32_MAX ? -1 : (int)got;
}
