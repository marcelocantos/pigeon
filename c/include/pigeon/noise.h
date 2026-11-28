// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Noise_IKpsk2_25519_ChaChaPoly_SHA256, the pigeon v2 handshake
// (docs/protocol-v2.md sections 6 and 7; Noise Protocol Framework
// revision 34).
//
// This is the one handshake implementation in pigeon. It is pure byte
// buffers: no transport, no framing and no pigeon payload semantics.
// The caller supplies the prologue, the psk and the payloads, and moves
// the messages.
//
//   initiator                          responder
//   ---------                          ---------
//   pigeon_noise_initiator_new         pigeon_noise_responder_new
//   pigeon_noise_write_message1  --->  pigeon_noise_read_message1
//                                      pigeon_noise_remote_static (find psk)
//   pigeon_noise_read_message2   <---  pigeon_noise_write_message2
//   pigeon_noise_handshake_finish      pigeon_noise_handshake_finish
//
// Any error from a read or write call ends the handshake: its secrets
// are wiped and every later call returns PIGEON_NOISE_ERR_STATE. Free
// the handshake with pigeon_noise_handshake_free in every case.
//
// A finished handshake yields a pigeon_noise_result, which exposes the
// handshake hash and the remote static public key. Its traffic keys are
// reachable only from the record layer, never through this header.

#ifndef PIGEON_NOISE_H
#define PIGEON_NOISE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PIGEON_NOISE_KEY_LEN 32  // X25519 private and public keys
#define PIGEON_NOISE_PSK_LEN 32
#define PIGEON_NOISE_HASH_LEN 32 // SHA-256 handshake hash
#define PIGEON_NOISE_TAG_LEN 16  // Poly1305 tag

// Noise caps every message at 65535 bytes (Noise section 3).
#define PIGEON_NOISE_MAX_MESSAGE_LEN 65535

// Message 1: e (32) || encrypted s (32 + tag) || encrypted payload1 (P1 + tag).
#define PIGEON_NOISE_MESSAGE1_OVERHEAD \
    (PIGEON_NOISE_KEY_LEN + PIGEON_NOISE_KEY_LEN + PIGEON_NOISE_TAG_LEN + PIGEON_NOISE_TAG_LEN)

// Message 2: e (32) || encrypted payload2 (P2 + tag).
#define PIGEON_NOISE_MESSAGE2_OVERHEAD (PIGEON_NOISE_KEY_LEN + PIGEON_NOISE_TAG_LEN)

typedef enum {
    PIGEON_NOISE_OK = 0,
    PIGEON_NOISE_ERR_ARGUMENT = -1,        // NULL pointer or inconsistent length
    PIGEON_NOISE_ERR_STATE = -2,           // wrong role, wrong order, or handshake ended
    PIGEON_NOISE_ERR_INIT = -3,            // sodium_init failed
    PIGEON_NOISE_ERR_NOMEM = -4,
    PIGEON_NOISE_ERR_LENGTH = -5,          // output too small or message length out of range
    PIGEON_NOISE_ERR_DH = -6,              // X25519 output was all zero
    PIGEON_NOISE_ERR_DECRYPT = -7,         // authentication tag did not verify
    PIGEON_NOISE_ERR_NONCE_EXHAUSTED = -8, // cipher nonce reached 2^64-1
} pigeon_noise_status;

typedef struct pigeon_noise_handshake pigeon_noise_handshake;
typedef struct pigeon_noise_result pigeon_noise_result;

// Creates an initiator. static_private is the initiator's X25519
// private key; its public key is derived from it.
// responder_static_public is the pre-message "<- s".
int pigeon_noise_initiator_new(pigeon_noise_handshake **out,
                               const uint8_t static_private[PIGEON_NOISE_KEY_LEN],
                               const uint8_t responder_static_public[PIGEON_NOISE_KEY_LEN],
                               const uint8_t *prologue, size_t prologue_len);

// Creates a responder with its own static private key.
int pigeon_noise_responder_new(pigeon_noise_handshake **out,
                               const uint8_t static_private[PIGEON_NOISE_KEY_LEN],
                               const uint8_t *prologue, size_t prologue_len);

