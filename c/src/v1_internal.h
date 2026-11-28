// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Protocol v1 crypto that the not-yet-migrated v1 code still needs:
// the AES-256-GCM channel, the X25519+HKDF session-key derivation, and
// the legacy single-stream pigeon_ctx API.
//
// INTERNAL. These entry points take raw 32-byte keys, so they are not
// in c/include, dist/pigeon.h or Sources/CPigeon/include (🎯T73
// decision 7). The amalgamation inlines this header into dist/pigeon.c.
// Their remaining callers, and the targets that delete them:
//
//   * v1 activation key derivation (pigeon_connect_on_transport,
//     pigeon_v1_accept_on_transport in c/src/listener.c, cwire
//     activation)                                  -> 🎯T73.4
//   * the Go Session's per-stream AEAD (cwire.Channel, api.go) -> 🎯T73.6
//   * the Kotlin Channel (c/jni channel*)          -> 🎯T73.8
//   * c/test/test_pigeon.c v1 unit tests and vectors
//
// It names transport and keypair types defined in pigeon.h, so include
// it after pigeon.h (or dist/pigeon.h).

#ifndef PIGEON_V1_INTERNAL_H
#define PIGEON_V1_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    PIGEON_MODE_STRICT = 0,   // streams: reject gaps
    PIGEON_MODE_DATAGRAMS = 1 // datagrams: allow gaps, reject replays
} pigeon_channel_mode;

// A v1 AES-256-GCM channel: [8-byte LE seq][ciphertext + tag].
typedef struct {
    uint8_t send_key[32];
    uint8_t recv_key[32];
    uint64_t send_seq;
    uint64_t recv_seq;
    pigeon_channel_mode mode;
    bool established; // true after pigeon_channel_init / _init_symmetric
} pigeon_channel;

// Derive a 32-byte session key from local private key + peer public key.
// info/info_len provide HKDF context. Output written to out_key (32 bytes).
int pigeon_derive_session_key(const uint8_t *private_key,
                              const uint8_t *peer_public_key,
                              const uint8_t *info, size_t info_len,
                              uint8_t *out_key);

// HKDF-SHA256 diversify: out_key = HKDF(base_key, info). info_len <= 255.
int pigeon_diversify_key(const uint8_t *base_key,
                         const uint8_t *info, size_t info_len,
                         uint8_t *out_key);

// Initialise a channel with separate send/recv keys.
void pigeon_channel_init(pigeon_channel *ch,
                         const uint8_t *send_key,
                         const uint8_t *recv_key,
                         pigeon_channel_mode mode);

// Initialise a symmetric channel (both directions from one master key).
// is_server flips the send/recv direction labels.
int pigeon_channel_init_symmetric(pigeon_channel *ch,
                                  const uint8_t *master_key,
                                  bool is_server);

// Encrypt plaintext. Writes [8-byte seq LE][ciphertext+tag] to out.
// Returns total output length, or -1 on error.
int pigeon_channel_encrypt(pigeon_channel *ch,
                           const uint8_t *plaintext, size_t plaintext_len,
                           uint8_t *out, size_t out_len);

// Decrypt [8-byte seq LE][ciphertext+tag]. Writes plaintext to out.
// Returns plaintext length, or -1 on error.
int pigeon_channel_decrypt(pigeon_channel *ch,
                           const uint8_t *data, size_t data_len,
                           uint8_t *out, size_t out_len);

// --- Legacy single-stream context (v0.16 era) ---

typedef struct {
    pigeon_keypair keypair;
    uint8_t peer_pubkey[32];
    pigeon_channel stream_channel;
    pigeon_channel datagram_channel;
    uint8_t hkdf_scratch[96];
    pigeon_v1_pairing_record record;
    pigeon_transport transport;
    uint8_t read_buf[PIGEON_MAX_MSG];
    uint8_t write_buf[PIGEON_MAX_MSG];
} pigeon_ctx;

void pigeon_init(pigeon_ctx *ctx, const pigeon_transport *transport);
int pigeon_send(pigeon_ctx *ctx, const uint8_t *data, size_t len);
int pigeon_recv(pigeon_ctx *ctx, uint8_t *out, size_t out_len);
int pigeon_send_datagram(pigeon_ctx *ctx, const uint8_t *data, size_t len);
int pigeon_recv_datagram(pigeon_ctx *ctx, uint8_t *out, size_t out_len);

// v1 datagram framing: AEAD([varint channel-id][payload]).
int pigeon_encode_datagram(pigeon_channel *ch,
                           uint64_t channel_id,
                           const uint8_t *payload, size_t payload_len,
                           uint8_t *out, size_t out_len);
int pigeon_decode_datagram(pigeon_channel *ch,
                           const uint8_t *wire, size_t wire_len,
                           uint64_t *channel_id,
                           uint8_t *payload_buf, size_t payload_buf_len);

// --- v1 backend activation (c/src/listener.c) ---
//
// Run the v1 auth_request / auth_ok exchange on a bridged primary
// stream, derive v1 keys from the resolved record and build the
// backend's v2 session on them (which waits for the client's confirm
// record). Returns 0 with *out_session set, 1 when the device was
// decoded but rejected, -1 on any other failure. out_device_id and
// out_route may be NULL.
int pigeon_v1_accept_on_transport(const pigeon_transport *transport,
                                  pigeon_stream_handle *primary,
                                  pigeon_resolve_device_fn resolve,
                                  void *resolve_userdata,
                                  const pigeon_dgchannel_def *datagrams,
                                  size_t datagram_count,
                                  char *out_device_id, size_t out_device_id_cap,
                                  char *out_route, size_t out_route_cap,
                                  pigeon_session **out_session);

#ifdef __cplusplus
}
#endif

#endif // PIGEON_V1_INTERNAL_H
