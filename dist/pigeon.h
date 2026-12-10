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

// --- Relay TLS ---

// How a native client checks the relay's TLS certificate (🎯T72.2). The
// zero value verifies: the relay's chain must reach a trusted root and
// its certificate must name the host dialled (a DNS name, or an IP
// address SAN for an IP literal), or the QUIC handshake fails and
// nothing, the bearer token included, is sent.
//
// Trusted roots: ca_file and/or ca_pem when either is set, and then only
// those (a private or self-signed relay: a certificate given here is a
// trust anchor even when it is not a CA). Otherwise the platform's: the
// Security framework's trust evaluation on Apple platforms, the system
// CA directory on Android, and the system CA bundle elsewhere
// (docs/protocol-v2.md section 4.1).
typedef struct {
    const char *ca_file; // path to a PEM bundle of trusted certificates, or NULL
    const char *ca_pem;  // NUL-terminated PEM bundle in memory, or NULL

    // Accept any certificate for any host. Anyone on the path to the
    // relay can then impersonate it and read the bearer token. For
    // throwaway development relays only.
    bool insecure_skip_verify;
} pigeon_tls_config;

// --- Transport abstraction ---
// User provides these callbacks to connect pigeon to their QUIC stack.

// Opaque per-stream handle. The transport defines its own concrete type
// behind this pointer and pigeon never inspects it; pigeon just stores
// it on a pigeon_stream and hands it back on subsequent stream I/O.
typedef struct pigeon_stream_handle pigeon_stream_handle;

typedef struct {
    void *userdata;

    // --- Datagrams ---
    //
    // The connection-level datagram channel (QUIC DATAGRAM frames).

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
    // peer ended its direction (FIN) at a message boundary,
    // PIGEON_TRANSPORT_FRAME_TOO_LARGE when the peer's length prefix is
    // over PIGEON_MAX_MSG (section 4: the transport reads and allocates
    // nothing of that frame), or -1 on a reset or failure. A transport
    // that cannot tell FIN from reset may return -1 for both; the session
    // then reports PIGEON_ERR_RESET rather than PIGEON_ERR_TRUNCATED, and
    // never a clean end. A transport that cannot tell an oversized frame
    // from any other failure may return -1 for it: on an established
    // session that ends only the stream, not the session.
    int (*recv_on_stream)(void *userdata, pigeon_stream_handle *handle,
                          uint8_t *buf, size_t buf_len, size_t *out_len);
    // Close a specific stream with a write-side FIN (peer Recv sees EOF).
    int (*close_stream)(void *userdata, pigeon_stream_handle *handle);
    // Abort a stream with RESET_STREAM (peer Recv errors). Optional;
    // NULL falls back to close_stream. Must not wait for a sender that
    // is blocked on the same stream: a reset interrupts it.
    int (*reset_stream)(void *userdata, pigeon_stream_handle *handle);

    // --- Connection control (🎯T73.12) ---
    //
    // Optional: a transport built by zeroing this struct and setting the
    // callbacks above works unchanged, without deadlines or aborts.

    // Bound every later blocking read on the transport (recv_on_stream,
    // accept_stream, recv_datagram) until the next call: a read that has
    // not completed by the deadline returns PIGEON_TRANSPORT_TIMEOUT.
    // timeout_ms == 0 clears the deadline. With
    // PIGEON_TRANSPORT_DEADLINE_FROM_FIRST_BYTE the clock starts when the
    // next byte arrives on any stream (at once if bytes are already
    // buffered) instead of now. Returns 0, or -1 if unsupported. The core
    // arms PIGEON_SESSION_DEADLINE_MS / PIGEON_PAIRING_DEADLINE_MS with it
    // for the handshake (docs/protocol-v2.md section 14) and clears it
    // once the handshake is done.
    int (*set_read_deadline)(void *userdata, uint32_t timeout_ms, unsigned flags);

    // Close the whole connection with QUIC application error
    // app_error_code and an empty reason, and fail every blocked and
    // later call. The transport stays allocated until its owner frees it.
    // The core calls it with PIGEON_ABORT_ERROR_CODE on every session,
    // session-handshake and pairing abort (section 14).
    void (*abort)(void *userdata, uint64_t app_error_code);

    // The core will not use handle again: pigeon_stream_free freed the
    // stream on it, or the session discarded a peer stream it reset. The
    // transport may recycle the stream's state once QUIC has finished
    // with it (a stream still open is stopped). Never called for the
    // primary stream. With this hook, free every stream before freeing
    // its transport (closing the transport first is fine).
    void (*release_stream)(void *userdata, pigeon_stream_handle *handle);

    // A second bound on every later blocking read (recv_on_stream,
    // accept_stream, recv_datagram) until the next call, independent of
    // set_read_deadline: a read still blocked timeout_ms from now returns
    // PIGEON_TRANSPORT_TIMEOUT, even one whose FROM_FIRST_BYTE deadline
    // has not started. timeout_ms == 0 clears it. Returns 0, or -1 if
    // unsupported. The pairing responder arms it at the token's expiry so
    // a listen parked before the first byte wakes then (section 8.3).
    int (*set_read_cap)(void *userdata, uint32_t timeout_ms);

    // Drop every datagram this transport has received and not yet handed
    // to recv_datagram. The core calls it once, on the responder, when the
    // confirm record verifies: datagrams that arrived before key
    // confirmation are dropped, not delivered later (section 7). Optional;
    // a transport that queues no datagrams leaves it NULL.
    void (*discard_datagrams)(void *userdata);
} pigeon_transport;

