// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#ifndef PIGEON_H
#define PIGEON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// PairingCeremony responder states.
typedef enum {
	PIGEON_RESPONDER_IDLE = 0,
	PIGEON_RESPONDER_REGISTERING_RELAY,
	PIGEON_RESPONDER_WAITING_FOR_MESSAGE1,
	PIGEON_RESPONDER_AWAITING_CONFIRM,
	PIGEON_RESPONDER_AWAITING_USER_VERDICT,
	PIGEON_RESPONDER_AWAITING_PEER_VERDICT,
	PIGEON_RESPONDER_REJECTED,
	PIGEON_RESPONDER_PAIRED,
	PIGEON_RESPONDER_ABORTED,
	PIGEON_RESPONDER_STATE_COUNT
} pigeon_responder_state;

// PairingCeremony initiator states.
typedef enum {
	PIGEON_INITIATOR_IDLE = 0,
	PIGEON_INITIATOR_CONNECTING_RELAY,
	PIGEON_INITIATOR_ABORTED,
	PIGEON_INITIATOR_AWAITING_MESSAGE2,
	PIGEON_INITIATOR_AWAITING_USER_VERDICT,
	PIGEON_INITIATOR_AWAITING_PEER_VERDICT,
	PIGEON_INITIATOR_REJECTED,
	PIGEON_INITIATOR_PAIRED,
	PIGEON_INITIATOR_STATE_COUNT
} pigeon_initiator_state;

// PairingCeremony message types.
typedef enum {
	PIGEON_PAIRINGCEREMONY_MSG_MESSAGE1 = 0,
	PIGEON_PAIRINGCEREMONY_MSG_MESSAGE2,
	PIGEON_PAIRINGCEREMONY_MSG_CONFIRM,
	PIGEON_PAIRINGCEREMONY_MSG_ACCEPT_TO_INITIATOR,
	PIGEON_PAIRINGCEREMONY_MSG_REJECT_TO_INITIATOR,
	PIGEON_PAIRINGCEREMONY_MSG_ACCEPT_TO_RESPONDER,
	PIGEON_PAIRINGCEREMONY_MSG_REJECT_TO_RESPONDER,
	PIGEON_PAIRINGCEREMONY_MSG_COUNT
} pairing_ceremony_msg_type;

// PairingCeremony actions.
typedef enum {
	PIGEON_PAIRINGCEREMONY_ACTION_REGISTER_RELAY = 0,
	PIGEON_PAIRINGCEREMONY_ACTION_MINT_TOKEN,
	PIGEON_PAIRINGCEREMONY_ACTION_WRITE_MESSAGE2,
	PIGEON_PAIRINGCEREMONY_ACTION_VERIFY_CONFIRM,
	PIGEON_PAIRINGCEREMONY_ACTION_STORE_RECORD,
	PIGEON_PAIRINGCEREMONY_ACTION_DECODE_TOKEN,
	PIGEON_PAIRINGCEREMONY_ACTION_WRITE_MESSAGE1,
	PIGEON_PAIRINGCEREMONY_ACTION_READ_MESSAGE2,
	PIGEON_PAIRINGCEREMONY_ACTION_COUNT
} pairing_ceremony_action_id;

// PairingCeremony events.
typedef enum {
	PIGEON_PAIRINGCEREMONY_EVENT_PAIR_BEGIN = 0,
	PIGEON_PAIRINGCEREMONY_EVENT_RELAY_REGISTERED,
	PIGEON_PAIRINGCEREMONY_EVENT_USER_ACCEPT,
	PIGEON_PAIRINGCEREMONY_EVENT_USER_REJECT,
	PIGEON_PAIRINGCEREMONY_EVENT_ABORT,
	PIGEON_PAIRINGCEREMONY_EVENT_TOKEN_ACCEPTED,
	PIGEON_PAIRINGCEREMONY_EVENT_RELAY_CONNECTED,
	PIGEON_PAIRINGCEREMONY_EVENT_RECV_MESSAGE1,
	PIGEON_PAIRINGCEREMONY_EVENT_RECV_CONFIRM,
	PIGEON_PAIRINGCEREMONY_EVENT_RECV_ACCEPT_TO_RESPONDER,
	PIGEON_PAIRINGCEREMONY_EVENT_RECV_REJECT_TO_RESPONDER,
	PIGEON_PAIRINGCEREMONY_EVENT_RECV_MESSAGE2,
	PIGEON_PAIRINGCEREMONY_EVENT_RECV_ACCEPT_TO_INITIATOR,
	PIGEON_PAIRINGCEREMONY_EVENT_RECV_REJECT_TO_INITIATOR,
	PIGEON_PAIRINGCEREMONY_EVENT_COUNT
} pairing_ceremony_event_id;

// Guard and action callback types.
typedef bool (*pigeon_guard_fn)(void *ctx);
typedef int  (*pigeon_action_fn)(void *ctx);
typedef void (*pigeon_change_fn)(const char *var_name, void *ctx);

// PairingCeremony responder state machine.
typedef struct {
	pigeon_responder_state state;
	const char * responder_token_psk; // one-time psk the responder minted into the token
	const char * responder_psk_consumed; // has a confirm record verified (consuming the psk)?
	const char * responder_peer_static; // initiator static key the responder authenticated from message 1
	const char * responder_peer_eph; // initiator ephemeral key from message 1
	const char * responder_secret; // pairing secret the responder sent in message 2
	const char * responder_code; // confirmation code from the responder's final handshake hash
	const char * responder_verdict; // the responder user's verdict
	const char * responder_peer_verdict; // the initiator's verdict as the responder received it
	pigeon_action_fn actions[PIGEON_PAIRINGCEREMONY_ACTION_COUNT];
	pigeon_change_fn on_change;
	void *userdata;
} pigeon_responder_machine;

void pigeon_responder_machine_init(pigeon_responder_machine *m);
int  pigeon_responder_handle_message(pigeon_responder_machine *m, pairing_ceremony_msg_type msg);
int  pigeon_responder_step(pigeon_responder_machine *m, pairing_ceremony_event_id event);

// PairingCeremony initiator state machine.
typedef struct {
	pigeon_initiator_state state;
	const char * initiator_token_static; // responder static key from the token
	const char * initiator_token_psk; // psk from the token
	const char * initiator_peer_eph; // responder ephemeral key from message 2
	const char * initiator_secret; // pairing secret decrypted from message 2
	const char * initiator_code; // confirmation code from the initiator's final handshake hash
	const char * initiator_verdict; // the initiator user's verdict
	const char * initiator_peer_verdict; // the responder's verdict as the initiator received it
	pigeon_action_fn actions[PIGEON_PAIRINGCEREMONY_ACTION_COUNT];
	pigeon_change_fn on_change;
	void *userdata;
} pigeon_initiator_machine;

void pigeon_initiator_machine_init(pigeon_initiator_machine *m);
int  pigeon_initiator_handle_message(pigeon_initiator_machine *m, pairing_ceremony_msg_type msg);
int  pigeon_initiator_step(pigeon_initiator_machine *m, pairing_ceremony_event_id event);

#include "pairing_driver_fsm.h"

//




// Provided by pigeon.h / c/src/pigeon.c.
int pigeon_uvarint_encode(uint64_t v, uint8_t *buf, size_t buf_len);
int pigeon_uvarint_decode(const uint8_t *buf, size_t buf_len, uint64_t *out);

// stream_header — First message on every stream — binds the stream to a name.
int pigeon_wire_stream_header_encode(const char *name, size_t name_len, uint8_t *out, size_t out_len);
int pigeon_wire_stream_header_decode(const uint8_t *buf, size_t buf_len, char *name_buf, size_t name_buf_len, size_t *name_len_out);

// datagram_plaintext — Plaintext layout of a datagram before AEAD encryption.
int pigeon_wire_datagram_plaintext_encode(uint64_t channel_id, const uint8_t *payload, size_t payload_len, uint8_t *out, size_t out_len);
int pigeon_wire_datagram_plaintext_decode(const uint8_t *buf, size_t buf_len, uint64_t *channel_id, uint8_t *payload_buf, size_t payload_buf_len, size_t *payload_len_out);

// relay_greeting — Relay-side greeting sent on the primary stream after dial.
typedef enum {
    RELAY_GREETING_CONNECT = 0,
    RELAY_GREETING_REGISTER = 1,
    RELAY_GREETING_LISTEN = 2,
    RELAY_GREETING_UNKNOWN = -1
} pigeon_wire_relay_greeting_variant;

int pigeon_wire_relay_greeting_encode_connect(const char *instance_id, size_t instance_id_len, uint8_t *out, size_t out_len);
int pigeon_wire_relay_greeting_encode_register(const char *token, const char *instance_id, uint8_t *out, size_t out_len);
int pigeon_wire_relay_greeting_encode_listen(const char *token, const char *instance_id, uint8_t *out, size_t out_len);
int pigeon_wire_relay_greeting_decode(const uint8_t *buf, size_t buf_len, pigeon_wire_relay_greeting_variant *out_variant, char *instance_id_buf, size_t instance_id_buf_len, size_t *instance_id_len_out, char *token_buf, size_t token_buf_len, size_t *token_len_out);




