// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// ngtcp2_transport — QUIC transport for the pigeon C client library.
//
// Implements the pigeon_transport vtable using ngtcp2 (QUIC) + quictls
// (OpenSSL with QUIC extensions) as TLS backend.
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
//      (pigeon_relay_auth_proof) or, for a LISTEN on a relay-assigned ID,
//      the listen capability from the register ack.
//   5. Read the relay's framed ack: the assigned instance ID (register;
//      followed by a 32-byte listen capability when the relay assigned
//      the ID), the instance-ID ack (listen), or "ok" (connect, once
//      bridged).
//   6. Use that stream for all subsequent pigeon_transport stream calls.
//   7. Send/receive QUIC datagrams for pigeon_transport datagram calls.
//
// Memory model
// ------------
// pigeon_ngtcp2_transport contains all state.  Callers may allocate it
// on the stack, as a static, or embedded in a larger struct — no heap
// allocation is required by pigeon's transport layer itself.
//
// ngtcp2 and OpenSSL will internally allocate memory as needed; that is
// outside pigeon's scope and is documented here as the accepted boundary.
//
// Thread safety
// -------------
// Full-duplex: one send and one receive per stream may overlap. Concurrent
// receives on the same stream are unsupported. Stop initiating new calls
// before close: it joins already-entered transport operations, but callers
// must keep the enclosing session alive until high-level calls have joined.
// No call may start after teardown begins.
//
// TLS certificate validation
// --------------------------
// By default, server certificate verification is disabled so that the
// development relay's self-signed certificate is accepted.  Pass
// verify_peer=true and set ca_cert_pem_path to a CA bundle to enable
// verification in production.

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

// Maximum pending send data in the stream send buffer.
#define PIGEON_NGTCP2_STREAM_BUF 65536

// Maximum pending received stream data.
#define PIGEON_NGTCP2_RECV_BUF 65536

// Role of this transport endpoint relative to the relay handshake
// (T45 remote-Listen L1; see protocol/wireformats.yaml).
typedef enum {
    // Client side: send "connect:<instance_id>" on the primary stream.
    // instance_id identifies the peer (backend) we want to reach. The
    // relay matches a parked listen, writes an "ok" ack, then bridges
    // this whole connection end-to-end to the backend's listen.
    PIGEON_ROLE_CONNECT = 0,

    // Backend control side: send "register[:<token>[:<instance_id>]]".
    // instance_id is the (optional) self-assigned ID; the relay echoes
    // back the actual assigned ID on the same stream and holds the
    // connection open for the instance's lifetime (no traffic flows on
    // it). token is an (optional) bearer token. Either or both may be
    // NULL/empty; the wire form collapses accordingly.
    PIGEON_ROLE_REGISTER = 1,

    // Backend listen side: send "listen[:<token>[:<instance_id>]]".
    // instance_id targets a previously-registered backend; the relay
    // acks with the instance ID, then parks this connection until a
    // client matches, at which point it byte-bridges the two whole QUIC
    // connections end-to-end.
    PIGEON_ROLE_LISTEN = 2,
} pigeon_role;

// Configuration passed to pigeon_ngtcp2_transport_init.
typedef struct {
    const char *host;           // relay hostname or IP (required)
    const char *port;           // relay UDP port, e.g. "4433" (required)
    const char *instance_id;    // pigeon instance ID — required for CONNECT and
                                // LISTEN; optional self-assigned ID for REGISTER
    int         verify_peer;    // 1 = verify server cert, 0 = skip (default 0)
    const char *ca_cert_file;   // path to CA bundle PEM (NULL = system default)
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
} pigeon_ngtcp2_config;

// Internal ring-buffer for stream receive data.
typedef struct {
    uint8_t  buf[PIGEON_NGTCP2_RECV_BUF];
    size_t   head;   // read position
    size_t   tail;   // write position
    size_t   used;   // bytes available
} pigeon_stream_ringbuf;

// Maximum concurrent extra (non-primary) streams per ngtcp2 transport.
// The post-T22 wire opens each named channel as its own QUIC stream;
// this is the cap for those multi-stream slots.
#define PIGEON_NGTCP2_MAX_EXTRA_STREAMS 16

