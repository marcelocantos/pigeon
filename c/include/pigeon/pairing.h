// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Protocol v2 pairing (docs/protocol-v2.md sections 3, 6-9, 11.4, 14).
//
// The responder (the device that shows the QR code) mints a token: its
// static public key, a one-time 32-byte psk, an expiry, the relay-
// assigned instance ID P it parks listens on, and the relay URL. The
// initiator (the device that scans it) dials connect:P, reads the
// relay's admission challenge R (pigeon.h, "Connect admission"), and
// both run Noise_IKpsk2 with prologue "pigeon/v2" || "pair" || P on the
// bridged primary stream; message 1's payload is R:
//
//   initiator                                responder
//   ---------                                ---------
//   pigeon_pairing_initiator_new             pigeon_pairing_responder_new
//   pigeon_pairing_write_message1   ---->    pigeon_pairing_read_message1
//                                   <----    (writes message 2: pairing secret)
//   pigeon_pairing_read_message2             (sends the confirm record)
//                                   ---->    pigeon_pairing_read_confirm
//   pigeon_pairing_code                      pigeon_pairing_code
//   pigeon_pairing_send_verdict     <--->    pigeon_pairing_send_verdict
//   pigeon_pairing_read_verdict              pigeon_pairing_read_verdict
//   pigeon_pairing_close / await_close       pigeon_pairing_close / await_close
//   pigeon_pairing_get_record                pigeon_pairing_get_record
//
// pigeon_pairing_handshake runs a side's two handshake steps, and
// pigeon_pairing_finish its verdict and close steps, for callers on a
// blocking transport. The step calls exist so a single-threaded caller
// (tests on the in-memory loopback) can interleave both sides.
//
// The 6-digit code exists only once the handshake has completed: on the
// initiator once message 2 decrypts, on the responder once the confirm
// record verifies. The confirm record also consumes the token's psk, so
// the token pairs at most once. A side has a record only if its own
// user and the peer both accepted.
//
// Any failure aborts the ceremony: its keys are wiped, the connection is
// closed through the transport's abort hook (application error 0x1) and
// every later call returns PIGEON_ERR_ABORTED; the caller frees the
// ceremony. On a transport with set_read_deadline the core enforces the
// handshake deadline (PIGEON_PAIRING_DEADLINE_MS, from the next byte on
// the responder and from message 1 on the initiator) and reports
// PIGEON_ERR_TIMEOUT; without the hook the transport must fail a read
// that has not completed in time.
//
// No call takes a raw key: the psk lives only inside a token, and the
// static key is an identity store's DH callback (pigeon_noise_static_key).

#ifndef PIGEON_PAIRING_H
#define PIGEON_PAIRING_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "pigeon.h"
#include "noise.h"