#ifndef PIGEON_MAX_MSG
#define PIGEON_MAX_MSG 1048576
#endif

// --- Crypto types ---

typedef struct {
    uint8_t private_key[32];
    uint8_t public_key[32];
} pigeon_keypair;

// PROTOCOL v1 ONLY (removed by 🎯T73.4): the record the v1 auth_request /
// auth_ok activation path derives its keys from. It stores a local
// private key, which v2 forbids (docs/protocol-v2.md section 9). Pairing
// produces the v2 pigeon_pairing_record (pigeon/pairing.h) instead;
// nothing in v2 creates one of these.
typedef struct {
    char peer_instance_id[64];
    char relay_url[256];
    uint8_t local_private_key[32];
    uint8_t local_public_key[32];
    uint8_t peer_public_key[32];
} pigeon_v1_pairing_record;

// --- Transport abstraction ---
// User provides these callbacks to connect pigeon to their QUIC stack.

// Opaque per-stream handle. The transport defines its own concrete type
// behind this pointer and pigeon never inspects it; pigeon just stores
// it on a pigeon_stream and hands it back on subsequent stream I/O.
typedef struct pigeon_stream_handle pigeon_stream_handle;

typedef struct {
    void *userdata;

    // --- Single-stream + datagram (legacy / pair-mode) ---
    //
    // These callbacks operate on the transport's primary bidirectional
    // stream and the connection-level datagram channel. They are the
    // foundation of the v0.16-era single-channel API and remain
    // available for backwards compatibility (e.g. the cmd/crypto-peer
    // cross-language test).

    // Send length-prefixed message on the bidirectional stream.
    int (*send_stream)(void *userdata, const uint8_t *data, size_t len);
    // Receive a length-prefixed message. Returns message length in *out_len.
    int (*recv_stream)(void *userdata, uint8_t *buf, size_t buf_len, size_t *out_len);
    // Send a raw datagram.
    int (*send_datagram)(void *userdata, const uint8_t *data, size_t len);
    // Receive a raw datagram. Returns datagram length in *out_len.
    int (*recv_datagram)(void *userdata, uint8_t *buf, size_t buf_len, size_t *out_len);

    // --- Multi-stream (post-T22) ---
    //
    // These callbacks support the post-T22 multi-channel wire. A
    // transport that doesn't support multiple QUIC streams can leave
    // them NULL; the higher-level pigeon_session API will refuse to
    // open additional streams and return -1.
    //
    // Stream framing on the wire is length-prefixed messages (the
    // transport handles framing). On a session every message is a v2
    // record (docs/protocol-v2.md section 11): the first frame of a
    // stream carries its number and its sealed open record, and the
    // stream name travels only inside it.

    // Open a new bidirectional stream. Returns 0 on success and writes
    // the stream handle to *out_handle.
    int (*open_stream)(void *userdata, pigeon_stream_handle **out_handle);
    // Accept the next incoming bidirectional stream from the peer.
    // Blocks until a stream arrives or the transport is closed.
    int (*accept_stream)(void *userdata, pigeon_stream_handle **out_handle);
    // Send a length-prefixed message on a specific stream.
    int (*send_on_stream)(void *userdata, pigeon_stream_handle *handle,
                          const uint8_t *data, size_t len);
    // Receive the next length-prefixed message on a specific stream.
    // Returns 0 with a message, PIGEON_TRANSPORT_STREAM_END when the
    // peer ended its direction (FIN) at a message boundary, or -1 on a
    // reset or failure. A transport that cannot tell FIN from reset may
    // return -1 for both; the session then reports PIGEON_ERR_RESET
    // rather than PIGEON_ERR_TRUNCATED, and never a clean end.
    int (*recv_on_stream)(void *userdata, pigeon_stream_handle *handle,
                          uint8_t *buf, size_t buf_len, size_t *out_len);
    // Close a specific stream with a write-side FIN (peer Recv sees EOF).
    int (*close_stream)(void *userdata, pigeon_stream_handle *handle);
    // Abort a stream with RESET_STREAM (peer Recv errors). Optional;
    // NULL falls back to close_stream.
    int (*reset_stream)(void *userdata, pigeon_stream_handle *handle);
} pigeon_transport;

// recv_on_stream's return value for a clean transport-level end of the
// peer's direction (QUIC STREAM FIN with no partial message pending).
#define PIGEON_TRANSPORT_STREAM_END 1

// --- Crypto ---

// Generate an X25519 key pair. Returns 0 on success, -1 on error.
int pigeon_generate_keypair(pigeon_keypair *kp);

// Rebuild an X25519 key pair from its 32-byte private key (for callers
// that store only the private key). Returns 0 on success, -1 on error.
int pigeon_keypair_from_private(pigeon_keypair *kp, const uint8_t *private_key);

// Zero n bytes at buf in a way the compiler cannot elide. For wiping
// private keys and capabilities held by language bindings.
void pigeon_secure_zero(void *buf, size_t n);

// Fill buf with n cryptographically-secure random bytes. Used to mint the
// per-session activation nonce (see PIGEON_AUTH_NONCE_LEN in activation.h).
void pigeon_random_bytes(uint8_t *buf, size_t n);

// PROTOCOL v1 ONLY (removed by 🎯T73.8): the v1 6-digit code from two
// sorted public keys, still used by the Kotlin SDK's v1 pairing. The v2
// code comes from the final handshake hash (pigeon_pairing_code).
// Order-independent. Writes a null-terminated 7-byte string to out_code.
int pigeon_derive_confirmation_code(const uint8_t *pub_a,
                                    const uint8_t *pub_b,
                                    char *out_code);

// --- Relay ownership proof (🎯T73.10) ---
//
// Registering or listening on an instance ID requires proof of the
// X25519 private key the ID is derived from:
//
//   instance_id = base64url-nopad(SHA-256(public_key)[:16])
//
// The relay sends a 32-byte ephemeral public key R; the peer replies
// with S || tag (PIGEON_RELAY_AUTH_PROOF_LEN bytes), where S is its
// static public key and
//
//   key = HKDF-SHA256(X25519(s, R), salt = empty, info = "pigeon/v2/relay-auth")
//   tag = HMAC-SHA256(key, role || uvarint(len(id)) || id || R || S)
//
// A register with an empty instance ID skips the proof; the relay
// appends a PIGEON_LISTEN_CAPABILITY_LEN-byte listen capability to the
// register ack, and listens on that ID reply with it instead.

#define PIGEON_RELAY_AUTH_ROLE_REGISTER 0x01
#define PIGEON_RELAY_AUTH_ROLE_LISTEN   0x02
#define PIGEON_RELAY_AUTH_CHALLENGE_LEN 32
#define PIGEON_RELAY_AUTH_PROOF_LEN     64
#define PIGEON_LISTEN_CAPABILITY_LEN    32

// Instance-ID length (excluding NUL) for a key-derived ID.
#define PIGEON_INSTANCE_ID_LEN 22

// Derive the instance ID for a 32-byte X25519 public key. Writes a
// NUL-terminated string into out (out_cap must be > PIGEON_INSTANCE_ID_LEN).
// Returns 0 on success, -1 on error.
int pigeon_instance_id_from_public_key(const uint8_t *public_key,
                                       char *out, size_t out_cap);

// Compute the reply to a relay ownership challenge. role is
// PIGEON_RELAY_AUTH_ROLE_REGISTER or _LISTEN; challenge is the relay's
// PIGEON_RELAY_AUTH_CHALLENGE_LEN-byte ephemeral public key. Writes
// PIGEON_RELAY_AUTH_PROOF_LEN bytes (S || tag) to out_proof. Returns 0
// on success, -1 on error (including an all-zero DH result).
int pigeon_relay_auth_proof(const pigeon_keypair *identity,
                            uint8_t role,
                            const char *instance_id, size_t instance_id_len,
                            const uint8_t *challenge,
                            uint8_t *out_proof);

// --- Wire framing ---

// Write a 4-byte big-endian length prefix + payload to buf.
// Returns total written length (4 + len), or -1 if buf_len is insufficient.
int pigeon_frame_message(const uint8_t *payload, size_t len,
                         uint8_t *buf, size_t buf_len);

// Read the length prefix from a 4-byte buffer. Returns the payload length.
uint32_t pigeon_read_frame_length(const uint8_t *buf);

// --- Multi-channel wire helpers (post-T22) ---
//
// Maximum number of bytes a Go-style unsigned varint can take (10 bytes
// covers uint64). Matches encoding/binary.MaxVarintLen64.
#define PIGEON_MAX_VARINT_LEN 10

// Maximum size of an unencrypted stream-header: varint name-len +
// 256 bytes name. Under T45 there is no clientTag prefix — each
// session rides its own end-to-end QUIC pipe.
#define PIGEON_MAX_STREAM_HEADER (PIGEON_MAX_VARINT_LEN + 256)

