// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// ngtcp2_transport — QUIC transport for the pigeon C client library.
//
// Implements the pigeon_transport vtable using ngtcp2 (QUIC) with OpenSSL
// 3.5's QUIC TLS API (ngtcp2's ossl crypto backend) as TLS backend.
//
// Protocol
// --------
// The pigeon relay server speaks raw QUIC with ALPN "pigeon".  There is
// no HTTP/3 layer — clients use a simple bespoke greeting (T45
// remote-Listen L1; see protocol/wireformats.yaml):
//
//   1. Open a QUIC connection to the relay.
//   2. Open one bidirectional QUIC stream (stream 0).
//   3. Send a length-prefixed greeting on it (4-byte big-endian length):
//      "connect:<id>", "register[:<token>[:<id>]]", or
//      "listen[:<token>[:<id>]]" per the transport's role.
//   4. REGISTER with an instance ID, and every LISTEN: answer the relay's
//      ownership challenge (🎯T73.10). The relay sends a framed 32-byte
//      ephemeral public key; reply with a framed key proof
//      (pigeon_relay_auth_proof, bound to this connection's TLS exporter,
//      🎯T97.15) or, for a LISTEN on a relay-assigned ID, the listen
//      capability from the register ack.
//   5. Read the relay's framed ack: the assigned instance ID (register;
//      followed by a 32-byte listen capability when the relay assigned
//      the ID), the instance-ID ack (listen), or the 32-byte admission
//      challenge R (connect; kept in admit_challenge for message 1, and
//      the relay bridges only once the backend admits message 1).
//   6. Use that stream for all subsequent pigeon_transport stream calls.
//   7. Send/receive QUIC datagrams for pigeon_transport datagram calls.
//
// Memory model
// ------------
// pigeon_ngtcp2_transport is caller-allocated (zero it first). Stream
// receive buffers, retained send data and queued datagrams are heap
// allocations that pigeon_ngtcp2_transport_close frees. ngtcp2 and
// OpenSSL allocate internally as well.
//
// Flow control
// ------------
// Receive credit is returned as the application reads (never when bytes
// merely arrive), so a stream holds at most PIGEON_NGTCP2_STREAM_WINDOW
// unread bytes and nothing is ever dropped. Sends block (with the lock
// released) until the peer grants credit; a reset, abort or close
// interrupts them. A send that fails part-way breaks the stream's write
// side for good, so no frame can follow a partial one.
//
// Thread safety
// -------------
// Full-duplex: one send and one receive per stream may overlap. Concurrent
// receives on the same stream are unsupported. Stop initiating new calls
// before close: it joins already-entered transport operations, but callers
// must keep the enclosing session alive until high-level calls have joined.
// No call may start after teardown begins. The abort hook may run while
// other calls block; it fails them.
//
// TLS certificate validation
// --------------------------
// Verified by default (🎯T72.2): cfg.tls is a pigeon_tls_config, whose
// zero value checks the relay's chain against the platform's roots (or
// tls.ca_file / tls.ca_pem) and its certificate against cfg.host. A
// failure ends init in the QUIC handshake, before the greeting (which
// carries the bearer token) is written; last_error then starts with
// "relay certificate verification failed". tls.insecure_skip_verify is
// the explicit opt-out.

#ifndef PIGEON_NGTCP2_TRANSPORT_H
#define PIGEON_NGTCP2_TRANSPORT_H

#include "pigeon.h"

#include <stddef.h>
#include <stdint.h>
#include <pthread.h>
#include <sys/socket.h>

// Opaque pointer to the TLS handle (SSL*).  Avoids exposing OpenSSL types
// in the public header when building without vendored OpenSSL on the
// include path.
typedef void pigeon_ssl_handle;
typedef void pigeon_ssl_ctx_handle;
typedef void pigeon_ngtcp2_conn_handle;

// Maximum receive buffer per packet.
#define PIGEON_NGTCP2_MAX_PKT 65536

// Flow control (🎯T73.12). Each stream may have at most this many
// received bytes the application has not read yet; credit returns as the
// application reads, never before, so nothing that arrives is dropped.
// The receive buffer grows on demand up to this bound.
#define PIGEON_NGTCP2_STREAM_WINDOW (256u * 1024u)

// Concurrent streams the peer may open (advertised as
// initial_max_streams_bidi and topped up as their slots are released),
// and streams this side may have open at once besides the primary.
#define PIGEON_NGTCP2_MAX_PEER_STREAMS  16
#define PIGEON_NGTCP2_MAX_LOCAL_STREAMS 16

// The slot table: the primary stream (slot 0) plus both budgets.
#define PIGEON_NGTCP2_MAX_SLOTS (1 + PIGEON_NGTCP2_MAX_PEER_STREAMS + PIGEON_NGTCP2_MAX_LOCAL_STREAMS)

