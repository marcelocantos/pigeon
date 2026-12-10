// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// The v2 session object (docs/protocol-v2.md sections 7, 11-14):
// struct layouts and the internal constructor.
//
// Internal: not installed and not part of dist/pigeon.h. The
// amalgamation inlines it into dist/pigeon.c after record_internal.h.
// Include it after pigeon.h and record_internal.h.

#ifndef PIGEON_SESSION_INTERNAL_H
#define PIGEON_SESSION_INTERNAL_H

#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// A verified datagram part held for the receive of its own channel
// (section 12.5). The chunk is application plaintext; it is wiped when it
// is delivered, dropped or freed with the session.
typedef struct pigeon_dg_part pigeon_dg_part;
struct pigeon_dg_part {
    pigeon_dg_part               *next;
    pigeon_record_datagram_header hdr;
    size_t                        len;
    uint8_t                       data[];
};

struct pigeon_stream {
    pigeon_session       *session;
    pigeon_stream_handle *handle;
    // The name from the open body. A reserved library name starts with
    // 0x00, so name_len, not the NUL terminator, gives its length.
    char                  name[PIGEON_MAX_STREAM_NAME_LEN + 1]; // NUL-terminated
    size_t                name_len;
    uint8_t               opener_role;
    uint64_t              number;

    // Send side: the counter is taken and the record sent under one
    // lock, so records reach the wire in counter order.
    pthread_mutex_t       send_mu;
    pigeon_record_cipher  send;
    bool                  send_closed; // close record sent
    // Set by pigeon_stream_reset without send_mu, which a sender blocked
    // in the transport may hold; checked by every send under send_mu.
    atomic_bool           reset;

    // Receive side.
    pthread_mutex_t       recv_mu;
    pigeon_record_cipher  recv;
    bool                  recv_closed; // verified close record received
    int                   recv_error;  // nonzero: every later recv returns it
};

struct pigeon_session {
    uint8_t               role;      // PIGEON_RECORD_ROLE_*
    uint8_t               peer_role;
    atomic_bool           aborted;

    // The peer, from the handshake (section 3), and the route the
    // initiator selected (section 6.7). Set before the session is handed
    // to any caller, then read-only.
    uint8_t               peer_static[PIGEON_RECORD_STATIC_KEY_LEN];
    char                  peer_instance_id[PIGEON_INSTANCE_ID_LEN + 1];
    char                  route[PIGEON_RECORD_ROUTE_MAX + 1];

    // When set, peer-opened streams with a reserved library name
    // (section 11.5) are delivered by pigeon_session_accept_next_stream
    // instead of being reset. Set before any accept; read-only after.
    bool                  deliver_library_streams;

    // Split() masters (section 6.8). Read only while deriving stream
    // ciphers, under masters_mu; wiped on abort and free.
    pthread_mutex_t       masters_mu;
    uint8_t               send_master[PIGEON_RECORD_KEY_LEN];
    uint8_t               recv_master[PIGEON_RECORD_KEY_LEN];

    pigeon_transport      transport;

    // The primary stream (section 11.4): O = initiator, N = 0, no
    // header and no open record. The library owns its records.
    pigeon_stream_handle *primary;
    pthread_mutex_t       primary_send_mu;
    pigeon_record_cipher  primary_send;
    bool                  primary_close_sent;
    pthread_mutex_t       primary_recv_mu;
    pigeon_record_cipher  primary_recv;

    // Streams this side opens: numbers from 1 (section 11.5). The
    // number is taken and the first frame written under one lock, so
    // numbers reach the peer in nearly increasing order.
    pthread_mutex_t       open_mu;
    uint64_t              next_stream_number;

    // Streams the peer opens: the seen-number window (section 11.6)
    // and the by-name buffer of streams nobody has asked for yet.
    pthread_mutex_t       accept_mu;
    pigeon_record_window  seen;
    pigeon_stream        *incoming[PIGEON_SESSION_MAX_INCOMING];

    // Datagrams (section 12).
    pigeon_dgchannel_def  datagrams[PIGEON_MAX_DATAGRAM_CHANNELS];
    size_t                datagram_count;
    size_t                max_dg_payload;

    pthread_mutex_t       dg_send_mu;
    uint8_t               dg_send_key[PIGEON_RECORD_KEY_LEN];
    uint64_t              dg_next_seq;
    uint32_t              dg_next_msg_id; // per-session, from 1, skips 0

