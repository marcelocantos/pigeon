// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#ifndef PIGEON_H
#define PIGEON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Include the generated protocol header.
#include "pairingceremony_gen.h"
#include "pairing_driver_fsm.h"

// Include the protogen-generated wire-format helpers (the relay
// greeting). Generated from
// protocol/wireformats.yaml.
#include "wire_gen.h"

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