// The connection's receive window covers every slot's stream window, so
// one unread stream cannot starve the others.
#define PIGEON_NGTCP2_CONN_WINDOW ((uint64_t)PIGEON_NGTCP2_MAX_SLOTS * PIGEON_NGTCP2_STREAM_WINDOW)

// Buffered inbound datagrams; beyond this the oldest is dropped
// (datagrams are unreliable).
#define PIGEON_NGTCP2_DGRAM_QUEUE 16

// The QUIC idle timeout the transport advertises (max_idle_timeout):
// 60 s, the value the Go relay and LAN server use. The relay and the LAN
// server send keep-alives every 10 s, so a healthy idle session never
// reaches it; a peer that goes silent ends the connection after it
// (docs/protocol-v2.md section 14).
#define PIGEON_NGTCP2_IDLE_TIMEOUT_MS 60000

// Role of this transport endpoint relative to the relay handshake
// (T45 remote-Listen L1; see protocol/wireformats.yaml).
typedef enum {
    // Client side: send "connect:<instance_id>" on the primary stream.
    // instance_id identifies the peer (backend) we want to reach. The
    // relay answers with an admission challenge R (admit_challenge); the
    // caller sends handshake message 1 carrying R, and only once the
    // backend admits it does the relay match a parked listen and bridge
    // this whole connection end-to-end to it.
    PIGEON_ROLE_CONNECT = 0,

    // Backend control side: send "register[:<token>[:<instance_id>]]".
    // instance_id is the (optional) self-assigned ID; the relay echoes
    // back the actual assigned ID on the same stream and holds the
    // connection open for the instance's lifetime; after the ack the
    // stream carries only admit requests and verdicts
    // (docs/protocol-v2.md section 5.5). token is an (optional) bearer token. Either or both may be
    // NULL/empty; the wire form collapses accordingly.
    PIGEON_ROLE_REGISTER = 1,

    // Backend listen side: send "listen[:<token>[:<instance_id>]]".
    // instance_id targets a previously-registered backend; the relay
    // acks with the instance ID, then parks this connection until a
    // client matches, at which point it byte-bridges the two whole QUIC
    // connections end-to-end.
    PIGEON_ROLE_LISTEN = 2,
    // Direct LAN dial (🎯T94): no relay. Connect to a backend's LAN
    // server (the address in its sealed LAN offer) with ALPN
    // "pigeon-lan", accept its self-signed certificate only if the
    // SHA-256 of the DER leaf equals cfg.lan_cert_hash, send
    // cfg.greeting (the lanVerify JSON) as the greeting and require the
    // ack "ok". cfg.tls and instance_id are ignored.
    PIGEON_ROLE_LAN = 3,
} pigeon_role;

// SHA-256 of a LAN server's DER certificate (PIGEON_ROLE_LAN).
#define PIGEON_LAN_CERT_HASH_LEN 32
// The LAN greeting's capacity (the lanVerify JSON).
#define PIGEON_LAN_GREETING_MAX 256

// Configuration passed to pigeon_ngtcp2_transport_init.
typedef struct {
    const char *host;           // relay hostname or IP (required)
    const char *port;           // relay UDP port, e.g. "4433" (required)
    const char *instance_id;    // pigeon instance ID — required for CONNECT and
                                // LISTEN; optional self-assigned ID for REGISTER
    pigeon_tls_config tls;      // relay certificate checks (zero = verify)
    int         timeout_ms;     // overall connect+handshake timeout in ms (0 = 10 000)
    pigeon_role role;           // CONNECT (default), REGISTER, or LISTEN
    const char *token;          // optional bearer token for REGISTER/LISTEN (NULL/"" = none)

    // Ownership proof (🎯T73.10). identity is the X25519 keypair the
    // instance ID derives from: required for REGISTER with a non-empty
    // instance_id and for LISTEN on a key-derived ID. It is used during
    // init only and not retained. listen_capability
    // (PIGEON_LISTEN_CAPABILITY_LEN bytes) is the capability a REGISTER
    // with an empty instance_id received; a LISTEN on that relay-assigned
    // ID presents it in place of a key proof. NULL when unused.
    const pigeon_keypair *identity;
    const uint8_t        *listen_capability;
    // PIGEON_ROLE_LAN only: the pinned certificate hash
    // (PIGEON_LAN_CERT_HASH_LEN bytes) and the greeting to send
    // (at most PIGEON_LAN_GREETING_MAX bytes). Both copied.
    const uint8_t        *lan_cert_hash;
    const uint8_t        *greeting;
    size_t                greeting_len;
    // The QUIC idle timeout to advertise, in ms (0 = the default,
    // PIGEON_NGTCP2_IDLE_TIMEOUT_MS). For tests that need a silent peer
    // dropped in less than a minute.
    uint32_t              idle_timeout_ms;
} pigeon_ngtcp2_config;