// Encode an unsigned varint (Go's binary.PutUvarint format) into buf.
// Returns number of bytes written, or -1 if buf_len is insufficient.
// Each byte stores 7 bits of value; the high bit signals continuation.
int pigeon_uvarint_encode(uint64_t v, uint8_t *buf, size_t buf_len);

// Decode an unsigned varint from buf. On success, writes the decoded
// value to *out and returns the number of bytes consumed (1..10).
// Returns 0 if buf is too short, -1 if the encoding overflows uint64.
int pigeon_uvarint_decode(const uint8_t *buf, size_t buf_len, uint64_t *out);

// Stream-header encoder/decoder moved to wire_gen.h (protogen-
// generated from protocol/wireformats.yaml): see
// pigeon_wire_stream_header_encode, pigeon_wire_stream_header_decode.
// Under T45 the header is just [varint name-len][name].

// --- Status codes ---
//
// The session, stream and datagram calls return 0 (or a length) on
// success and one of these on failure. Codes marked "aborts" also
// abort the session (docs/protocol-v2.md section 14): its keys are
// wiped and every later call returns PIGEON_ERR_ABORTED.

#define PIGEON_OK                  0
#define PIGEON_ERR                (-1)  // bad argument, allocation or transport failure
#define PIGEON_ERR_WRONG_CHANNEL  (-2)  // datagram for another declared channel (consumed)
#define PIGEON_ERR_EOF            (-3)  // the peer closed its direction with a verified close record
#define PIGEON_ERR_TRUNCATED      (-4)  // the stream ended (FIN) without a close record
#define PIGEON_ERR_RESET          (-5)  // the stream was reset, or the transport failed
#define PIGEON_ERR_AUTH           (-6)  // a record failed authentication (aborts)
#define PIGEON_ERR_PROTOCOL       (-7)  // the peer broke the record protocol (aborts)
#define PIGEON_ERR_EXHAUSTED      (-8)  // a counter would reach 2^64-1: reconnect
#define PIGEON_ERR_ABORTED        (-9)  // the session was aborted earlier
#define PIGEON_ERR_NAME           (-10) // invalid stream name; nothing was sent
#define PIGEON_ERR_TOO_LARGE      (-11) // message over the record or datagram limit, or buffer too small
#define PIGEON_ERR_HANDSHAKE      (-12) // key confirmation failed; no session was created
#define PIGEON_ERR_SESSION_LOST   (-13) // the connection ended without a primary close record
#define PIGEON_ERR_REJECTED       (-14) // pairing: a verdict was reject; nothing is stored
#define PIGEON_ERR_TOKEN_EXPIRED  (-15) // pairing: the token has expired
#define PIGEON_ERR_TOKEN_USED     (-16) // pairing: the token's psk was already consumed
#define PIGEON_ERR_MALFORMED      (-17) // a token or stored record failed to decode or check
#define PIGEON_ERR_STATE          (-18) // a call out of order (e.g. a pairing code before the handshake)

// --- Sessions (protocol v2) ---
//
// A pigeon_session is one end-to-end association between two peers,
// built ONLY from a completed Noise handshake (noise.h): there is no
// way to make one from raw keys and no plaintext mode (🎯T73 decision
// 7). Its record layer is docs/protocol-v2.md sections 11 and 12:
//
//   * every stream has its own keys, derived from the handshake's
//     directional master keys, the opener's role and a stream number
//     the opener allocates; the receiver rejects a number it has seen;
//   * the stream name travels only inside the first sealed record;
//   * each record's type (data or close) is authenticated, and a stream
//     that ends without a close record is reported as truncated;
//   * datagrams carry an explicit sequence number checked against a
//     64-entry replay window, with the channel ID and fragment header
//     inside the ciphertext.
//
// Threading: send-side calls (open, send, close, datagram send) may run
// concurrently from any thread; each stream's receive side and the
// datagram receive side each accept one caller at a time, which may run
// concurrently with senders. Free streams before their session.

#define PIGEON_MAX_DATAGRAM_CHANNELS 16
#define PIGEON_MAX_NAME_LEN 64

// Stream names are 1..PIGEON_MAX_STREAM_NAME_LEN bytes of UTF-8.
#define PIGEON_MAX_STREAM_NAME_LEN 64

// The largest application message in one stream record:
// PIGEON_MAX_MSG - 1 (type) - 16 (tag).
#define PIGEON_MAX_RECORD_PLAINTEXT (PIGEON_MAX_MSG - 17)

// Maximum number of peer-opened streams buffered per session while the
// application waits for a differently-named stream.
#define PIGEON_SESSION_MAX_INCOMING 8

typedef struct {
    char     name[PIGEON_MAX_NAME_LEN];
    uint64_t channel_id;
} pigeon_dgchannel_def;

// pigeon_listen_owner_fn closes / frees the resources behind the owner
// cookie a listen-dialer hands to an adopted session (see the Listener
// API below).
typedef void (*pigeon_listen_owner_fn)(void *owner);

typedef struct pigeon_session pigeon_session;
typedef struct pigeon_stream pigeon_stream;

// Metadata for one delivered datagram part (🎯T59). Whole messages have
// total=1, index=0 and msg_id=0. Parts of a split message share msg_id
// and are delivered as each QUIC datagram arrives (no reassembly).
typedef struct {
    uint32_t msg_id;
    uint16_t index;
    uint16_t total;
} pigeon_datagram_part;

// A pre-declared datagram channel of a session. Holds no key material.
typedef struct {
    pigeon_session *session;
    uint64_t        channel_id;
    char            name[PIGEON_MAX_NAME_LEN];
} pigeon_datagram;

typedef struct {
    // The finished handshake (pigeon_noise_handshake_finish). The
    // session moves its traffic keys out; the caller still frees it
    // (it keeps the handshake hash and the remote static key). The
    // session's role is the handshake's role.
    struct pigeon_noise_result *handshake;
    // The transport the session runs on; its vtable is copied.
    const pigeon_transport     *transport;
    // The stream the handshake ran on: the primary stream (section 4).
    pigeon_stream_handle       *primary;
    // Pre-agreed datagram channels; both peers declare the same list.
    const pigeon_dgchannel_def *datagrams;
    size_t                      datagram_count;
} pigeon_session_args;

// Build a session from a finished handshake and run key confirmation
// (section 7). The initiator sends the confirm record on the primary
// stream before returning. The responder reads the primary stream until
// the confirm record verifies, and fails with PIGEON_ERR_HANDSHAKE (no
// session) if it does not. Returns 0 and writes *out on success.
int pigeon_session_new(const pigeon_session_args *args, pigeon_session **out);

// Close gracefully (section 13): send a close record on the primary
// stream, then FIN it. Idempotent. Does not free the session.
int pigeon_session_close(pigeon_session *s);

// Read the primary stream for the peer's close record. Returns 0 on a
// verified close, PIGEON_ERR_SESSION_LOST if the stream ended without
// one, or an aborting error if the peer sent anything else.
int pigeon_session_await_close(pigeon_session *s);

// Tear down: close an adopted transport (pigeon_listener_accept), wipe
// every key and free. Does not send a close record (call
// pigeon_session_close first for a graceful end). NULL is ignored.
void pigeon_session_free(pigeon_session *s);

// True once the session has aborted (section 14).
bool pigeon_session_aborted(const pigeon_session *s);

// Datagrams dropped by the replay window, the tag check, plaintext
// validation or an undeclared channel ID (section 12.5).
uint64_t pigeon_session_datagrams_dropped(const pigeon_session *s);

// The largest QUIC datagram the transport carries (default 1200). Sends
// split payloads into parts sized from it. Returns -1 if max is too
// small to carry the 40-byte overhead plus one payload byte.
int pigeon_session_set_max_datagram_payload(pigeon_session *s, size_t max);

// Open a fresh named stream. The name is 1..PIGEON_MAX_STREAM_NAME_LEN
// bytes of UTF-8; anything else returns PIGEON_ERR_NAME and sends
// nothing. Writes the stream-open frame (section 11.5) at once. Returns
// PIGEON_ERR_EXHAUSTED when stream numbers run out.
int pigeon_session_open_stream(pigeon_session *s,
                               const char *name,
                               pigeon_stream **out_stream);

// Pull the next peer-opened stream with the given name off the
// session's transport. Streams that arrive with another name are
// buffered (up to PIGEON_SESSION_MAX_INCOMING; beyond that, reset).
// A first frame with a seen, zero or too-old stream number, a bad tag
// or an invalid name aborts the session (section 11.6).
int pigeon_session_accept_incoming_stream(pigeon_session *s,
                                          const char *name,
                                          pigeon_stream **out_stream);

// Accept the next peer-opened stream whatever its name (buffered
// streams first). Same errors as pigeon_session_accept_incoming_stream;
// PIGEON_ERR when the transport has no stream to accept.
int pigeon_session_accept_next_stream(pigeon_session *s, pigeon_stream **out_stream);

// The stream's name (NUL-terminated).
const char *pigeon_stream_name(const pigeon_stream *st);

// Seal and send one application message (at most
// PIGEON_MAX_RECORD_PLAINTEXT bytes). Returns 0 or an error.
int pigeon_stream_send(pigeon_stream *st, const uint8_t *msg, size_t msg_len);