    // Receive: dg_recv_mu guards the key, the window and the queue of
    // parts a receive of one channel drew for another (oldest first, at
    // most PIGEON_SESSION_DATAGRAM_QUEUE per channel).
    pthread_mutex_t       dg_recv_mu;
    uint8_t               dg_recv_key[PIGEON_RECORD_KEY_LEN];
    pigeon_record_window  dg_window;
    pigeon_dg_part       *dg_queue_head;
    pigeon_dg_part       *dg_queue_tail;
    // One reader at a time is inside the transport's datagram read
    // (dg_reading); the others wait on dg_cv, under dg_recv_mu.
    bool                  dg_reading;
    pthread_cond_t        dg_cv;
    atomic_uint_fast64_t  dg_dropped;

    // An adopted listen transport (pigeon_listener_accept): closed and
    // freed by pigeon_session_free.
    void                 *owner;
    pigeon_listen_owner_fn owner_close;
    pigeon_listen_owner_fn owner_free;
};

typedef struct {
    uint8_t                     role; // PIGEON_RECORD_ROLE_*
    const uint8_t              *send_master; // PIGEON_RECORD_KEY_LEN bytes
    const uint8_t              *recv_master; // PIGEON_RECORD_KEY_LEN bytes
    const pigeon_transport     *transport;
    pigeon_stream_handle       *primary;
    const pigeon_dgchannel_def *datagrams;
    size_t                      datagram_count;
} pigeon_session_masters_args;

// The one constructor behind pigeon_session_new: builds a session from
// directional master keys and runs key confirmation (section 7). The
// caller wipes its copies of the masters.
//
// Its only other callers are the C tests, which build sessions from
// chosen masters to check the record layer.
int pigeon_session_new_from_masters(const pigeon_session_masters_args *args,
                                    pigeon_session **out);

// Records the route the initiator selected (section 6.7). Called by the
// session handshake before the session is handed to any caller. The
// route must already be valid (at most PIGEON_RECORD_ROUTE_MAX bytes).
void pigeon_session_set_route(pigeon_session *s, const char *route, size_t route_len);

// --- Library streams (section 11.5) ---
//
// The reserved names 0x00 || "pigeon.enumerate", 0x00 || "pigeon.lan"
// and 0x00 || "pigeon.goaway" carry library signals (route discovery,
// the LAN offer, go-away) inside the sealed open record. A language
// binding that implements them opts in here; without it the core resets
// such streams (its local stream policy admits none of them).

// Deliver reserved-name streams from pigeon_session_accept_next_stream.
void pigeon_session_set_deliver_library_streams(pigeon_session *s, bool deliver);

// Accept the next peer-opened stream with this reserved library name
// (name_len bytes, first byte 0x00), buffering any other stream that
// arrives first for a later accept. Needs deliver_library_streams.
// PIGEON_ERR_NAME for a name that is not reserved. Otherwise as
// pigeon_session_accept_incoming_stream; a transport read deadline
// bounds the wait.
int pigeon_session_accept_library_stream(pigeon_session *s,
                                         const uint8_t *name, size_t name_len,
                                         pigeon_stream **out_stream);

// Open a stream with a reserved library name (name_len bytes, first byte
// 0x00). PIGEON_ERR_NAME for any other name. Otherwise as
// pigeon_session_open_stream.
int pigeon_session_open_library_stream(pigeon_session *s,
                                       const uint8_t *name, size_t name_len,
                                       pigeon_stream **out_stream);

// The stream's name bytes and length (a library name starts with 0x00).
const uint8_t *pigeon_stream_name_bytes(const pigeon_stream *st, size_t *out_len);

// The transport handle the stream runs on (for bindings that track
// their own per-handle state and must release it after
// pigeon_stream_free).
pigeon_stream_handle *pigeon_stream_transport_handle(const pigeon_stream *st);

// Receive the next valid datagram on any declared channel (parts held by
// earlier per-channel receives first, oldest first). Datagrams
// that fail the replay window, the tag or plaintext checks, or name an
// undeclared channel, are dropped and counted. Returns the chunk length
// and fills *channel_id and *part, PIGEON_ERR_TOO_LARGE when buf cannot
// hold the chunk (the datagram is consumed), or an error from the
// transport.
int pigeon_session_datagram_recv_any(pigeon_session *s,
                                     uint8_t *buf, size_t buf_len,
                                     uint64_t *channel_id,
                                     pigeon_datagram_part *part);

#endif // PIGEON_SESSION_INTERNAL_H