// A stream's received, unread bytes: a ring that grows on demand (heap)
// up to PIGEON_NGTCP2_STREAM_WINDOW.
typedef struct {
    uint8_t *buf;
    size_t   cap;
    size_t   head;   // read position
    size_t   used;   // bytes available
} pigeon_stream_ringbuf;

// Sent stream data ngtcp2 may still retransmit. ngtcp2 does not copy
// stream data: every byte handed to ngtcp2_conn_writev_stream must stay
// valid until acked_stream_data_offset covers it or the stream closes.
typedef struct pigeon_ngtcp2_chunk pigeon_ngtcp2_chunk;

// One stream: the primary (slot 0), one this side opened, or one the
// peer opened. A handle names a slot and its generation, so a stale
// handle is refused rather than reaching a reused slot.
typedef struct {
    int64_t               stream_id;    // ngtcp2 stream ID (-1 if free)
    bool                  in_use;
    uint32_t              gen;          // bumped on every allocation
    bool                  peer_opened;  // remote opened it (we accept it)
    bool                  queued;       // in the accept queue
    bool                  fin_received; // the peer's FIN arrived
    bool                  peer_reset;   // RESET_STREAM from the peer
    bool                  closing;      // reset locally: reads and writes fail
    bool                  write_closed; // local FIN sent; the read half stays usable
    bool                  fin_first;    // the peer's FIN arrived before ours (we answered it)
    uint64_t              rx_total;     // bytes the peer has sent on the stream so far
    uint64_t              rx_at_close;  // rx_total when we ended our direction
    bool                  write_broken; // a send failed part-way: no frame may follow
    bool                  read_done;    // the application saw the end of the read half
    bool                  released;     // the core gave the handle up (release_stream)
    bool                  quic_closed;  // ngtcp2 closed the stream (stream_close)
    unsigned              readers;
    unsigned              senders;
    pigeon_stream_ringbuf recv_buf;
    pigeon_ngtcp2_chunk  *send_head;    // unacknowledged chunks, by offset
    pigeon_ngtcp2_chunk  *send_tail;
    uint64_t              send_next;    // stream offset of the next byte to queue
    uint64_t              data_mark;    // dgram_arrivals when its latest bytes arrived
} pigeon_ngtcp2_stream_slot;