// Receive the next message into buf. Returns its length, or
// PIGEON_ERR_EOF after the peer's verified close record,
// PIGEON_ERR_TRUNCATED if the stream ended without one,
// PIGEON_ERR_RESET on a reset, or another error.
int pigeon_stream_recv(pigeon_stream *st, uint8_t *buf, size_t buf_len);

// End this side's direction: send a close record, then FIN.
int pigeon_stream_close_write(pigeon_stream *st);

// Same as pigeon_stream_close_write.
int pigeon_stream_close(pigeon_stream *st);

// Abort the stream (RESET_STREAM). Falls back to close_stream if the
// transport does not implement reset_stream.
int pigeon_stream_reset(pigeon_stream *st);

// Wipe the stream's keys and free it. Does not touch the transport
// stream: close or reset it first. NULL is ignored.
void pigeon_stream_free(pigeon_stream *st);

// Look up a pre-declared datagram channel by name. Returns 0 on
// success and populates *out, -1 if the name isn't declared.
int pigeon_session_get_datagram(pigeon_session *s,
                                const char *name,
                                pigeon_datagram *out);

// Send a logical message on the channel (section 12). A payload that
// fits one datagram goes whole; a larger one is split into at most
// 65535 parts, each sealed with its own sequence number.
int pigeon_datagram_send(pigeon_datagram *d,
                         const uint8_t *payload, size_t payload_len);

// Receive the next datagram part. Datagrams that fail the replay
// window, the tag or plaintext checks, or name an undeclared channel,
// are dropped and counted, and the call reads the next one. Returns the
// chunk length and fills *part; PIGEON_ERR_WRONG_CHANNEL if the next
// valid datagram belongs to another declared channel (it is consumed);
// or an error from the transport.
int pigeon_datagram_recv(pigeon_datagram *d,
                         uint8_t *buf, size_t buf_len,
                         pigeon_datagram_part *part);

// --- pigeon_connect_on_transport (v1 activation; replaced by 🎯T73.4) ---
//
// Bring up a client-side session against a paired backend over a
// transport whose primary stream is already bridged: run the v1
// auth_request / auth_ok activation for device_id, then build a v2
// session on the primary stream from keys derived from `record`. Both
// `record` and `device_id` are required; pairing uses the pairing pipe
// below instead. The caller owns `transport` (and `primary_handle`);
// pigeon_session_free does NOT close them.
//
// Returns 0 on success and writes *out_session.
int pigeon_connect_on_transport(const pigeon_transport *transport,
                                pigeon_stream_handle *primary_handle,
                                const char *peer_instance_id,
                                const char *device_id,
                                const pigeon_v1_pairing_record *record,
                                const pigeon_dgchannel_def *datagrams,
                                size_t datagram_count,
                                pigeon_session **out_session);

// --- Pairing pipe ---
//
// PROTOCOL v1 ONLY (removed by 🎯T73.7 / 🎯T73.8): the primary stream
// of a v1 pairing connection, used by the Swift and Kotlin SDKs' v1 JSON
// ceremony. It sends the v1 arrival marker, which v2 removed. v2 pairing
// runs on the bridged primary stream directly (pigeon/pairing.h).

typedef struct {
    pigeon_transport      transport;
    pigeon_stream_handle *primary;
} pigeon_pairing_pipe;

// Bind a pipe to a bridged primary stream and send the v1 arrival
// marker (an empty message) that tells the acceptor a client is here.
int pigeon_pairing_pipe_connect(pigeon_pairing_pipe *out,
                                const pigeon_transport *transport,
                                pigeon_stream_handle *primary);

// Send one ceremony message on the pipe.
int pigeon_pairing_pipe_send(const pigeon_pairing_pipe *p,
                             const uint8_t *msg, size_t len);

// Receive one ceremony message. Returns its length or -1.
int pigeon_pairing_pipe_recv(const pigeon_pairing_pipe *p,
                             uint8_t *buf, size_t buf_len);

// --- Pairing ceremony (protocol v2) ---
//
// See pigeon/pairing.h: tokens, the Noise_IKpsk2 "pair" handshake, the
// confirmation code, verdicts and the stored pairing record. The
// generated ceremony machines (pairingceremony_gen.h) are stepped by
// pairing_driver_fsm.c.

// --- v1 PairingRecord serialisation (PROTOCOL v1 ONLY; removed by 🎯T73.4) ---
// Still read by the v1 activation path of the Kotlin SDK. The v2 record
// ("PGR" version 2) is pigeon_pairing_record_encode / _decode.
// Fixed-schema, zero-alloc format:
//   [0]     magic byte 0x50 ('P')
//   [1]     magic byte 0x47 ('G')
//   [2]     magic byte 0x52 ('R')
//   [3]     version byte (1)
//   [4..67]   peer_instance_id (64 bytes, null-padded)
//   [68..323] relay_url (256 bytes, null-padded)
//   [324..355] local_private_key (32 bytes)
//   [356..387] local_public_key (32 bytes)
//   [388..419] peer_public_key (32 bytes)
// Total: 420 bytes.

#define PIGEON_V1_PAIRING_RECORD_SIZE 420

// Serialise rec into buf. Returns PIGEON_V1_PAIRING_RECORD_SIZE on success,
// or -1 if buf_len < PIGEON_V1_PAIRING_RECORD_SIZE.
int pigeon_v1_pairing_record_serialize(const pigeon_v1_pairing_record *rec,
                                    uint8_t *buf, size_t buf_len);

// Deserialise rec from buf. Returns PIGEON_V1_PAIRING_RECORD_SIZE on success,
// or -1 if buf_len < PIGEON_V1_PAIRING_RECORD_SIZE or the header is malformed.
int pigeon_v1_pairing_record_deserialize(pigeon_v1_pairing_record *rec,
                                      const uint8_t *buf, size_t buf_len);

// --- Multi-client Listener (post-T32.2) ---
//
// The Listener mirrors Go's pigeon.Register / Listener.Accept under
// T45's remote-Listen L1 model (docs/DESIGN.md §3). A backend holds
// one register control connection open for the instance's lifetime,
// then dials a fresh `listen` connection per client. The relay matches
// each arriving client to a parked listen and bridges the two QUIC
// connections end-to-end, so every accepted Session rides its OWN
// pipe — there is no shared connection or per-client clientTag demux.
//
// The listener does not own the transports itself; instead it holds a
// `dial_listen` callback that produces a fresh listen transport on
// each accept. pigeon_register wires this to an ngtcp2 dialer
// (PIGEON_ROLE_LISTEN); tests wire it to a loopback dialer. The
// callback owns the heap memory for each transport and the listener
// hands that ownership to the resulting Session.
//
// Threading: per docs/DESIGN.md §5, the C ABI is "single-threaded,
// caller-owns-concurrency". pigeon_listener_accept does its work
// synchronously on the calling thread — it dials a listen, runs the
// activation handshake, and returns one Session bound to that pipe.
//
// Memory: each accepted Session OWNS its own listen transport and
// closes it on pigeon_session_free. The application is responsible
// for freeing accepted Sessions (call pigeon_session_free). The
// register control connection is owned by the listener and torn down
// by pigeon_listener_close.

// Opaque listener handle. Definition lives in c/src/listener.c.
typedef struct pigeon_listener pigeon_listener;

// pigeon_resolve_device_fn looks up a connecting client's
// PairingRecord by its device ID. Identical to the typedef of the
// same name in activation.h — repeated here (C11 allows redundant
// typedefs of the same shape) so the listener API doesn't require
// the activation header. Return 0 on success (out_record populated
// as a pigeon_v1_pairing_record*), -1 to reject the client.
typedef int (*pigeon_resolve_device_fn)(void *userdata,
                                        const char *device_id,
                                        void *out_record);

// pigeon_listen_dialer dials one fresh `listen` connection for the
// instance and waits for the relay to bridge a client onto it. On
// success it must:
//   * fill *out_transport with the listen connection's transport vtable,
//   * write the bridged primary stream handle into *out_primary,
//   * write an opaque owner cookie into *out_owner (passed back to the
//     close/free hooks when the Session that adopts this transport is
//     torn down).
// Returns 0 on success, -1 on dial/bridge failure. Invoked
// synchronously from pigeon_listener_accept on the caller's thread.
typedef int (*pigeon_listen_dialer)(void *userdata,
                                    pigeon_transport *out_transport,
                                    pigeon_stream_handle **out_primary,
                                    void **out_owner);

// (pigeon_listen_owner_fn is declared above, with the session API.)
// owner_close
// is called first (tear down the QUIC connection), then owner_free
// (release the heap).

