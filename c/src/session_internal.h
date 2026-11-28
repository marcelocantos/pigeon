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

struct pigeon_stream {
    pigeon_session       *session;
    pigeon_stream_handle *handle;
    char                  name[PIGEON_MAX_STREAM_NAME_LEN + 1]; // NUL-terminated
    uint8_t               opener_role;
    uint64_t              number;

    // Send side: the counter is taken and the record sent under one
    // lock, so records reach the wire in counter order.
    pthread_mutex_t       send_mu;
    pigeon_record_cipher  send;
    bool                  send_closed; // close record sent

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

    pthread_mutex_t       dg_recv_mu;
    uint8_t               dg_recv_key[PIGEON_RECORD_KEY_LEN];
    pigeon_record_window  dg_window;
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
// Its only other callers are the v1 activation paths
// (pigeon_connect_on_transport, c/src/listener.c), which derive the
// masters from a v1 pairing record until 🎯T73.4 replaces them with
// the session handshake.
int pigeon_session_new_from_masters(const pigeon_session_masters_args *args,
                                    pigeon_session **out);

#endif // PIGEON_SESSION_INTERNAL_H
