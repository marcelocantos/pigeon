// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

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

#include "pigeon.h"
#include "noise.h"
#include "pairing.h"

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