// Initialise a listener around a register control transport and a
// listen-dialer. The control transport is kept open for the instance's
// lifetime (no traffic flows on it). `instance_id` is the relay-
// assigned (or self-assigned) instance ID this listener advertises.
//
// `dial_listen` / `dial_userdata` produce a fresh bridged listen
// connection on each accept (see pigeon_listen_dialer). `owner_close`
// / `owner_free` tear down the per-listen transport when its Session
// closes.
//
// `pairing` is the per-client device-id → PairingRecord lookup,
// invoked synchronously on the accept thread when a client's
// auth_request arrives. `datagrams` declares the named datagram
// channels available on each accepted session.
//
// Returns 0 on success and writes the listener handle into *out; the
// listener is heap-allocated and must be released with
// pigeon_listener_close. Returns -1 on validation failure.
int pigeon_listener_init(pigeon_listener **out,
                         const pigeon_transport *control,
                         const char *instance_id,
                         pigeon_listen_dialer dial_listen,
                         void *dial_userdata,
                         pigeon_listen_owner_fn owner_close,
                         pigeon_listen_owner_fn owner_free,
                         pigeon_resolve_device_fn pairing,
                         void *pairing_userdata,
                         const pigeon_dgchannel_def *datagrams,
                         size_t datagram_count);

// Return the listener's relay-assigned instance ID. The pointer
// remains valid for the listener's lifetime.
const char *pigeon_listener_instance_id(const pigeon_listener *l);

// Dial a fresh listen connection, wait for the relay to bridge a
// client onto it, run the v1 auth_request / auth_ok activation against
// the resolver supplied to pigeon_listener_init (replaced by the v2
// session handshake in 🎯T73.4), and return a v2 session on that pipe.
// The session exists only after the client's confirm record verifies.
//
// Returns 0 on success and writes the heap-allocated session pointer
// into *out_session. The session owns its listen transport; the caller
// owns the session and must release it with pigeon_session_free
// (which closes the underlying transport). Returns -1 on dial /
// activation failure or listener shutdown.
int pigeon_listener_accept(pigeon_listener *l, pigeon_session **out_session);

// Tear down the listener: close the register control transport and
// free the listener struct itself. Idempotent on NULL. Sessions
// already returned by pigeon_listener_accept are independently owned
// and unaffected — free them via pigeon_session_free.
void pigeon_listener_close(pigeon_listener *l);

// --- pigeon_register convenience (high-level) ---
//
// `pigeon_register` is a thin wrapper that dials the register control
// connection (PIGEON_ROLE_REGISTER) and wires an ngtcp2 listen-dialer
// (PIGEON_ROLE_LISTEN) into pigeon_listener_init. It lives in a
// separate compilation unit (c/src/listener_ngtcp2.c) because it
// depends on ngtcp2 + quictls (vendored under c/vendor/), which the
// amalgamated build does not link. Builds that need this entry point
// link c/src/listener.c + c/src/listener_ngtcp2.c +
// c/src/ngtcp2_transport.c against the vendored libs (see
// test-c-ngtcp2 in the Makefile).
//
// On success, writes the listener handle into *out_listener, the
// relay-assigned instance ID into out_instance_id (NUL-terminated;
// truncated if the buffer is too small), and returns 0. The listener
// owns the register control transport; pigeon_listener_close tears it
// down. Each accepted Session owns its own listen transport.
//
// self_instance_id NULL/"" asks the relay to assign a random ID (pairing-
// time instances); identity may then be NULL, and the listener's listen
// dials present the capability the relay returns. A non-empty
// self_instance_id must be derived from identity (see
// pigeon_instance_id_from_public_key), which answers the relay's
// ownership challenge on the register and on every listen dial. The
// listener keeps a copy of identity and wipes it on close.
int pigeon_register(const char *relay_host,
                    const char *relay_port,
                    const char *self_instance_id,  // may be NULL
                    const pigeon_keypair *identity, // required with self_instance_id
                    const char *token,             // may be NULL
                    pigeon_resolve_device_fn pairing,
                    void *pairing_userdata,
                    const pigeon_dgchannel_def *datagrams,
                    size_t datagram_count,
                    pigeon_listener **out_listener,
                    char *out_instance_id, size_t out_instance_id_cap);

// --- pigeon_connect convenience (high-level, T32.4) ---
//
// `pigeon_connect` is the client-side mirror of `pigeon_register`:
// brings up an ngtcp2 transport (PIGEON_ROLE_CONNECT), binds the
// primary QUIC stream as a multi-channel slot, and runs the v1
// auth_request / auth_ok activation via pigeon_connect_on_transport
// (`record` and `device_id` are required). Lives in the same
// compilation unit as pigeon_register because both depend on the
// ngtcp2 transport.
//
// On success, *out_conn points to a freshly allocated pigeon_connection
// that owns the underlying ngtcp2 transport and the resulting
// pigeon_session. Use pigeon_connect_session() to obtain the session
// pointer (suitable for pigeon_session_open_stream et al), and call
// pigeon_connect_close() when finished — it tears down the session,
// closes the ngtcp2 transport, and frees the connection struct.

// Opaque connection handle. Owns one ngtcp2 transport + one session.
typedef struct pigeon_connection pigeon_connection;

int pigeon_connect(const char *relay_host,
                   const char *relay_port,
                   const char *peer_instance_id,
                   const char *device_id,
                   const char *token, // may be NULL
                   const pigeon_v1_pairing_record *record,
                   const pigeon_dgchannel_def *datagrams,
                   size_t datagram_count,
                   pigeon_connection **out_conn);

// Return the connection's session pointer. The session is owned by
// the connection; do NOT call pigeon_session_free on it. Stays valid
// until pigeon_connect_close().
pigeon_session *pigeon_connect_session(pigeon_connection *c);

// Tear down the connection: close the session, close the underlying
// ngtcp2 transport, free the connection struct. Idempotent on NULL.
// Before calling, stop initiating session operations and join every active
// pigeon_stream_* / pigeon_datagram_* call. Closing the underlying transport
// joins its vtable calls, but cannot keep this high-level session alive while
// pigeon_connect_close frees the containing connection allocation.
void pigeon_connect_close(pigeon_connection *c);

#endif // PIGEON_H

#ifndef PIGEON_H_AMALGAMATED_EXTRAS
#define PIGEON_H_AMALGAMATED_EXTRAS

// --- SessionMachine declarations (from session_gen.h) ---





// Session backend states.
typedef enum {
	PIGEON_BACKEND_IDLE = 0,
	PIGEON_BACKEND_GENERATE_TOKEN,
	PIGEON_BACKEND_REGISTER_RELAY,
	PIGEON_BACKEND_WAITING_FOR_CLIENT,
	PIGEON_BACKEND_DERIVE_SECRET,
	PIGEON_BACKEND_SEND_ACK,
	PIGEON_BACKEND_WAITING_FOR_CODE,
	PIGEON_BACKEND_VALIDATE_CODE,
	PIGEON_BACKEND_STORE_PAIRED,
	PIGEON_BACKEND_PAIRED,
	PIGEON_BACKEND_AUTH_CHECK,
	PIGEON_BACKEND_SESSION_ACTIVE,
	PIGEON_BACKEND_RELAY_CONNECTED,
	PIGEON_BACKEND_CANDIDATES_ADVERTISED,
	PIGEON_BACKEND_ALT_ACTIVE,
	PIGEON_BACKEND_RELAY_BACKOFF,
	PIGEON_BACKEND_ALT_DEGRADED,
	PIGEON_BACKEND_STATE_COUNT
} pigeon_backend_state;

// Session client states.
typedef enum {
	PIGEON_CLIENT_IDLE = 0,
	PIGEON_CLIENT_OBTAIN_BACKCHANNEL_SECRET,
	PIGEON_CLIENT_CONNECT_RELAY,
	PIGEON_CLIENT_GEN_KEY_PAIR,
	PIGEON_CLIENT_WAIT_ACK,
	PIGEON_CLIENT_E2E_READY,
	PIGEON_CLIENT_SHOW_CODE,
	PIGEON_CLIENT_WAIT_PAIR_COMPLETE,
	PIGEON_CLIENT_PAIRED,
	PIGEON_CLIENT_RECONNECT,
	PIGEON_CLIENT_SEND_AUTH,
	PIGEON_CLIENT_SESSION_ACTIVE,
	PIGEON_CLIENT_RELAY_CONNECTED,
	PIGEON_CLIENT_PAIR_DIALING,
	PIGEON_CLIENT_PAIR_CHECKING,
	PIGEON_CLIENT_ALT_ACTIVE,
	PIGEON_CLIENT_RELAY_FALLBACK,
	PIGEON_CLIENT_STATE_COUNT
} pigeon_client_state;

// Session relay states.
typedef enum {
	PIGEON_RELAY_IDLE = 0,
	PIGEON_RELAY_BACKEND_REGISTERED,
	PIGEON_RELAY_BRIDGED,
	PIGEON_RELAY_STATE_COUNT
} pigeon_relay_state;

// Session message types.
typedef enum {
	PIGEON_SESSION_MSG_PAIR_HELLO = 0,
	PIGEON_SESSION_MSG_PAIR_HELLO_ACK,
	PIGEON_SESSION_MSG_PAIR_CONFIRM,
	PIGEON_SESSION_MSG_PAIR_COMPLETE,
	PIGEON_SESSION_MSG_AUTH_REQUEST,
	PIGEON_SESSION_MSG_AUTH_OK,
	PIGEON_SESSION_MSG_CANDIDATES,
	PIGEON_SESSION_MSG_PAIR_CHECK,
	PIGEON_SESSION_MSG_PAIR_CHECK_ACK,
	PIGEON_SESSION_MSG_PATH_PING,
	PIGEON_SESSION_MSG_PATH_PONG,
	PIGEON_SESSION_MSG_COUNT
} session_msg_type;