// All transport state.  Zero-initialize before calling pigeon_ngtcp2_transport_init.
typedef struct pigeon_ngtcp2_transport {
    // ---- vtable-compatible header (must be first) ----
    // The pigeon_transport struct is embedded at offset 0 so that a
    // pointer to pigeon_ngtcp2_transport can be cast to pigeon_transport*.
    pigeon_transport transport;     // filled in by _init

    // ---- connection state ----
    int                       fd;             // UDP socket
    struct sockaddr_storage   local_addr;
    socklen_t                 local_addrlen;
    struct sockaddr_storage   remote_addr;
    socklen_t                 remote_addrlen;

    pigeon_ssl_ctx_handle    *ssl_ctx;        // SSL_CTX*
    pigeon_ssl_handle        *ssl;            // SSL*
    void                     *ossl_ctx;       // ngtcp2_crypto_ossl_ctx* (TLS native handle)
    pigeon_ngtcp2_conn_handle *conn;          // ngtcp2_conn*

    // ngtcp2 connection-id ref (used as app-data for TLS callbacks)
    // Declared as char[] to avoid pulling in ngtcp2 headers here.
    char                      conn_ref[64];   // ngtcp2_crypto_conn_ref

    // ---- streams ----
    // Slot 0 is the primary stream (opened during init); the rest hold
    // streams opened by either side. Handles encode (slot, generation).
    int64_t                   stream_id;      // primary bidi stream ID (-1 = not yet open)
    pigeon_ngtcp2_stream_slot slots[PIGEON_NGTCP2_MAX_SLOTS];
    uint32_t                  next_gen;
    unsigned                  peer_streams;   // peer-opened slots in use
    unsigned                  local_streams;  // locally opened slots in use (not the primary)
    uintptr_t                 accept_queue[PIGEON_NGTCP2_MAX_PEER_STREAMS]; // handles
    int                       accept_head, accept_count;

    // ---- datagram receive queue ----
    // malloc'd copies, freed on delivery or close.
    uint8_t  *dgram_data[PIGEON_NGTCP2_DGRAM_QUEUE];
    size_t    dgram_len[PIGEON_NGTCP2_DGRAM_QUEUE];
    int       dgram_head;
    int       dgram_count;
    // Arrival numbers (section 7): each queued datagram's, and the count so
    // far. discard_datagrams drops those that arrived before the last
    // stream frame the core read (read_mark), the confirm record on a
    // responder, and keeps ones that arrived after it in the same batch.
    uint64_t  dgram_seq[PIGEON_NGTCP2_DGRAM_QUEUE];
    uint64_t  dgram_arrivals;
    uint64_t  read_mark;
    // Datagrams dropped because the queue was full when another arrived
    // (the oldest goes). A receiver that is not reading loses datagrams
    // here and nowhere else in the transport after key confirmation.
    uint64_t  dgram_overflows;

    // ---- read deadline (set_read_deadline, 🎯T73.12) ----
    uint64_t  read_deadline_ns;   // CLOCK_MONOTONIC; 0 = none
    uint64_t  deadline_pending_ns; // armed from the next byte received; 0 = none
    uint64_t  read_cap_ns;         // set_read_cap: CLOCK_MONOTONIC; 0 = none

    // ---- synchronized steady-state I/O ----
    pthread_mutex_t io_mu;
    pthread_cond_t io_idle;
    unsigned io_users;
    bool io_ready;

    // ---- error/close state ----
    int       closed;           // teardown began (pigeon_ngtcp2_transport_close)
    bool      broken;           // aborted, or ngtcp2 reported a fatal error: every call fails
    bool      close_sent;       // a CONNECTION_CLOSE was written (abort or close)
    char      last_error[128];  // human-readable error string

    // ---- configuration (retained for reconnect / diagnostics) ----
    char        host[256];
    char        port[16];
    char        instance_id[64];
    bool        insecure_skip_verify;
    pigeon_role role;
    char        token[128];
    uint32_t    idle_timeout_ms; // 0 = PIGEON_NGTCP2_IDLE_TIMEOUT_MS

    // ---- ownership proof (🎯T73.10) ----
    // Set by a REGISTER with an empty instance_id: the relay-issued
    // capability that LISTEN dials on the assigned ID must present.
    uint8_t     listen_capability[PIGEON_LISTEN_CAPABILITY_LEN];
    bool        has_listen_capability;
    // ---- connect admission (docs/protocol-v2.md section 5.5) ----
    // Set by a CONNECT: the relay's challenge, which message 1 carries.
    uint8_t     admit_challenge[PIGEON_ADMIT_CHALLENGE_LEN];
    bool        has_admit_challenge;
    // ---- direct LAN dial (PIGEON_ROLE_LAN, 🎯T94) ----
    uint8_t     lan_cert_hash[PIGEON_LAN_CERT_HASH_LEN];
    uint8_t     lan_greeting[PIGEON_LAN_GREETING_MAX];
    size_t      lan_greeting_len;
} pigeon_ngtcp2_transport;

// Initialize the transport and establish a QUIC connection to the relay.
//
// On success, t->transport is wired up and ready to hand to pigeon_init().
// Returns 0 on success, -1 on failure (check t->last_error for a description).
//
// Memory: all state lives in *t.  No heap allocation by pigeon code.
int pigeon_ngtcp2_transport_init(pigeon_ngtcp2_transport *t,
                                 const pigeon_ngtcp2_config *cfg);

// Close the QUIC connection and free OpenSSL/ngtcp2 objects. Wakes and joins
// already-entered transport operations. A graceful close lingers: if this
// side has ended its primary stream (pigeon_session_close), it first waits
// up to 1 s, for the peer's end if this side ended first, or for the relay
// to close the connection if this side answered the peer's end, so the
// relay reads the close record before the CONNECTION_CLOSE (🎯T73.13).
// Caller owns session/connection quiescence and must not free the containing allocation until their
// high-level pigeon_stream_* calls have returned; no new call may begin
// once teardown starts.
void pigeon_ngtcp2_transport_close(pigeon_ngtcp2_transport *t);

// Convenience: return &t->transport for passing to pigeon_init().
static inline pigeon_transport *
pigeon_ngtcp2_as_transport(pigeon_ngtcp2_transport *t)
{
    return &t->transport;
}

// The primary QUIC stream's handle (the stream opened during init, which
// carried the relay greeting). Hand it to the session handshake or a
// pairing. Returns NULL before a successful init or after close.
pigeon_stream_handle *
pigeon_ngtcp2_transport_primary_handle(pigeon_ngtcp2_transport *t);

// A CONNECT's admission challenge R (PIGEON_ADMIT_CHALLENGE_LEN bytes),
// which handshake message 1 carries (docs/protocol-v2.md section 5.5);
// NULL for any other role or before a successful init.
const uint8_t *
pigeon_ngtcp2_transport_admit_challenge(const pigeon_ngtcp2_transport *t);

// The ngtcp2 transport a pigeon_connect connection owns (for callers
// that need to close the transport before pigeon_connect_close). The
// connection still owns it.
struct pigeon_connection;
pigeon_ngtcp2_transport *pigeon_connect_transport(struct pigeon_connection *c);

#endif // PIGEON_NGTCP2_TRANSPORT_H