// recv_on_stream's return value for a clean transport-level end of the
// peer's direction (QUIC STREAM FIN with no partial message pending).
#define PIGEON_TRANSPORT_STREAM_END 1

// A blocking read's return value once the set_read_deadline deadline
// has passed.
#define PIGEON_TRANSPORT_TIMEOUT 2

// recv_on_stream's return value for a frame whose length prefix is over
// PIGEON_MAX_MSG (section 4). On an established session the core aborts
// it (section 14: "Frame length over 1 MiB | abort"); during a handshake
// it fails the handshake like any other bad frame.
#define PIGEON_TRANSPORT_FRAME_TOO_LARGE 3

// set_read_deadline flag: start the clock at the next byte received.
#define PIGEON_TRANSPORT_DEADLINE_FROM_FIRST_BYTE 0x1u

// The QUIC application error code of an abort (section 14); 0x0 is a
// graceful close (section 13).
#define PIGEON_ABORT_ERROR_CODE 0x1

// --- Crypto ---

// Generate an X25519 key pair. Returns 0 on success, -1 on error.
int pigeon_generate_keypair(pigeon_keypair *kp);

// Rebuild an X25519 key pair from its 32-byte private key (for callers
// that store only the private key). Returns 0 on success, -1 on error.
int pigeon_keypair_from_private(pigeon_keypair *kp, const uint8_t *private_key);

// Zero n bytes at buf in a way the compiler cannot elide. For wiping
// private keys and capabilities held by language bindings.
void pigeon_secure_zero(void *buf, size_t n);

// Fill buf with n cryptographically-secure random bytes.
void pigeon_random_bytes(uint8_t *buf, size_t n);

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
//   E   = TLS-Exporter(PIGEON_RELAY_AUTH_EXPORTER_LABEL, empty context, 32)
//   tag = HMAC-SHA256(key, role || uvarint(len(id)) || id || R || S || E)
//
// E is the TLS 1.3 exporter (RFC 8446 section 7.5) of the connection
// that carries the proof, so a proof is accepted only on the
// connection it was made on (🎯T97.15, docs/protocol-v2.md section 5.3).
//
// A register with an empty instance ID skips the proof; the relay
// appends a PIGEON_LISTEN_CAPABILITY_LEN-byte listen capability to the
// register ack, and listens on that ID reply with it instead.