// Session guards.
typedef enum {
	PIGEON_SESSION_GUARD_TOKEN_VALID = 0,
	PIGEON_SESSION_GUARD_TOKEN_INVALID,
	PIGEON_SESSION_GUARD_CODE_CORRECT,
	PIGEON_SESSION_GUARD_CODE_WRONG,
	PIGEON_SESSION_GUARD_DEVICE_KNOWN,
	PIGEON_SESSION_GUARD_DEVICE_UNKNOWN,
	PIGEON_SESSION_GUARD_NONCE_FRESH,
	PIGEON_SESSION_GUARD_CHALLENGE_VALID,
	PIGEON_SESSION_GUARD_CHALLENGE_INVALID,
	PIGEON_SESSION_GUARD_ALT_ENABLED,
	PIGEON_SESSION_GUARD_ALT_DISABLED,
	PIGEON_SESSION_GUARD_LOCAL_CANDIDATES_AVAILABLE,
	PIGEON_SESSION_GUARD_UNDER_MAX_FAILURES,
	PIGEON_SESSION_GUARD_AT_MAX_FAILURES,
	PIGEON_SESSION_GUARD_COUNT
} session_guard_id;

// Session actions.
typedef enum {
	PIGEON_SESSION_ACTION_GENERATE_TOKEN = 0,
	PIGEON_SESSION_ACTION_REGISTER_RELAY,
	PIGEON_SESSION_ACTION_DERIVE_SECRET,
	PIGEON_SESSION_ACTION_STORE_DEVICE,
	PIGEON_SESSION_ACTION_VERIFY_DEVICE,
	PIGEON_SESSION_ACTION_ACTIVATE_LAN,
	PIGEON_SESSION_ACTION_FALLBACK_TO_RELAY,
	PIGEON_SESSION_ACTION_RESET_FAILURES,
	PIGEON_SESSION_ACTION_SEND_PAIR_HELLO,
	PIGEON_SESSION_ACTION_STORE_SECRET,
	PIGEON_SESSION_ACTION_DIAL_CANDIDATE,
	PIGEON_SESSION_ACTION_BRIDGE_STREAMS,
	PIGEON_SESSION_ACTION_UNBRIDGE,
	PIGEON_SESSION_ACTION_COUNT
} session_action_id;

// Session events.
typedef enum {
	PIGEON_SESSION_EVENT_APP_SEND = 0,
	PIGEON_SESSION_EVENT_APP_RECV,
	PIGEON_SESSION_EVENT_APP_SEND_DATAGRAM,
	PIGEON_SESSION_EVENT_APP_RECV_DATAGRAM,
	PIGEON_SESSION_EVENT_APP_CLOSE,
	PIGEON_SESSION_EVENT_APP_FORCE_FALLBACK,
	PIGEON_SESSION_EVENT_RELAY_STREAM_DATA,
	PIGEON_SESSION_EVENT_RELAY_STREAM_ERROR,
	PIGEON_SESSION_EVENT_RELAY_DATAGRAM,
	PIGEON_SESSION_EVENT_ALT_STREAM_DATA,
	PIGEON_SESSION_EVENT_ALT_STREAM_ERROR,
	PIGEON_SESSION_EVENT_ALT_DATAGRAM,
	PIGEON_SESSION_EVENT_DIAL_OK,
	PIGEON_SESSION_EVENT_DIAL_FAILED,
	PIGEON_SESSION_EVENT_PAIR_CHECK_OK,
	PIGEON_SESSION_EVENT_PING_TIMEOUT,
	PIGEON_SESSION_EVENT_PING_TICK,
	PIGEON_SESSION_EVENT_BACKOFF_EXPIRED,
	PIGEON_SESSION_EVENT_CANDIDATES_TIMEOUT,
	PIGEON_SESSION_EVENT_CLI_INIT_PAIR,
	PIGEON_SESSION_EVENT_TOKEN_CREATED,
	PIGEON_SESSION_EVENT_RELAY_REGISTERED,
	PIGEON_SESSION_EVENT_ECDH_COMPLETE,
	PIGEON_SESSION_EVENT_SIGNAL_CODE_DISPLAY,
	PIGEON_SESSION_EVENT_CLI_CODE_ENTERED,
	PIGEON_SESSION_EVENT_CHECK_CODE,
	PIGEON_SESSION_EVENT_FINALISE,
	PIGEON_SESSION_EVENT_VERIFY,
	PIGEON_SESSION_EVENT_SESSION_ESTABLISHED,
	PIGEON_SESSION_EVENT_CANDIDATES_GATHERED,
	PIGEON_SESSION_EVENT_CANDIDATES_CHANGED,
	PIGEON_SESSION_EVENT_CANDIDATES_REFRESH_TICK,
	PIGEON_SESSION_EVENT_DISCONNECT,
	PIGEON_SESSION_EVENT_BACKCHANNEL_RECEIVED,
	PIGEON_SESSION_EVENT_SECRET_PARSED,
	PIGEON_SESSION_EVENT_RELAY_CONNECTED,
	PIGEON_SESSION_EVENT_KEY_PAIR_GENERATED,
	PIGEON_SESSION_EVENT_CODE_DISPLAYED,
	PIGEON_SESSION_EVENT_APP_LAUNCH,
	PIGEON_SESSION_EVENT_VERIFY_TIMEOUT,
	PIGEON_SESSION_EVENT_ALT_ERROR,
	PIGEON_SESSION_EVENT_RELAY_OK,
	PIGEON_SESSION_EVENT_BACKEND_REGISTER,
	PIGEON_SESSION_EVENT_CLIENT_CONNECT,
	PIGEON_SESSION_EVENT_CLIENT_DISCONNECT,
	PIGEON_SESSION_EVENT_BACKEND_DISCONNECT,
	PIGEON_SESSION_EVENT_RECV_PAIR_HELLO,
	PIGEON_SESSION_EVENT_RECV_AUTH_REQUEST,
	PIGEON_SESSION_EVENT_RECV_PAIR_CHECK,
	PIGEON_SESSION_EVENT_RECV_PATH_PONG,
	PIGEON_SESSION_EVENT_RECV_PAIR_HELLO_ACK,
	PIGEON_SESSION_EVENT_RECV_PAIR_CONFIRM,
	PIGEON_SESSION_EVENT_RECV_PAIR_COMPLETE,
	PIGEON_SESSION_EVENT_RECV_AUTH_OK,
	PIGEON_SESSION_EVENT_RECV_CANDIDATES,
	PIGEON_SESSION_EVENT_RECV_PAIR_CHECK_ACK,
	PIGEON_SESSION_EVENT_RECV_PATH_PING,
	PIGEON_SESSION_EVENT_COUNT
} session_event_id;

// Session commands.
typedef enum {
	PIGEON_SESSION_CMD_WRITE_ACTIVE_STREAM = 0,
	PIGEON_SESSION_CMD_SEND_ACTIVE_DATAGRAM,
	PIGEON_SESSION_CMD_SEND_PATH_PING,
	PIGEON_SESSION_CMD_SEND_PATH_PONG,
	PIGEON_SESSION_CMD_SEND_CANDIDATES,
	PIGEON_SESSION_CMD_SEND_PAIR_CHECK,
	PIGEON_SESSION_CMD_SEND_PAIR_CHECK_ACK,
	PIGEON_SESSION_CMD_DIAL_CANDIDATE,
	PIGEON_SESSION_CMD_DELIVER_RECV,
	PIGEON_SESSION_CMD_DELIVER_RECV_ERROR,
	PIGEON_SESSION_CMD_DELIVER_RECV_DATAGRAM,
	PIGEON_SESSION_CMD_START_ALT_STREAM_READER,
	PIGEON_SESSION_CMD_STOP_ALT_STREAM_READER,
	PIGEON_SESSION_CMD_START_ALT_DG_READER,
	PIGEON_SESSION_CMD_STOP_ALT_DG_READER,
	PIGEON_SESSION_CMD_START_MONITOR,
	PIGEON_SESSION_CMD_STOP_MONITOR,
	PIGEON_SESSION_CMD_START_PONG_TIMEOUT,
	PIGEON_SESSION_CMD_CANCEL_PONG_TIMEOUT,
	PIGEON_SESSION_CMD_START_BACKOFF_TIMER,
	PIGEON_SESSION_CMD_CLOSE_ALT_PATH,
	PIGEON_SESSION_CMD_SIGNAL_ALT_READY,
	PIGEON_SESSION_CMD_RESET_ALT_READY,
	PIGEON_SESSION_CMD_SET_CRYPTO_DATAGRAM,
	PIGEON_SESSION_CMD_COUNT
} session_cmd_id;