// A long-term static key held outside the core: in an identity store
// (crypto.Identity in Go, Keychain, Android Keystore) that performs the
// X25519 operation without handing out the private key
// (docs/protocol-v2.md section 3). dh writes X25519(static private,
// peer_public) into out and returns 0, or returns nonzero on failure.
// The handshake rejects an all-zero result itself.
typedef int (*pigeon_noise_dh_fn)(void *userdata,
                                  const uint8_t peer_public[PIGEON_NOISE_KEY_LEN],
                                  uint8_t out[PIGEON_NOISE_KEY_LEN]);

typedef struct {
    uint8_t            public_key[PIGEON_NOISE_KEY_LEN];
    pigeon_noise_dh_fn dh;
    void              *userdata;
} pigeon_noise_static_key;

// As pigeon_noise_initiator_new and pigeon_noise_responder_new, with the
// static key's DH done by the caller's identity store. The handshake
// copies *static_key and calls dh synchronously from the message calls
// on the calling thread; userdata must stay valid until the handshake
// has written or read its last message.
int pigeon_noise_initiator_new_with_static(pigeon_noise_handshake **out,
                                           const pigeon_noise_static_key *static_key,
                                           const uint8_t responder_static_public[PIGEON_NOISE_KEY_LEN],
                                           const uint8_t *prologue, size_t prologue_len);

int pigeon_noise_responder_new_with_static(pigeon_noise_handshake **out,
                                           const pigeon_noise_static_key *static_key,
                                           const uint8_t *prologue, size_t prologue_len);

// Wipes and frees. NULL is ignored.
void pigeon_noise_handshake_free(pigeon_noise_handshake *hs);

// Initiator: writes "-> e, es, s, ss" + payload1 into out.
// Needs out_cap >= PIGEON_NOISE_MESSAGE1_OVERHEAD + payload_len.
int pigeon_noise_write_message1(pigeon_noise_handshake *hs,
                                const uint8_t *payload, size_t payload_len,
                                uint8_t *out, size_t out_cap, size_t *out_len);

// Responder: reads message 1 and decrypts payload1 into payload_out.
// Needs payload_cap >= msg_len - PIGEON_NOISE_MESSAGE1_OVERHEAD.
int pigeon_noise_read_message1(pigeon_noise_handshake *hs,
                               const uint8_t *msg, size_t msg_len,
                               uint8_t *payload_out, size_t payload_cap,
                               size_t *payload_len);

// The remote static public key: the initiator's after the responder has
// read message 1, or the responder's (as given) on the initiator.
int pigeon_noise_remote_static(const pigeon_noise_handshake *hs,
                               uint8_t out[PIGEON_NOISE_KEY_LEN]);

// Responder: writes "<- e, ee, se, psk" + payload2 into out.
// Needs out_cap >= PIGEON_NOISE_MESSAGE2_OVERHEAD + payload_len.
int pigeon_noise_write_message2(pigeon_noise_handshake *hs,
                                const uint8_t psk[PIGEON_NOISE_PSK_LEN],
                                const uint8_t *payload, size_t payload_len,
                                uint8_t *out, size_t out_cap, size_t *out_len);

// Initiator: reads message 2 and decrypts payload2 into payload_out.
// Needs payload_cap >= msg_len - PIGEON_NOISE_MESSAGE2_OVERHEAD.
int pigeon_noise_read_message2(pigeon_noise_handshake *hs,
                               const uint8_t psk[PIGEON_NOISE_PSK_LEN],
                               const uint8_t *msg, size_t msg_len,
                               uint8_t *payload_out, size_t payload_cap,
                               size_t *payload_len);

// After message 2 on either side: runs Split(), wipes the handshake
// state and returns the result. The handshake must still be freed.
int pigeon_noise_handshake_finish(pigeon_noise_handshake *hs,
                                  pigeon_noise_result **out);

// The final handshake hash h (for the pairing confirmation code).
int pigeon_noise_result_handshake_hash(const pigeon_noise_result *r,
                                       uint8_t out[PIGEON_NOISE_HASH_LEN]);

// The authenticated remote static public key.
int pigeon_noise_result_remote_static(const pigeon_noise_result *r,
                                      uint8_t out[PIGEON_NOISE_KEY_LEN]);

// Wipes and frees. NULL is ignored.
void pigeon_noise_result_free(pigeon_noise_result *r);

#ifdef __cplusplus
}
#endif

#endif // PIGEON_NOISE_H