#define PIGEON_RELAY_AUTH_ROLE_REGISTER 0x01
#define PIGEON_RELAY_AUTH_ROLE_LISTEN   0x02
#define PIGEON_RELAY_AUTH_CHALLENGE_LEN 32
#define PIGEON_RELAY_AUTH_PROOF_LEN     64
#define PIGEON_RELAY_AUTH_BINDING_LEN   32
#define PIGEON_RELAY_AUTH_EXPORTER_LABEL "EXPORTER-pigeon/v2/relay-auth"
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
// PIGEON_RELAY_AUTH_CHALLENGE_LEN-byte ephemeral public key; binding is
// the PIGEON_RELAY_AUTH_BINDING_LEN-byte channel binding E of the
// connection the proof is sent on. Writes PIGEON_RELAY_AUTH_PROOF_LEN
// bytes (S || tag) to out_proof. Returns 0 on success, -1 on error
// (including an all-zero DH result).
int pigeon_relay_auth_proof(const pigeon_keypair *identity,
                            uint8_t role,
                            const char *instance_id, size_t instance_id_len,
                            const uint8_t *challenge,
                            const uint8_t *binding,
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

// Encode an unsigned varint (Go's binary.PutUvarint format) into buf.
// Returns number of bytes written, or -1 if buf_len is insufficient.
// Each byte stores 7 bits of value; the high bit signals continuation.
int pigeon_uvarint_encode(uint64_t v, uint8_t *buf, size_t buf_len);

// Decode an unsigned varint from buf. On success, writes the decoded
// value to *out and returns the number of bytes consumed (1..10).
// Returns 0 if buf is too short, -1 if the encoding overflows uint64.
int pigeon_uvarint_decode(const uint8_t *buf, size_t buf_len, uint64_t *out);

// --- Status codes ---
//
// The session, stream and datagram calls return 0 (or a length) on
// success and one of these on failure. Codes marked "aborts" also
// abort the session (docs/protocol-v2.md section 14): its keys are
// wiped and every later call returns PIGEON_ERR_ABORTED.

#define PIGEON_OK                  0
#define PIGEON_ERR                (-1)  // bad argument, allocation or transport failure
// (-2 was PIGEON_ERR_WRONG_CHANNEL: removed, nothing returns it; a receive on one
// channel holds another channel's datagram for its own receiver)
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
#define PIGEON_ERR_UNKNOWN_PEER   (-19) // session handshake: no pairing record for the initiator's key
#define PIGEON_ERR_TIMEOUT        (-20) // the handshake deadline passed (section 14; the connection is aborted)
#define PIGEON_ERR_ADMISSION_ENDED (-21) // listener: the register control stream ended, so the relay can admit no more connects for the instance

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
// concurrently from any thread; each stream's receive side accepts one
// caller at a time, and datagram receives of different channels may run on
// different threads (one reads the transport at a time); receives may run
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

// Maximum number of verified datagram parts the session holds per channel
// for a receiver that is not asking for that channel yet (section 12.5).
// When a channel's queue is full the oldest part is dropped and counted.
#define PIGEON_SESSION_DATAGRAM_QUEUE 16

typedef struct {
    char     name[PIGEON_MAX_NAME_LEN];
    uint64_t channel_id;
} pigeon_dgchannel_def;

// pigeon_listen_owner_fn closes / frees the resources behind the owner
// cookie a listen-dialer hands to an adopted session (pigeon/connect.h).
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

// The peer's authenticated static public key (32 bytes), from the
// handshake that built the session. Returns 0, or -1 for NULL.
int pigeon_session_peer_static(const pigeon_session *s, uint8_t out[32]);

// InstanceID(peer static key), NUL-terminated: computed from the
// authenticated key, never read from the wire (section 3).
const char *pigeon_session_peer_instance_id(const pigeon_session *s);

// The route the initiator selected in message 1 (section 6.7),
// NUL-terminated; "" for the default service.
const char *pigeon_session_route(const pigeon_session *s);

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

// Wipe the stream's keys and free it, releasing its transport handle
// (release_stream). Does not close or reset the stream: do that first. On
// a transport with release_stream, call it before the transport is
// freed. NULL is ignored.
//
// To finish with a stream in both directions, call pigeon_stream_close_write
// and then this: the close record and FIN go out, the transport stops
// reading the stream (STOP_SENDING for a read half the peer has not ended),
// and the stream's keys, handle and QUIC stream slot are released at once,
// whether or not the peer's direction was read to its end. A QUIC peer may
// have only 100 incoming streams open (🎯T97.12); a stream's slot returns
// only once it has been read to its end or freed.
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

// Receive the next datagram part of this channel. Datagrams that fail
// the replay window, the tag or plaintext checks, or name an undeclared
// channel, are dropped and counted, and the call reads the next one. A
// valid datagram of another declared channel is not consumed: the
// session holds it (at most PIGEON_SESSION_DATAGRAM_QUEUE per channel,
// the oldest dropped and counted beyond that) for a receive on that
// channel, and this call reads on. Returns the chunk length and fills
// *part, or an error from the transport. Receivers of different channels
// may run on different threads: one reads the transport at a time and the
// others wait for it, and are handed the parts it holds for them (an
// abort ends them all). Two receivers of the same channel are not
// ordered against each other.
int pigeon_datagram_recv(pigeon_datagram *d,
                         uint8_t *buf, size_t buf_len,
                         pigeon_datagram_part *part);

// --- Pairing ceremony (protocol v2) ---
//
// See pigeon/pairing.h: tokens, the Noise_IKpsk2 "pair" handshake, the
// confirmation code, verdicts and the stored pairing record. The
// generated ceremony machines (pairingceremony_gen.h) are stepped by
// pairing_driver_fsm.c.

// --- Session handshake, listener, register and connect ---
//
// See pigeon/connect.h: the v2 "session" handshake (docs/protocol-v2.md
// section 10) that builds a pigeon_session from a stored pairing record.

// --- Connect admission (🎯T97.7, docs/protocol-v2.md section 5.5) ---
//
// The relay answers connect:<id> with a fresh challenge R
// (PIGEON_ADMIT_CHALLENGE_LEN bytes) instead of "ok". The initiator puts
// R as the first bytes of handshake message 1's encrypted payload and
// sends message 1. Before the relay matches a parked listen it asks the
// backend, on the register control stream, whether to admit it:
//
//   relay   -> backend: LE64(seq) || R || message 1      (admit request)
//   backend -> relay:   LE64(seq) || verdict             (verdict, 9 bytes)
//
// verdict is PIGEON_ADMIT_ACCEPT or PIGEON_ADMIT_REJECT. The backend's
// check is stateless: message 1 decrypts under its static key, its
// payload starts with R, and the initiator's static key has a
// responder-role pairing record (session) or the ceremony is open
// (pairing). pigeon_session_admit_check (connect.h) and
// pigeon_pairing_admit_check (pairing.h) are those checks.

#define PIGEON_ADMIT_CHALLENGE_LEN 32
#define PIGEON_ADMIT_SEQ_LEN       8
#define PIGEON_ADMIT_VERDICT_LEN   (PIGEON_ADMIT_SEQ_LEN + 1)
#define PIGEON_ADMIT_ACCEPT        0x01
#define PIGEON_ADMIT_REJECT        0x00
// The largest message 1 (session, 128-byte route): 96 + 32 + 1 + 128.
#define PIGEON_ADMIT_MESSAGE1_MAX  257
#define PIGEON_ADMIT_REQUEST_MAX \
    (PIGEON_ADMIT_SEQ_LEN + PIGEON_ADMIT_CHALLENGE_LEN + PIGEON_ADMIT_MESSAGE1_MAX)

// A backend's admission check: PIGEON_OK admits the connect, anything
// else refuses it. It must not keep state and must be safe to call from
// the thread serving the control stream while other threads accept.
typedef int (*pigeon_admit_fn)(void *userdata,
                               const uint8_t challenge[PIGEON_ADMIT_CHALLENGE_LEN],
                               const uint8_t *message1, size_t message1_len);

// Serves admit requests on the register control stream until it ends:
// reads each request, runs check, and writes the verdict. A request too
// short to hold a sequence number is ignored; one that holds a sequence
// number but no well-formed R and message 1 is refused. Returns
// PIGEON_OK when the stream ended cleanly, PIGEON_ERR when the transport
// failed or was closed (which is how a caller stops it).
int pigeon_admission_serve(const pigeon_transport *transport,
                           pigeon_stream_handle *control,
                           pigeon_admit_fn check, void *userdata);

#endif // PIGEON_H

#ifndef PIGEON_H_AMALGAMATED_EXTRAS
#define PIGEON_H_AMALGAMATED_EXTRAS

// --- SessionMachine declarations (from session_gen.h) ---





// Session backend states.
typedef enum {
	PIGEON_BACKEND_PAIRED = 0,
	PIGEON_BACKEND_LOOKUP_RECORD,
	PIGEON_BACKEND_AWAIT_CONFIRM,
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
	PIGEON_CLIENT_PAIRED = 0,
	PIGEON_CLIENT_RECONNECT,
	PIGEON_CLIENT_AWAIT_MESSAGE2,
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
	PIGEON_SESSION_MSG_SESSION_MESSAGE1 = 0,
	PIGEON_SESSION_MSG_SESSION_MESSAGE2,
	PIGEON_SESSION_MSG_SESSION_CONFIRM,
	PIGEON_SESSION_MSG_CANDIDATES,
	PIGEON_SESSION_MSG_PAIR_CHECK,
	PIGEON_SESSION_MSG_PAIR_CHECK_ACK,
	PIGEON_SESSION_MSG_PATH_PING,
	PIGEON_SESSION_MSG_PATH_PONG,
	PIGEON_SESSION_MSG_COUNT
} session_msg_type;

// Session guards.
typedef enum {
	PIGEON_SESSION_GUARD_RECORD_KNOWN = 0,
	PIGEON_SESSION_GUARD_RECORD_UNKNOWN,
	PIGEON_SESSION_GUARD_CONFIRM_VALID,
	PIGEON_SESSION_GUARD_CONFIRM_INVALID,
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
	PIGEON_SESSION_ACTION_WRITE_MESSAGE2 = 0,
	PIGEON_SESSION_ACTION_ACTIVATE_LAN,
	PIGEON_SESSION_ACTION_FALLBACK_TO_RELAY,
	PIGEON_SESSION_ACTION_RESET_FAILURES,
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
	PIGEON_SESSION_EVENT_LOOKUP,
	PIGEON_SESSION_EVENT_HANDSHAKE_DEADLINE,
	PIGEON_SESSION_EVENT_SESSION_ESTABLISHED,
	PIGEON_SESSION_EVENT_CANDIDATES_GATHERED,
	PIGEON_SESSION_EVENT_CANDIDATES_CHANGED,
	PIGEON_SESSION_EVENT_CANDIDATES_REFRESH_TICK,
	PIGEON_SESSION_EVENT_DISCONNECT,
	PIGEON_SESSION_EVENT_APP_LAUNCH,
	PIGEON_SESSION_EVENT_RELAY_CONNECTED,
	PIGEON_SESSION_EVENT_VERIFY_TIMEOUT,
	PIGEON_SESSION_EVENT_ALT_ERROR,
	PIGEON_SESSION_EVENT_RELAY_OK,
	PIGEON_SESSION_EVENT_BACKEND_REGISTER,
	PIGEON_SESSION_EVENT_CLIENT_CONNECT,
	PIGEON_SESSION_EVENT_CLIENT_DISCONNECT,
	PIGEON_SESSION_EVENT_BACKEND_DISCONNECT,
	PIGEON_SESSION_EVENT_RECV_SESSION_MESSAGE1,
	PIGEON_SESSION_EVENT_RECV_SESSION_CONFIRM,
	PIGEON_SESSION_EVENT_RECV_PAIR_CHECK,
	PIGEON_SESSION_EVENT_RECV_PATH_PONG,
	PIGEON_SESSION_EVENT_RECV_SESSION_MESSAGE2,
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
#define PIGEON_WIRE_FRAG_HEADER_SIZE 8 // part header: msgID(4) + fragIdx(2) + totalFrags(2)
#define PIGEON_WIRE_MAX_DATAGRAM_PAYLOAD 1200 // max payload per QUIC datagram (bytes)
#define PIGEON_WIRE_FRAGMENT_TIMEOUT_MS 5000 /* ms */ // fragment reassembly timeout
#define PIGEON_WIRE_CAND_HOST "host" // host candidate (local interface address; what LAN-direct uses)
#define PIGEON_WIRE_CAND_SRFLX "srflx" // server-reflexive candidate (STUN-derived public address; Phase 1 STUN target)
#define PIGEON_WIRE_MAX_MESSAGE_SIZE 1048576 // max stream message size (1 MiB)
#define PIGEON_WIRE_LENGTH_PREFIX_SIZE 4 // big-endian length prefix size
#define PIGEON_WIRE_PING_INTERVAL_MS 5000 /* ms */ // health ping interval
#define PIGEON_WIRE_PONG_TIMEOUT_MS 4000 /* ms */ // pong reply timeout
#define PIGEON_WIRE_MAX_PING_FAILURES 3 // consecutive failures before fallback
#define PIGEON_WIRE_MAX_BACKOFF_LEVEL 5 // exponential backoff cap

// Guard and action callback types.
typedef bool (*pigeon_guard_fn)(void *ctx);
typedef int  (*pigeon_action_fn)(void *ctx);
typedef void (*pigeon_change_fn)(const char *var_name, void *ctx);

// Session backend state machine.
typedef struct {
	pigeon_backend_state state;
	const char * received_peer_static; // initiator static key decrypted from session_message1
	const char * received_client_eph; // initiator ephemeral from session_message1
	const char * backend_session_eph; // the backend's fresh ephemeral for this handshake (session_message2)
	const char * confirmed_session_key; // key the accepted confirm record was sealed under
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

// --- Protocol v2 session handshake, listener and connect (from connect.h) ---


// Protocol v2 reconnect (docs/protocol-v2.md sections 6, 7, 10 and 14):
// the Noise_IKpsk2 "session" handshake between two paired peers, and the
// listener / connect conveniences built on it.
//
// The initiator (the client) holds a pigeon_pairing_record with local
// role initiator. It dials connect:<peer instance ID>, reads the relay's
// admission challenge R (pigeon.h, "Connect admission") and runs
//
//   initiator                                responder
//   ---------                                ---------
//   pigeon_session_handshake_initiator_new   pigeon_session_handshake_responder_new
//   pigeon_session_handshake_write_message1 ->  pigeon_session_handshake_read_message1
//      (R and the route inside the              (looks the record up by the
//       encrypted payload)
//                                                initiator's authenticated
//                                                static key; writes message 2)
//   pigeon_session_handshake_read_message2 <-
//      (sends the confirm record; returns
//       the initiator's session)
//                                           ->  pigeon_session_handshake_read_confirm
//                                               (returns the responder's session
//                                                only once the confirm verifies)
//
// with prologue "pigeon/v2" || "session" || InstanceID(responder static
// key) and psk = the record's pairing secret. pigeon_session_connect and
// pigeon_session_accept run one side's steps in order for callers on a
// blocking transport; the step calls exist so a single-threaded caller
// (tests on the in-memory loopback) can interleave both sides.
//
// Nothing about the peer travels in cleartext: message 1 carries R and
// the route only inside its encrypted payload, and the responder computes the
// initiator's instance ID from the authenticated static key. Any failure
// ends the handshake with no session, wipes its keys and aborts the
// connection (application error 0x1, section 14).
//
// Deadline: the core has no clock. On a transport with set_read_deadline
// it arms PIGEON_SESSION_DEADLINE_MS, from the next byte received
// (responder: the first byte of message 1) or from message 1 being sent
// (initiator: just after the relay's challenge), and clears it once the
// session exists; a read past it fails the handshake with
// PIGEON_ERR_TIMEOUT. A transport without the hook must enforce the
// deadline itself (the Go SDK sets QUIC stream deadlines).
//
// Abort: any failure closes the connection through the transport's abort
// hook with application error 0x1 (section 14).

#ifndef PIGEON_CONNECT_H
#define PIGEON_CONNECT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>


#ifdef __cplusplus
extern "C" {
#endif

// Route (section 6.7): 0..128 bytes of UTF-8 with no 0x00 byte; empty
// selects the default service.
#define PIGEON_SESSION_ROUTE_MAX 128

// The handshake deadline, including the confirm record (section 14).
#define PIGEON_SESSION_DEADLINE_MS 10000

// pigeon_pairing_lookup_fn finds the stored record of a paired peer by
// that peer's authenticated static public key (section 10, step 3). It
// fills *out_record and returns 0, or returns nonzero when there is no
// record. The core accepts the record only if its role is responder,
// its peer static key equals peer_static_public and its local static key
// is this listener's; it wipes the record when it is done with it.
typedef int (*pigeon_pairing_lookup_fn)(void *userdata,
                                        const uint8_t peer_static_public[PIGEON_NOISE_KEY_LEN],
                                        pigeon_pairing_record *out_record);

typedef struct {
    // This side's static key (copied). Its userdata must stay valid
    // until the handshake has read or written its last message.
    const pigeon_noise_static_key *identity;

    // Initiator only: the stored record (local role initiator, local
    // static key = identity's). Copied.
    const pigeon_pairing_record   *record;
    // Initiator only: the route (NULL or "" = the default service).
    const char                    *route;
    // Initiator only: the relay's admission challenge R
    // (PIGEON_ADMIT_CHALLENGE_LEN bytes, copied), which message 1's
    // payload carries first. A transport with no relay (in-memory tests)
    // supplies its own.
    const uint8_t                 *challenge;

    // Responder only: the record lookup.
    pigeon_pairing_lookup_fn       lookup;
    void                          *lookup_userdata;

    // The transport and its bridged primary stream (section 4). The
    // vtable is copied; the session built at the end runs on it.
    const pigeon_transport        *transport;
    pigeon_stream_handle          *primary;

    // Datagram channels declared on the session (both peers alike).
    const pigeon_dgchannel_def    *datagrams;
    size_t                         datagram_count;
} pigeon_session_handshake_args;

typedef struct pigeon_session_handshake pigeon_session_handshake; // opaque

// Initiator. Fails with PIGEON_ERR for a missing argument (the challenge
// included), a record that is not an initiator record for this identity,
// or an invalid route.
int pigeon_session_handshake_initiator_new(const pigeon_session_handshake_args *args,
                                           pigeon_session_handshake **out);

// Responder. Fails with PIGEON_ERR for a missing argument.
int pigeon_session_handshake_responder_new(const pigeon_session_handshake_args *args,
                                           pigeon_session_handshake **out);

// Initiator: write message 1 (129..257 bytes): payload R || RL || route.
int pigeon_session_handshake_write_message1(pigeon_session_handshake *hs);

// Responder: read message 1 (its length checked before any DH), find
// the record for the initiator's static key, and write message 2 (48
// bytes). The payload's leading R is the relay's admission challenge,
// which the backend checked before the relay matched this listen
// (pigeon_session_admit_check); here it is skipped.
// PIGEON_ERR_UNKNOWN_PEER when no record matches,
// PIGEON_ERR_HANDSHAKE for a bad message, or a transport error.
int pigeon_session_handshake_read_message1(pigeon_session_handshake *hs);

// Initiator: read message 2 (exactly 48 bytes), then build the session,
// which sends the confirm record (section 7). Writes *out on success.
int pigeon_session_handshake_read_message2(pigeon_session_handshake *hs,
                                           pigeon_session **out);

// Responder: build the session, which reads the primary stream until
// the confirm record verifies. Writes *out only then; any other record,
// a bad tag or the end of the stream is PIGEON_ERR_HANDSHAKE.
int pigeon_session_handshake_read_confirm(pigeon_session_handshake *hs,
                                          pigeon_session **out);

// Wipes and frees. Does not touch the transport. NULL is ignored.
void pigeon_session_handshake_free(pigeon_session_handshake *hs);

// One side's steps in order: the client's session (confirm sent) or the
// backend's (confirm verified). The session's peer static key, peer
// instance ID and route are set (pigeon_session_peer_* / _route).
int pigeon_session_connect(const pigeon_session_handshake_args *args, pigeon_session **out);
int pigeon_session_accept(const pigeon_session_handshake_args *args, pigeon_session **out);

// --- Connect admission (🎯T97.7, docs/protocol-v2.md section 5.5) ---

typedef struct {
    const pigeon_noise_static_key *identity; // the backend's static key
    pigeon_pairing_lookup_fn       lookup;   // as in the handshake
    void                          *lookup_userdata;
} pigeon_session_admit_args;

// The backend's admission check for a session instance, with the
// pigeon_admit_fn signature (userdata is a pigeon_session_admit_args *).
// Stateless: it runs the responder's message 1 processing (its length
// checked first, then two DH operations), requires the payload to start
// with challenge and to hold a valid route, and requires a
// responder-role record for the initiator's static key. Returns
// PIGEON_OK to admit, PIGEON_ERR_HANDSHAKE for a message that fails,
// PIGEON_ERR_UNKNOWN_PEER when there is no record, PIGEON_ERR for a
// missing argument. Nothing is sent; the listener's handshake later
// processes the same message 1 again in full.
int pigeon_session_admit_check(void *userdata,
                               const uint8_t challenge[PIGEON_ADMIT_CHALLENGE_LEN],
                               const uint8_t *message1, size_t message1_len);

// --- Multi-client listener ---
//
// The backend holds one register control connection open for the
// instance's lifetime and dials a fresh `listen` connection per client.
// The relay matches each arriving client to a parked listen and bridges
// the two QUIC connections end to end, so every accepted session rides
// its own pipe.
//
// The listener does not own the per-client transports; it holds a
// dial-listen callback that produces a fresh bridged listen transport on
// each accept (ngtcp2 in pigeon_register, the loopback in tests). Each
// accepted session owns its listen transport and closes it on
// pigeon_session_free. Single-threaded, caller-owns-concurrency
// (docs/DESIGN.md section 5): pigeon_listener_accept runs on the calling
// thread.

typedef struct pigeon_listener pigeon_listener; // opaque

// pigeon_listen_dialer dials one fresh `listen` connection for the
// instance. On success it fills *out_transport with the connection's
// vtable, writes the bridged primary stream handle into *out_primary and
// an owner cookie into *out_owner (handed to the owner hooks when the
// adopting session is freed), and returns 0.
typedef int (*pigeon_listen_dialer)(void *userdata,
                                    pigeon_transport *out_transport,
                                    pigeon_stream_handle **out_primary,
                                    void **out_owner);

typedef struct {
    // The register control transport, kept open for the instance's
    // lifetime. Copied.
    const pigeon_transport        *control;
    // Its primary stream, on which the relay sends admit requests. When
    // set, pigeon_listener_init starts a thread that answers them with
    // pigeon_session_admit_check (so lookup must be safe to call from it
    // while accept runs), and pigeon_listener_close stops and joins it.
    // NULL = no admission (a transport with no relay).
    pigeon_stream_handle          *control_primary;
    // This backend's static key (copied); its userdata must outlive the
    // listener. The instance ID the listener serves is derived from it.
    const pigeon_noise_static_key *identity;

    pigeon_listen_dialer           dial_listen;
    void                          *dial_userdata;
    pigeon_listen_owner_fn         owner_close; // tear down the QUIC connection
    pigeon_listen_owner_fn         owner_free;  // then release the heap

    pigeon_pairing_lookup_fn       lookup;
    void                          *lookup_userdata;

    const pigeon_dgchannel_def    *datagrams;
    size_t                         datagram_count;
} pigeon_listener_args;

// Returns 0 and writes a heap-allocated listener into *out (release it
// with pigeon_listener_close), or -1 on a missing argument or invalid
// datagram list.
int pigeon_listener_init(const pigeon_listener_args *args, pigeon_listener **out);

// The instance ID the listener serves: InstanceID(identity public key).
const char *pigeon_listener_instance_id(const pigeon_listener *l);

// Dial a fresh listen connection and run the session handshake as the
// responder on it. Returns 0 and a caller-owned session (which owns its
// listen transport; free it with pigeon_session_free) only after the
// client's confirm record verified; on any failure the listen connection
// is torn down and the call returns the failure (-1 for a dial failure
// or a closed listener).
//
// Once the admission thread has ended on its own (the register control
// stream ended, a read on it failed, or the relay sent a frame it could
// not hold), the relay can admit no more connects for the instance and
// a parked accept would never be matched. A blocked accept then aborts
// its listen transport (with PIGEON_ABORT_ERROR_CODE, through the
// transport's abort hook; a transport without one is not interrupted)
// and returns, and this and every later call fails with
// PIGEON_ERR_ADMISSION_ENDED. The listener is then of no more use: close
// it and register again. A session built before then is unaffected.
int pigeon_listener_accept(pigeon_listener *l, pigeon_session **out_session);

// Close the register control transport (an owned one is closed, a
// borrowed one aborted, to stop the admission thread), join the
// admission thread and free the listener. Sessions it returned are
// unaffected. NULL is ignored.
void pigeon_listener_close(pigeon_listener *l);

// --- pigeon_register / pigeon_connect (ngtcp2) ---
//
// Live in c/src/listener_ngtcp2.c because they depend on the ngtcp2
// transport (vendored ngtcp2 + OpenSSL), which the amalgamated build does
// not link.

typedef struct {
    const char           *relay_host;
    const char           *relay_port;
    // The instance to register; NULL or "" = InstanceID(identity). A
    // different ID fails the relay's ownership check.
    const char           *instance_id;
    // Required: answers the relay's ownership challenge on the register
    // and every listen dial, and is the session handshake's static key.
    // Copied; the listener wipes its copy on close.
    const pigeon_keypair *identity;
    const char           *token; // bearer token; may be NULL
    // Relay certificate checks for the register and every listen dial
    // (zero = verify against the platform's roots; see pigeon_tls_config).
    // The strings are copied.
    pigeon_tls_config     tls;

    pigeon_pairing_lookup_fn lookup;
    void                    *lookup_userdata;

    const pigeon_dgchannel_def *datagrams;
    size_t                      datagram_count;
} pigeon_register_args;

// Dial the register control connection and wire an ngtcp2 listen-dialer
// into a listener. Writes the relay-acknowledged instance ID into
// out_instance_id (NUL-terminated, truncated to the buffer). Returns 0.
int pigeon_register(const pigeon_register_args *args,
                    pigeon_listener **out_listener,
                    char *out_instance_id, size_t out_instance_id_cap);

// Opaque connection handle. Owns one ngtcp2 transport and one session.
typedef struct pigeon_connection pigeon_connection;

typedef struct {
    const char                  *relay_host;
    const char                  *relay_port;
    const char                  *token;    // may be NULL
    const pigeon_keypair        *identity; // this client's static key pair; copied
    const pigeon_pairing_record *record;   // dials connect:<record peer instance ID>
    const char                  *route;    // NULL or "" = default service
    pigeon_tls_config            tls;      // relay certificate checks (zero = verify)

    const pigeon_dgchannel_def  *datagrams;
    size_t                       datagram_count;

    // LAN upgrade (🎯T94). With lan_wait_ms > 0, pigeon_connect waits up
    // to that long after the handshake for the backend's sealed LAN offer
    // (a backend registered with a LAN server sends one at once). On an
    // offer it dials the advertised address directly, pins the LAN
    // server's certificate to the hash in the offer, answers the
    // challenge, and moves the session onto the direct connection before
    // returning, so every stream the caller opens runs on it. The dial
    // and challenge get lan_timeout_ms (0 = 3000). Any failure leaves the
    // session on the relay; pigeon_connect_lan_status says why. 0 = never
    // upgrade (the default).
    int                          lan_wait_ms;
    int                          lan_timeout_ms;
} pigeon_connect_args;

// Dial connect:<record's peer instance ID> over ngtcp2, read the relay's
// admission challenge, and run the session handshake as the initiator.
// Returns 0 and a connection whose
// session (pigeon_connect_session) has sent its confirm record.
//
// After a LAN upgrade the backend closes the relay connection; the
// session lives or dies with the direct one. A caller that reconnects
// after losing the session gets the relay again, and a fresh offer.
int pigeon_connect(const pigeon_connect_args *args, pigeon_connection **out_conn);

// Whether the session runs on the direct LAN connection.
bool pigeon_connect_using_lan(const pigeon_connection *c);

// What the LAN upgrade did, for logs: "lan <addr>", "relay: no LAN
// offer", "relay: LAN dial <addr> failed: <reason>", "relay: LAN upgrade
// off", and so on. Never NULL; valid until pigeon_connect_close.
const char *pigeon_connect_lan_status(const pigeon_connection *c);

// The connection's session (owned by the connection; do not free it).
pigeon_session *pigeon_connect_session(pigeon_connection *c);

// Tear down: free the session, close the transport, free the
// connection. Join every active pigeon_stream_* / pigeon_datagram_* call
// first. NULL is ignored.
void pigeon_connect_close(pigeon_connection *c);

#ifdef __cplusplus
}
#endif

#endif // PIGEON_CONNECT_H

#endif // PIGEON_H_AMALGAMATED_EXTRAS
