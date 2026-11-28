// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#include "pigeon/pigeon.h"
#include "pigeon/activation.h"
#include "record_internal.h"
#include "session_internal.h"
#include "v1_internal.h"
#include "pigeon/session_gen.h"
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

// Magic bytes and version for PairingRecord serialisation.
#define PIGEON_PR_MAGIC0 0x50u /* 'P' */
#define PIGEON_PR_MAGIC1 0x47u /* 'G' */
#define PIGEON_PR_MAGIC2 0x52u /* 'R' */
#define PIGEON_PR_VERSION 1u

int pigeon_v1_pairing_record_serialize(const pigeon_v1_pairing_record *rec,
                                    uint8_t *buf, size_t buf_len)
{
    if (buf_len < PIGEON_V1_PAIRING_RECORD_SIZE) return -1;

    buf[0] = PIGEON_PR_MAGIC0;
    buf[1] = PIGEON_PR_MAGIC1;
    buf[2] = PIGEON_PR_MAGIC2;
    buf[3] = PIGEON_PR_VERSION;

    memcpy(buf +   4, rec->peer_instance_id,  64);
    memcpy(buf +  68, rec->relay_url,         256);
    memcpy(buf + 324, rec->local_private_key,  32);
    memcpy(buf + 356, rec->local_public_key,   32);
    memcpy(buf + 388, rec->peer_public_key,    32);

    return PIGEON_V1_PAIRING_RECORD_SIZE;
}

int pigeon_v1_pairing_record_deserialize(pigeon_v1_pairing_record *rec,
                                      const uint8_t *buf, size_t buf_len)
{
    if (buf_len < PIGEON_V1_PAIRING_RECORD_SIZE) return -1;
    if (buf[0] != PIGEON_PR_MAGIC0 ||
        buf[1] != PIGEON_PR_MAGIC1 ||
        buf[2] != PIGEON_PR_MAGIC2) return -1;
    if (buf[3] != PIGEON_PR_VERSION) return -1;

    memcpy(rec->peer_instance_id,  buf +   4,  64);
    memcpy(rec->relay_url,         buf +  68, 256);
    memcpy(rec->local_private_key, buf + 324,  32);
    memcpy(rec->local_public_key,  buf + 356,  32);
    memcpy(rec->peer_public_key,   buf + 388,  32);

    return PIGEON_V1_PAIRING_RECORD_SIZE;
}

// --- v1 activation (🎯T73.4 replaces it) ---

// derive_session_channel mirrors crypto.PairingRecord.DeriveChannel
// (Go): two HKDF-SHA256 expansions from the X25519 shared secret,
// using `send_info` / `recv_info` as separate KDF context labels.
// Writes 32-byte send/recv keys into out_send/out_recv. Returns 0 on
// success.
static int derive_session_channel(const pigeon_v1_pairing_record *rec,
                                  const uint8_t *send_info, size_t send_info_len,
                                  const uint8_t *recv_info, size_t recv_info_len,
                                  const uint8_t *nonce,
                                  uint8_t *out_send, uint8_t *out_recv)
{
    // Bind the per-session nonce into the HKDF info so concurrent /
    // reconnecting sessions under one PairingRecord derive distinct keys
    // (🎯T44.1). info = direction-label || nonce.
    uint8_t send_full[64], recv_full[64];
    if (send_info_len + PIGEON_AUTH_NONCE_LEN > sizeof(send_full)) return -1;
    if (recv_info_len + PIGEON_AUTH_NONCE_LEN > sizeof(recv_full)) return -1;
    memcpy(send_full, send_info, send_info_len);
    memcpy(send_full + send_info_len, nonce, PIGEON_AUTH_NONCE_LEN);
    memcpy(recv_full, recv_info, recv_info_len);
    memcpy(recv_full + recv_info_len, nonce, PIGEON_AUTH_NONCE_LEN);

    if (pigeon_derive_session_key(rec->local_private_key,
                                  rec->peer_public_key,
                                  send_full, send_info_len + PIGEON_AUTH_NONCE_LEN,
                                  out_send) != 0) return -1;
    if (pigeon_derive_session_key(rec->local_private_key,
                                  rec->peer_public_key,
                                  recv_full, recv_info_len + PIGEON_AUTH_NONCE_LEN,
                                  out_recv) != 0) return -1;
    return 0;
}

int pigeon_connect_on_transport(const pigeon_transport *transport,
                                pigeon_stream_handle *primary_handle,
                                const char *peer_instance_id,
                                const char *device_id,
                                const pigeon_v1_pairing_record *record,
                                const pigeon_dgchannel_def *datagrams,
                                size_t datagram_count,
                                pigeon_session **out_session)
{
    if (!out_session) return -1;
    *out_session = NULL;
    if (!transport || !primary_handle || !peer_instance_id || !record) return -1;
    if (!transport->send_on_stream || !transport->recv_on_stream) return -1;
    if (device_id == NULL || device_id[0] == '\0') return -1;

    // Under T45 the relay's "ok" ack means this QUIC connection is
    // already bridged end-to-end onto a backend listen, so the primary
    // is a clean pipe straight to the backend. Its first message is the
    // v1 auth_request.
    pigeon_client_machine cm;
    uint8_t session_nonce[PIGEON_AUTH_NONCE_LEN];
    if (pigeon_run_client_activation(transport, primary_handle,
                                     device_id, /*route=*/"", &cm,
                                     NULL, 0, session_nonce) != 0) {
        return -1;
    }

    // v1 key derivation from the pairing record (🎯T73.4 replaces it
    // with the session handshake). The derived keys become the record
    // layer's directional masters: send=client->backend,
    // recv=backend->client. The client is the initiator.
    uint8_t send_key[32], recv_key[32];
    const char send_info[] = "client->backend";
    const char recv_info[] = "backend->client";
    int rv = derive_session_channel(record,
                                    (const uint8_t *)send_info, sizeof(send_info) - 1,
                                    (const uint8_t *)recv_info, sizeof(recv_info) - 1,
                                    session_nonce, send_key, recv_key);
    if (rv == 0) {
        pigeon_session_masters_args m = {
            .role = PIGEON_RECORD_ROLE_INITIATOR,
            .send_master = send_key,
            .recv_master = recv_key,
            .transport = transport,
            .primary = primary_handle,
            .datagrams = datagrams,
            .datagram_count = datagram_count,
        };
        rv = pigeon_session_new_from_masters(&m, out_session) == PIGEON_OK ? 0 : -1;
    }
    pigeon_secure_zero(send_key, sizeof(send_key));
    pigeon_secure_zero(recv_key, sizeof(recv_key));
    return rv;
}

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