// Per-stream state for an extra (post-T22) multi-stream slot. The
// primary stream is still tracked by the original t->stream_id /
// t->recv_buf fields below for legacy single-stream compatibility.
typedef struct {
    int64_t               stream_id;    // ngtcp2 stream ID (-1 if free)
    bool                  in_use;
    bool                  peer_opened;  // remote opened it (we accepted)
    bool                  fin_received;
    bool                  closing;      // local reset or peer reset cancels reads
    bool                  write_closed; // local FIN; read half remains usable
    unsigned              readers;
    pigeon_stream_ringbuf recv_buf;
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
    pigeon_ngtcp2_conn_handle *conn;          // ngtcp2_conn*

    // ngtcp2 connection-id ref (used as app-data for TLS callbacks)
    // Declared as char[] to avoid pulling in ngtcp2 headers here.
    char                      conn_ref[64];   // ngtcp2_crypto_conn_ref

    // ---- primary stream state (legacy single-stream API) ----
    int64_t                   stream_id;      // primary bidi stream ID (-1 = not yet open)
    int                       stream_opened;  // 1 after handshake stream created
    int                       handshake_done; // 1 after pigeon protocol handshake sent
    pigeon_stream_ringbuf     recv_buf;       // primary stream receive buffer

    // ---- extra streams (post-T22 multi-channel) ----
    pigeon_ngtcp2_stream_slot extra_streams[PIGEON_NGTCP2_MAX_EXTRA_STREAMS];
    int  accept_queue[PIGEON_NGTCP2_MAX_EXTRA_STREAMS];
    int  accept_head, accept_tail, accept_count;

    // ---- primary-stream-as-slot (multi-channel API on stream 0) ----
    //
    // The post-T22 pigeon_session API takes pigeon_stream_handle*
    // values for both the primary (bound by pigeon_connect / the listen dialer)
    // and every named sub-stream. Legacy callers reach the primary via
    // t->stream_id / t->recv_buf; multi-channel callers reach it via
    // pigeon_ngtcp2_transport_primary_handle(t), which lazily binds the
    // primary into an extra-streams slot (no separate code path in the
    // on-stream callbacks). -1 means the primary has not been exposed
    // as a slot; recv_stream_data_cb then routes primary bytes to the
    // legacy t->recv_buf as before.
    int  primary_slot_idx;

    // ---- packet I/O buffers (stack-allocated in functions, not here) ----
    // ngtcp2 write functions are called with temporary stack buffers.

    // ---- datagram receive queue ----
    // Simple fixed-depth ring of pointers to malloc'd datagrams.
    // ngtcp2/OpenSSL alloc these; pigeon frees them after delivery.
    uint8_t  *dgram_data[16];
    size_t    dgram_len[16];
    int       dgram_head;
    int       dgram_tail;
    int       dgram_count;

    // ---- synchronized steady-state I/O ----
    pthread_mutex_t io_mu;
    pthread_cond_t io_idle;
    unsigned io_users;
    bool io_ready;
    bool io_active;

    // ---- error/close state ----
    int       closed;
    char      last_error[128];  // human-readable error string

    // ---- configuration (retained for reconnect / diagnostics) ----
    char        host[256];
    char        port[16];
    char        instance_id[64];
    int         verify_peer;
    pigeon_role role;
    char        token[128];

    // ---- ownership proof (🎯T73.10) ----
    // Set by a REGISTER with an empty instance_id: the relay-issued
    // capability that LISTEN dials on the assigned ID must present.
    uint8_t     listen_capability[PIGEON_LISTEN_CAPABILITY_LEN];
    bool        has_listen_capability;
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
// already-entered transport operations. Caller owns session/connection
// quiescence and must not free the containing allocation until their
// high-level pigeon_stream_* calls have returned; no new call may begin
// once teardown starts.
void pigeon_ngtcp2_transport_close(pigeon_ngtcp2_transport *t);

// Convenience: return &t->transport for passing to pigeon_init().
static inline pigeon_transport *
pigeon_ngtcp2_as_transport(pigeon_ngtcp2_transport *t)
{
    return &t->transport;
}

// Bind the primary QUIC stream (stream 0, opened during init) into the
// extra-streams slot table and return its pigeon_stream_handle. From
// this point on, incoming primary-stream bytes are queued on the slot
// rather than on the legacy t->recv_buf; the legacy transport_send_stream /
// transport_recv_stream entries continue to work against t->recv_buf
// only if pigeon_ngtcp2_transport_primary_handle has NOT been called.
//
// Required for handing the primary stream off to the session API
// (pigeon_session_connect / pigeon_session_accept) or a pairing.
// Returns NULL if the slot table is full or the primary has not been
// opened yet. Idempotent: subsequent calls return the same handle.
pigeon_stream_handle *
pigeon_ngtcp2_transport_primary_handle(pigeon_ngtcp2_transport *t);

// The ngtcp2 transport a pigeon_connect connection owns (for callers
// that need to close the transport before pigeon_connect_close). The
// connection still owns it.
struct pigeon_connection;
pigeon_ngtcp2_transport *pigeon_connect_transport(struct pigeon_connection *c);

#endif // PIGEON_NGTCP2_TRANSPORT_H