#ifdef __cplusplus
extern "C" {
#endif

// Role bytes (section 1).
#define PIGEON_PAIRING_ROLE_INITIATOR 0x01
#define PIGEON_PAIRING_ROLE_RESPONDER 0x02

// Token (section 8.2).
#define PIGEON_PAIRING_TOKEN_VERSION   0x02
#define PIGEON_PAIRING_RELAY_ID_MAX    64
#define PIGEON_PAIRING_RELAY_URL_MAX   255
#define PIGEON_PAIRING_TOKEN_MIN_LEN   77   // 75 + N (>= 1) + U (>= 1)
#define PIGEON_PAIRING_TOKEN_MAX_LEN   394  // 75 + 64 + 255
// base64url-nopad of PIGEON_PAIRING_TOKEN_MAX_LEN bytes, plus the NUL.
#define PIGEON_PAIRING_TOKEN_TEXT_CAP  527

// Confirmation code (section 8.5): 6 decimal digits.
#define PIGEON_PAIRING_CODE_LEN 6

// The handshake deadline (section 14): on the responder from the first
// byte of message 1, on the initiator from the relay's challenge.
#define PIGEON_PAIRING_DEADLINE_MS 10000

// Stored pairing record (section 9).
#define PIGEON_PAIRING_RECORD_VERSION 0x02
#define PIGEON_PAIRING_RECORD_MIN_LEN 124
#define PIGEON_PAIRING_RECORD_MAX_LEN 379

// --- Token ---

typedef struct pigeon_pairing_token pigeon_pairing_token; // opaque; holds the psk

typedef struct {
    const uint8_t *responder_static_public; // 32 bytes: the responder's identity
    const char    *relay_instance_id;       // P: 1..64 printable ASCII characters
    const char    *relay_url;               // 1..255 bytes of UTF-8
    uint64_t       expiry;                  // seconds since the Unix epoch (UTC)
} pigeon_pairing_token_args;

// Responder: mint a token with a fresh psk from the OS CSPRNG.
int pigeon_pairing_token_new(const pigeon_pairing_token_args *args,
                             pigeon_pairing_token **out);

// Initiator: decode a token from its binary form, or from the
// base64url-nopad text the QR code carries. Rejects a version other
// than 0x02, out-of-range lengths, trailing bytes, characters outside
// the base64url alphabet and non-canonical encodings
// (PIGEON_ERR_MALFORMED). Does not check the expiry.
int pigeon_pairing_token_decode(const uint8_t *in, size_t in_len,
                                pigeon_pairing_token **out);
int pigeon_pairing_token_decode_text(const char *text, size_t text_len,
                                     pigeon_pairing_token **out);

// Encode the token. Fails with PIGEON_ERR_TOKEN_USED once its psk has
// been consumed. encode needs out_cap >= PIGEON_PAIRING_TOKEN_MAX_LEN
// (or the exact length); encode_text writes a NUL-terminated string and
// needs out_cap >= PIGEON_PAIRING_TOKEN_TEXT_CAP (or the exact length + 1).
int pigeon_pairing_token_encode(const pigeon_pairing_token *t,
                                uint8_t *out, size_t out_cap, size_t *out_len);
int pigeon_pairing_token_encode_text(const pigeon_pairing_token *t,
                                     char *out, size_t out_cap);

uint64_t    pigeon_pairing_token_expiry(const pigeon_pairing_token *t);
bool        pigeon_pairing_token_expired(const pigeon_pairing_token *t, uint64_t now);
bool        pigeon_pairing_token_used(const pigeon_pairing_token *t);
const char *pigeon_pairing_token_relay_instance_id(const pigeon_pairing_token *t);
const char *pigeon_pairing_token_relay_url(const pigeon_pairing_token *t);
int         pigeon_pairing_token_responder_static(const pigeon_pairing_token *t,
                                                  uint8_t out[PIGEON_NOISE_KEY_LEN]);

// Wipes the psk and frees. NULL is ignored.
void pigeon_pairing_token_free(pigeon_pairing_token *t);

// --- Stored record (section 9) ---
//
// The record holds no private key: the local static private key stays
// in the identity store. It holds the pairing secret, so store it under
// OS protection.

typedef struct {
    uint8_t role; // local role in sessions with this peer
    uint8_t local_static_public[PIGEON_NOISE_KEY_LEN];
    uint8_t peer_static_public[PIGEON_NOISE_KEY_LEN];
    char    peer_instance_id[PIGEON_INSTANCE_ID_LEN + 1]; // InstanceID(peer static)
    uint8_t pairing_secret[PIGEON_NOISE_PSK_LEN];         // the session psk
    char    relay_url[PIGEON_PAIRING_RELAY_URL_MAX + 1];
} pigeon_pairing_record;

// Encode the "PGR" version 2 layout. Fails (PIGEON_ERR_MALFORMED) if
// the role is invalid, the peer instance ID is not InstanceID of the
// peer key, or the relay URL is too long or not UTF-8. Needs out_cap >=
// PIGEON_PAIRING_RECORD_MAX_LEN (or the exact length).
int pigeon_pairing_record_encode(const pigeon_pairing_record *r,
                                 uint8_t *out, size_t out_cap, size_t *out_len);

// Decode and check a record for the identity whose static public key is
// local_static_public. Rejects (PIGEON_ERR_MALFORMED) a wrong magic or
// version, an invalid role, a stored peer instance ID that differs from
// InstanceID(stored peer key), a local static key other than the one
// given, an invalid relay URL, or trailing bytes.
int pigeon_pairing_record_decode(const uint8_t *in, size_t in_len,
                                 const uint8_t local_static_public[PIGEON_NOISE_KEY_LEN],
                                 pigeon_pairing_record *out);

void pigeon_pairing_record_wipe(pigeon_pairing_record *r);

// --- Static keys ---

// A static key backed by an in-memory key pair (C callers and tests).
// The key pair must outlive every handshake that uses the static key.
void pigeon_noise_static_key_from_keypair(pigeon_noise_static_key *out,
                                          const pigeon_keypair *kp);

// --- Ceremony ---

typedef struct pigeon_pairing pigeon_pairing; // opaque

typedef struct {
    // Initiator: the decoded token. Responder: the token it minted; the
    // confirm record consumes its psk. The token must outlive the
    // handshake steps.
    pigeon_pairing_token          *token;
    // This side's static key; copied, and its userdata must stay valid
    // until the handshake steps have returned.
    const pigeon_noise_static_key *identity;
    // The transport and its bridged primary stream (section 4); the
    // vtable is copied.
    const pigeon_transport        *transport;
    pigeon_stream_handle          *primary;
    // Initiator only (required): the relay's admission challenge R
    // (PIGEON_ADMIT_CHALLENGE_LEN bytes, copied), message 1's payload.
    // A transport with no relay (in-memory tests) supplies its own.
    const uint8_t                 *challenge;
} pigeon_pairing_args;

// Initiator: fails with PIGEON_ERR_TOKEN_EXPIRED for an expired token
// and PIGEON_ERR_TOKEN_USED for one whose psk is gone, before any I/O.
int pigeon_pairing_initiator_new(const pigeon_pairing_args *args, pigeon_pairing **out);

// Responder: one handshake attempt on one bridged listen. Fails with
// PIGEON_ERR_TOKEN_EXPIRED or PIGEON_ERR_TOKEN_USED before any I/O.
int pigeon_pairing_responder_new(const pigeon_pairing_args *args, pigeon_pairing **out);

// Initiator: write message 1 (128 bytes; the payload is R).
int pigeon_pairing_write_message1(pigeon_pairing *p);

// Responder: read message 1 (exactly 128 bytes, checked before any DH),
// then write message 2 with a fresh pairing secret. The payload, R, was
// checked by pigeon_pairing_admit_check before the relay matched this
// listen; here only its length is. Re-checks the
// token's expiry and use after the read. Returns PIGEON_ERR_HANDSHAKE
// for a bad message, PIGEON_ERR_TOKEN_EXPIRED / _USED, or a transport
// error.
int pigeon_pairing_read_message1(pigeon_pairing *p);

// Initiator: read message 2 (exactly 80 bytes), then send the confirm
// record. The code exists after this returns 0.
int pigeon_pairing_read_message2(pigeon_pairing *p);

// Responder: read the confirm record and consume the token's psk. The
// code exists after this returns 0. A second ceremony that reaches this
// point with the same token fails with PIGEON_ERR_TOKEN_USED.
int pigeon_pairing_read_confirm(pigeon_pairing *p);

// The side's two handshake steps in order.
int pigeon_pairing_handshake(pigeon_pairing *p);

// The 6-digit confirmation code, NUL-terminated. PIGEON_ERR_STATE until
// the handshake has completed.
int pigeon_pairing_code(const pigeon_pairing *p, char out[PIGEON_PAIRING_CODE_LEN + 1]);

// The peer's authenticated static public key (after the handshake).
int pigeon_pairing_peer_static(const pigeon_pairing *p, uint8_t out[PIGEON_NOISE_KEY_LEN]);

// Send this side's verdict (section 8.6). PIGEON_ERR_STATE before the
// code exists or after a verdict was sent.
int pigeon_pairing_send_verdict(pigeon_pairing *p, bool accept);

// Read the peer's verdict (also after a local reject, to keep the
// stream in order). Returns PIGEON_OK when both verdicts are
// accept (the record now exists), PIGEON_ERR_REJECTED when either is
// reject, PIGEON_ERR_PROTOCOL (abort) for anything but a valid verdict
// record, or a transport error.
int pigeon_pairing_read_verdict(pigeon_pairing *p);

// Send the close record. Do not end the primary stream until the peer's
// close record has arrived (pigeon_pairing_await_close): the relay
// drains a bridge only for a bounded time once either primary stream
// ends, and a peer that closes its connection early can still lose
// records in flight.
int pigeon_pairing_close(pigeon_pairing *p);

// Read the peer's close record: PIGEON_OK, PIGEON_ERR_SESSION_LOST if
// the stream ended without one, or an aborting error.
int pigeon_pairing_await_close(pigeon_pairing *p);

// Send the verdict, then (if this side accepted) read the peer's
// verdict, then send the close record, wait for the peer's, and end the
// primary stream (FIN). The close phase is best effort: once both
// verdicts are known, the outcome is fixed. A rejecting side waits for
// the peer's close so that its reject is delivered; bound that wait
// with the transport's deadline. Returns PIGEON_OK and fills *out (if
// not NULL) when both accepted; PIGEON_ERR_REJECTED when either side
// rejected (nothing is stored); or an error.
int pigeon_pairing_finish(pigeon_pairing *p, bool accept, pigeon_pairing_record *out);

// The record, once both sides accepted; PIGEON_ERR_STATE otherwise.
int pigeon_pairing_get_record(const pigeon_pairing *p, pigeon_pairing_record *out);

bool pigeon_pairing_aborted(const pigeon_pairing *p);

// --- Connect admission (🎯T97.7, docs/protocol-v2.md section 5.5) ---

typedef struct {
    pigeon_pairing_token          *token;    // the ceremony's token (responder)
    const pigeon_noise_static_key *identity; // the responder's static key
} pigeon_pairing_admit_args;

// The responder's admission check for a pairing instance, with the
// pigeon_admit_fn signature (userdata is a pigeon_pairing_admit_args *).
// Stateless: the ceremony must be open (PIGEON_ERR_TOKEN_EXPIRED,
// PIGEON_ERR_TOKEN_USED otherwise), message 1 must be 128 bytes
// (checked before any DH), decrypt under the token's prologue and
// static key, and carry exactly challenge as its payload
// (PIGEON_ERR_HANDSHAKE otherwise). The psk is not used. Returns
// PIGEON_OK to admit.
int pigeon_pairing_admit_check(void *userdata,
                               const uint8_t challenge[PIGEON_ADMIT_CHALLENGE_LEN],
                               const uint8_t *message1, size_t message1_len);

// Wipe every key and free. Does not close the transport. NULL is ignored.
void pigeon_pairing_free(pigeon_pairing *p);

#ifdef __cplusplus
}
#endif

#endif // PIGEON_PAIRING_H