// Wire constants.
#define PIGEON_WIRE_DG_CONN_WHOLE ((uint8_t)0x00) // conn-level single-frame datagram
#define PIGEON_WIRE_DG_PING ((uint8_t)0x10) // health ping on direct path
#define PIGEON_WIRE_DG_PONG ((uint8_t)0x11) // health pong on direct path
#define PIGEON_WIRE_DG_CONN_FRAGMENT ((uint8_t)0x40) // conn-level multi-frame datagram
#define PIGEON_WIRE_DG_CHAN_WHOLE ((uint8_t)0x80) // channel single-frame datagram
#define PIGEON_WIRE_DG_CHAN_FRAGMENT ((uint8_t)0xC0) // channel multi-frame datagram
#define PIGEON_WIRE_FRAG_HEADER_SIZE 8 // fragment header: msgID(4) + fragIdx(2) + totalFrags(2)
#define PIGEON_WIRE_CHAN_ID_SIZE 2 // channel ID prefix size in bytes
#define PIGEON_WIRE_MAX_DATAGRAM_PAYLOAD 1200 // max payload per QUIC datagram (bytes)
#define PIGEON_WIRE_FRAGMENT_TIMEOUT_MS 5000 /* ms */ // fragment reassembly timeout
#define PIGEON_WIRE_FRAME_APP ((uint8_t)0x00) // application data
#define PIGEON_WIRE_FRAME_CANDIDATES ((uint8_t)0x01) // candidate set advertisement (relay control channel)
#define PIGEON_WIRE_FRAME_CUTOVER ((uint8_t)0x02) // transport cutover marker
#define PIGEON_WIRE_FRAME_PAIR_CHECK ((uint8_t)0x03) // candidate-pair connectivity-check challenge (on candidate pipe)
#define PIGEON_WIRE_FRAME_PAIR_CHECK_ACK ((uint8_t)0x04) // candidate-pair connectivity-check ack / implicit nomination (on candidate pipe)
#define PIGEON_WIRE_CAND_HOST "host" // host candidate (local interface address; what LAN-direct uses)
#define PIGEON_WIRE_CAND_SRFLX "srflx" // server-reflexive candidate (STUN-derived public address; Phase 1 STUN target)
#define PIGEON_WIRE_MAX_MESSAGE_SIZE 1048576 // max stream message size (1 MiB)
#define PIGEON_WIRE_LENGTH_PREFIX_SIZE 4 // big-endian length prefix size
#define PIGEON_WIRE_PING_INTERVAL_MS 5000 /* ms */ // health ping interval
#define PIGEON_WIRE_PONG_TIMEOUT_MS 4000 /* ms */ // pong reply timeout
#define PIGEON_WIRE_MAX_PING_FAILURES 3 // consecutive failures before fallback
#define PIGEON_WIRE_MAX_BACKOFF_LEVEL 5 // exponential backoff cap
#define PIGEON_WIRE_STREAM_CHANNEL_OPENER_SUFFIX ":o2a" // HKDF info suffix for opener→acceptor stream key
#define PIGEON_WIRE_STREAM_CHANNEL_ACCEPT_SUFFIX ":a2o" // HKDF info suffix for acceptor→opener stream key
#define PIGEON_WIRE_DG_CHANNEL_SEND_SUFFIX ":dg:send" // HKDF info suffix for datagram send key
#define PIGEON_WIRE_DG_CHANNEL_RECV_SUFFIX ":dg:recv" // HKDF info suffix for datagram recv key
#define PIGEON_WIRE_CHANNEL_ID_HASH_MULTIPLIER 31 // hash multiplier for channel name → uint16 ID

// Guard and action callback types.
typedef bool (*pigeon_guard_fn)(void *ctx);
typedef int  (*pigeon_action_fn)(void *ctx);
typedef void (*pigeon_change_fn)(const char *var_name, void *ctx);

// Session backend state machine.
typedef struct {
	pigeon_backend_state state;
	const char * current_token; // pairing token currently in play
	const char * backend_ecdh_pub; // backend ECDH public key
	const char * received_client_pub; // pubkey backend received in pair_hello
	const char * backend_shared_key; // ECDH key derived by backend
	const char * backend_code; // code computed by backend
	const char * received_code; // code entered via CLI
	int code_attempts; // failed code submission attempts
	const char * device_secret; // persistent device secret
	const char * received_device_id; // device_id from auth_request
	const char * received_auth_nonce; // nonce from auth_request
	bool secret_published; // whether token has been published via backchannel
	int ping_failures; // consecutive failed pings
	int backoff_level; // exponential backoff level
	const char * b_active_path; // backend active path
	const char * b_dispatcher_path; // backend datagram dispatcher binding
	const char * monitor_target; // health monitor target
	const char * alt_signal; // AltReady notification state
	pigeon_guard_fn guards[PIGEON_SESSION_GUARD_COUNT];
	pigeon_action_fn actions[PIGEON_SESSION_ACTION_COUNT];
	pigeon_change_fn on_change;
	void *userdata;
} pigeon_backend_machine;

void pigeon_backend_machine_init(pigeon_backend_machine *m);
int  pigeon_backend_handle_message(pigeon_backend_machine *m, session_msg_type msg);
int  pigeon_backend_step(pigeon_backend_machine *m, session_event_id event);

// Session client state machine.
typedef struct {
	pigeon_client_state state;
	const char * received_backend_pub; // pubkey client received in pair_hello_ack
	const char * client_shared_key; // ECDH key derived by client
	const char * client_code; // code computed by client
	const char * c_active_path; // client active path
	const char * c_dispatcher_path; // client datagram dispatcher binding
	const char * alt_signal; // AltReady notification state
	pigeon_guard_fn guards[PIGEON_SESSION_GUARD_COUNT];
	pigeon_action_fn actions[PIGEON_SESSION_ACTION_COUNT];
	pigeon_change_fn on_change;
	void *userdata;
} pigeon_client_machine;

void pigeon_client_machine_init(pigeon_client_machine *m);
int  pigeon_client_handle_message(pigeon_client_machine *m, session_msg_type msg);
int  pigeon_client_step(pigeon_client_machine *m, session_event_id event);

// Session relay state machine.
typedef struct {
	pigeon_relay_state state;
	const char * relay_bridge; // relay bridge state
	pigeon_guard_fn guards[PIGEON_SESSION_GUARD_COUNT];
	pigeon_action_fn actions[PIGEON_SESSION_ACTION_COUNT];
	pigeon_change_fn on_change;
	void *userdata;
} pigeon_relay_machine;

void pigeon_relay_machine_init(pigeon_relay_machine *m);
int  pigeon_relay_handle_message(pigeon_relay_machine *m, session_msg_type msg);
int  pigeon_relay_step(pigeon_relay_machine *m, session_event_id event);


// --- Activation handshake driver (from activation.h) ---

//
// Activation drives the session.yaml pairing-phase auth states
// (Paired -> AuthCheck -> SessionActive on the backend; Reconnect ->
// SendAuth -> SessionActive on the client) on a per-client
// SessionMachine. The machine instance is exclusive to this client
// connection -- no shared state between clients on the backend side.
//
// The exchange is two messages on the relay's primary stream,
// immediately after the stream-name binding header:
//
//	client  -> backend: auth_request{device_id}
//	backend -> client:  auth_ok{ok, reason?}
//
// Both messages are sent via the transport's send_on_stream /
// recv_on_stream callbacks (which handle the 4-byte big-endian
// length prefix). The wire format below is byte-for-byte identical
// to the Go-side activation.go shipped under T39.1.



// Activation's API surface only needs opaque pointers, so keep this
// header dependency-light — implementation files include the right
// generated headers for their TU.

#ifdef __cplusplus
extern "C" {
#endif

// Opaque type aliases. The driver functions take void* for the
// machine arguments so this header doesn't need to include
// session_gen.h. Caller passes a real `pigeon_backend_machine *` /
// `pigeon_client_machine *` (zero-initialised); activation.c casts
// internally. Same shape for the transport / stream / pairing-
// record types defined in pigeon.h.

// --- Wire constants (mirror activation.go) ---

// authMsgTagAuthRequest tags an auth_request payload.
#define PIGEON_AUTH_MSG_TAG_AUTH_REQUEST ((uint8_t)0x01)
// authMsgTagAuthOk tags an auth_ok payload.
#define PIGEON_AUTH_MSG_TAG_AUTH_OK      ((uint8_t)0x02)
// authOkAccepted is the ok flag value for an accepted activation.
#define PIGEON_AUTH_OK_ACCEPTED          ((uint8_t)0x01)
// authOkRejected is the ok flag value for a rejected activation
// (carries a reason string).
#define PIGEON_AUTH_OK_REJECTED          ((uint8_t)0x00)

// PIGEON_AUTH_MAX_DEVICE_ID is a hard cap on the device-id string we
// accept on the wire. Mirrors the Go side's implicit bound (device
// IDs in pigeon are 32-byte hex strings = 64 chars + NUL).
#define PIGEON_AUTH_MAX_DEVICE_ID 128

// PIGEON_AUTH_MAX_REASON is a hard cap on the reason string in a
// rejected auth_ok. Keeps wire decode bounded.
#define PIGEON_AUTH_MAX_REASON    256

// PIGEON_AUTH_NONCE_LEN is the length of the fresh per-session nonce the
// client mints and carries in auth_request. Both sides fold it into the
// session-key HKDF info so that concurrent or reconnecting sessions under
// one PairingRecord derive distinct AEAD keys (🎯T44.1). Client-contributed
// only: auth_ok carries no nonce.
#define PIGEON_AUTH_NONCE_LEN     16

// PIGEON_AUTH_MAX_ROUTE bounds the optional route sub-address a client
// declares in auth_request to select a service under a multi-service node
// (🎯T44.2). An empty route selects the node's default / control service.
// The relay never sees the route — it rides the end-to-end activation
// handshake, not the relay greeting.
#define PIGEON_AUTH_MAX_ROUTE     128

// --- Wire encoders / decoders ---

// pigeon_encode_auth_request builds the binary payload for the client's
// auth_request message:
//   [tag][uvarint device-id len][device-id][PIGEON_AUTH_NONCE_LEN nonce]
//   [uvarint route len][route].
// `nonce` must point to PIGEON_AUTH_NONCE_LEN bytes. `route` is a
// NUL-terminated sub-address (may be "" for the default service). Returns
// the encoded length on success, or -1 if buf_len is too small.
int pigeon_encode_auth_request(const char *device_id,
                               const uint8_t *nonce,
                               const char *route,
                               uint8_t *buf, size_t buf_len);

// pigeon_decode_auth_request parses an auth_request payload, copies the
// device ID (NUL-terminated) into out_device_id, copies the
// PIGEON_AUTH_NONCE_LEN-byte session nonce into out_nonce, and copies the
// NUL-terminated route into out_route (out_route_cap bytes). Returns 0 on
// success, -1 on malformed payload or oversized device id / route.
int pigeon_decode_auth_request(const uint8_t *payload, size_t payload_len,
                               char *out_device_id, size_t out_cap,
                               uint8_t *out_nonce,
                               char *out_route, size_t out_route_cap);

// pigeon_encode_auth_ok builds the binary payload for the backend's
// auth_ok reply. ok=true: [tag][0x01]; ok=false: [tag][0x00][uvarint
// reason len][reason]. Returns encoded length or -1 on overflow.
int pigeon_encode_auth_ok(bool ok, const char *reason,
                          uint8_t *buf, size_t buf_len);

// pigeon_decode_auth_ok parses an auth_ok payload. Sets *out_ok and
// (on rejection) copies the reason into out_reason. Returns 0 on
// success, -1 on malformed payload.
int pigeon_decode_auth_ok(const uint8_t *payload, size_t payload_len,
                          bool *out_ok,
                          char *out_reason, size_t out_reason_cap);

// --- Per-side drive helpers ---

// pigeon_resolve_device_fn is invoked by pigeon_run_backend_activation
// to look up a connecting client's PairingRecord by its device ID.
// The callback owns the record memory; the activation driver only
// reads it for the duration of the call.
//
// Return values: 0 on success (out_record populated), -1 if the
// device is unknown or the lookup fails. Mirrors Go's
// runBackendActivation's `resolve(deviceID) (*crypto.PairingRecord,
// error)` shape.
// out_record is a `pigeon_v1_pairing_record *` (cast from void *). The
// callback writes the resolved record into *out_record.
typedef int (*pigeon_resolve_device_fn)(void *userdata,
                                        const char *device_id,
                                        void *out_record);

// pigeon_run_backend_activation drives the backend's per-client
// SessionMachine through Paired -> AuthCheck -> SessionActive on a
// valid auth_request, or Paired -> AuthCheck -> Idle on an unknown
// device.
//
// Reads the auth_request from `stream`, looks up the PairingRecord
// via `resolve`, writes the auth_ok reply, populates `out_machine`
// with the post-activation backend machine state, copies the
// resolved device ID into `out_device_id`, and (on success) writes
// the looked-up PairingRecord into `out_record`.
//
// Returns 0 on success. Returns -1 on wire / transition failure
// (out_device_id empty); returns 1 when the device ID was decoded
// but the lookup rejected the client (out_device_id populated, no
// record). Mirrors Go's runBackendActivation's tri-valued return.
// transport / stream / out_machine / out_record are all opaque
// pointer types here — see the comment block above. Pass real
// pigeon_transport* / pigeon_stream_handle* / pigeon_backend_machine*
// / pigeon_v1_pairing_record* values (cast happens internally).
//
// On success (return 0), out_nonce receives the PIGEON_AUTH_NONCE_LEN-byte
// session nonce decoded from the client's auth_request; the caller folds it
// into session-key derivation (🎯T44.1). out_nonce must point to at least
// PIGEON_AUTH_NONCE_LEN bytes; it is untouched on the -1/1 paths.
//
// out_route (out_route_cap bytes) receives the NUL-terminated route
// sub-address the client declared (🎯T44.2); it is "" for the default
// service. Populated on the 0 and 1 paths (decoded before the auth
// decision), emptied on wire-decode failure. Pass NULL/0 to ignore.
int pigeon_run_backend_activation(const void *transport,
                                  void *stream,
                                  pigeon_resolve_device_fn resolve,
                                  void *resolve_userdata,
                                  void *out_machine,
                                  char *out_device_id, size_t out_device_id_cap,
                                  void *out_record,
                                  uint8_t *out_nonce,
                                  char *out_route, size_t out_route_cap);

// pigeon_run_client_activation drives the client's per-client
// SessionMachine through Reconnect -> SendAuth -> SessionActive.
// Mints a fresh PIGEON_AUTH_NONCE_LEN-byte session nonce, writes
// auth_request{device_id, nonce, route} to `stream`, reads the auth_ok
// reply, and on acceptance populates `out_machine`. `route` is a
// NUL-terminated sub-address selecting a service under the peer node
// (🎯T44.2); pass "" or NULL for the default service. On rejection returns
// -1 and (if out_reason is non-NULL) copies the backend's reason into
// out_reason.
//
// On success (return 0), out_nonce receives the minted session nonce; the
// caller folds it into session-key derivation (🎯T44.1). out_nonce must
// point to at least PIGEON_AUTH_NONCE_LEN bytes.
//
// Returns 0 on success, -1 on transport / decode / rejection.
int pigeon_run_client_activation(const void *transport,
                                 void *stream,
                                 const char *device_id,
                                 const char *route,
                                 void *out_machine,
                                 char *out_reason, size_t out_reason_cap,
                                 uint8_t *out_nonce);

#ifdef __cplusplus
}
#endif


// --- Noise_IKpsk2 handshake (from noise.h) ---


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

// --- Protocol v2 pairing (from pairing.h) ---


// Protocol v2 pairing (docs/protocol-v2.md sections 3, 6-9, 11.4, 14).
//
// The responder (the device that shows the QR code) mints a token: its
// static public key, a one-time 32-byte psk, an expiry, the relay-
// assigned instance ID P it parks listens on, and the relay URL. The
// initiator (the device that scans it) dials connect:P and both run
// Noise_IKpsk2 with prologue "pigeon/v2" || "pair" || P on the bridged
// primary stream:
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
// Any failure aborts the ceremony: its keys are wiped and every later
// call returns PIGEON_ERR_ABORTED. The caller then closes the
// connection (application error 0x1) and frees the ceremony. The
// transport enforces the handshake deadline (PIGEON_PAIRING_DEADLINE_MS):
// it must fail a read that has not completed in time.
//
// No call takes a raw key: the psk lives only inside a token, and the
// static key is an identity store's DH callback (pigeon_noise_static_key).

#ifndef PIGEON_PAIRING_H
#define PIGEON_PAIRING_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>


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
// byte of message 1, on the initiator from the relay's "ok".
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
} pigeon_pairing_args;

// Initiator: fails with PIGEON_ERR_TOKEN_EXPIRED for an expired token
// and PIGEON_ERR_TOKEN_USED for one whose psk is gone, before any I/O.
int pigeon_pairing_initiator_new(const pigeon_pairing_args *args, pigeon_pairing **out);

// Responder: one handshake attempt on one bridged listen. Fails with
// PIGEON_ERR_TOKEN_EXPIRED or PIGEON_ERR_TOKEN_USED before any I/O.
int pigeon_pairing_responder_new(const pigeon_pairing_args *args, pigeon_pairing **out);

// Initiator: write message 1 (96 bytes).
int pigeon_pairing_write_message1(pigeon_pairing *p);

// Responder: read message 1 (exactly 96 bytes, checked before any DH),
// then write message 2 with a fresh pairing secret. Re-checks the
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
// close record has arrived (pigeon_pairing_await_close): the relay tears
// down both connections when either side's primary stream ends, which
// can drop records still in flight.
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

// Wipe every key and free. Does not close the transport. NULL is ignored.
void pigeon_pairing_free(pigeon_pairing *p);

#ifdef __cplusplus
}
#endif

#endif // PIGEON_PAIRING_H

#endif // PIGEON_H_AMALGAMATED_EXTRAS
