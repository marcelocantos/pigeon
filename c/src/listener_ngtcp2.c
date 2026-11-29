// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// High-level ngtcp2 bring-up wrappers for the multi-channel API
// (T45 remote-Listen L1):
//
//   * pigeon_register: dials the register control connection
//     (PIGEON_ROLE_REGISTER) and wires an ngtcp2 listen-dialer
//     (PIGEON_ROLE_LISTEN) into pigeon_listener_init. Each accepted
//     client rides its own bridged listen connection.
//   * pigeon_connect:  spins up PIGEON_ROLE_CONNECT, binds the primary
//     QUIC stream as a multi-channel slot, and runs the v2 session
//     handshake on it (pigeon_session_connect).
//
// Lives in its own compilation unit because both wrappers depend on
// pigeon_ngtcp2_transport (which links against ngtcp2 + quictls /
// libsodium). The amalgamated build (dist/pigeon.c) does NOT include
// this file; the ngtcp2 transport is opt-in at link time (see
// test-c-ngtcp2 in the Makefile).
//
// Memory model: the listener owns the register control transport and
// tears it down inside pigeon_listener_close. Each accepted Session
// owns its own listen transport (produced by the listen-dialer) and
// closes it inside pigeon_session_free via the owner hooks.

#include "pigeon/ngtcp2_transport.h"
#include "pigeon/pigeon.h"
#include "pigeon/noise.h"
#include "pigeon/pairing.h"
#include "pigeon/connect.h"

#include <sodium.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// Forward-declare the internal hook in listener.c (intentionally not
// in the public header — only control-transport-owning wrappers in
// this library need it).
extern void pigeon_listener_set_owned_control(
    pigeon_listener *l,
    void *transport,
    void (*close_fn)(void *),
    void (*free_fn)(void *));

extern void pigeon_listener_set_dial_userdata_free(
    pigeon_listener *l,
    void (*free_fn)(void *));

// Trampolines that adapt pigeon_ngtcp2_transport_close / free for the
// generic void* signatures used by the owned-control and listen-owner
// hooks.
static void ngtcp2_close_trampoline(void *t)
{
    pigeon_ngtcp2_transport_close((pigeon_ngtcp2_transport *)t);
}

static void ngtcp2_free_trampoline(void *t)
{
    free(t);
}

// --- Listen-dialer ---
//
// Parked as the listener's dial_userdata. Holds the relay coordinates
// needed to dial a fresh PIGEON_ROLE_LISTEN connection per accept.

typedef struct {
    char host[256];
    char port[16];
    char instance_id[64];
    char token[128];
    bool have_token;

    // Ownership proof for each listen dial (🎯T73.10) and the session
    // handshake's static key. Wiped by listen_dial_ctx_free.
    pigeon_keypair identity;
    bool           have_identity;

    // The register's relay certificate checks, for every listen dial
    // (🎯T72.2). The strings are heap copies owned by this context.
    pigeon_tls_config tls;
} listen_dial_ctx;

static void listen_dial_ctx_free(void *p)
{
    if (!p) return;
    listen_dial_ctx *ctx = p;
    free((char *)ctx->tls.ca_file);
    free((char *)ctx->tls.ca_pem);
    sodium_memzero(p, sizeof(listen_dial_ctx));
    free(p);
}

// strdup, which strict C11 builds do not declare.
static char *dup_cstr(const char *s)
{
    size_t n = strlen(s) + 1;
    char *d = malloc(n);
    if (d) memcpy(d, s, n);
    return d;
}

// Copies src into *dst with its strings duplicated. Returns 0, or -1 on
// allocation failure (leaving *dst's strings NULL).
static int tls_config_copy(pigeon_tls_config *dst, const pigeon_tls_config *src)
{
    dst->insecure_skip_verify = src->insecure_skip_verify;
    dst->ca_file = src->ca_file ? dup_cstr(src->ca_file) : NULL;
    dst->ca_pem = src->ca_pem ? dup_cstr(src->ca_pem) : NULL;
    if ((src->ca_file && !dst->ca_file) || (src->ca_pem && !dst->ca_pem)) {
        free((char *)dst->ca_file);
        free((char *)dst->ca_pem);
        dst->ca_file = dst->ca_pem = NULL;
        return -1;
    }
    return 0;
}

// pigeon_listen_dialer implementation: dial one fresh listen
// connection, wait for the relay's instance-ID ack, and hand back the
// transport vtable + primary handle + owner cookie (the heap
// transport, torn down via the owner hooks).
static int ngtcp2_dial_listen(void *userdata,
                              pigeon_transport *out_transport,
                              pigeon_stream_handle **out_primary,
                              void **out_owner)
{
    listen_dial_ctx *ctx = (listen_dial_ctx *)userdata;

    pigeon_ngtcp2_transport *tr =
        (pigeon_ngtcp2_transport *)calloc(1, sizeof(*tr));
    if (!tr) return -1;

    pigeon_ngtcp2_config cfg = {
        .host         = ctx->host,
        .port         = ctx->port,
        .instance_id  = ctx->instance_id,
        .tls          = ctx->tls,
        .timeout_ms   = 0,
        .role         = PIGEON_ROLE_LISTEN,
        .token        = ctx->have_token ? ctx->token : NULL,
        .identity     = ctx->have_identity ? &ctx->identity : NULL,
    };
    if (pigeon_ngtcp2_transport_init(tr, &cfg) != 0) {
        free(tr);
        return -1;
    }

    pigeon_stream_handle *primary =
        pigeon_ngtcp2_transport_primary_handle(tr);
    if (primary == NULL) {
        pigeon_ngtcp2_transport_close(tr);
        free(tr);
        return -1;
    }

    *out_transport = *pigeon_ngtcp2_as_transport(tr);
    *out_primary   = primary;
    *out_owner     = tr;
    return 0;
}

int pigeon_register(const pigeon_register_args *a,
                    pigeon_listener **out_listener,
                    char *out_instance_id, size_t out_instance_id_cap)
{
    if (!out_listener) return -1;
    *out_listener = NULL;
    if (!a || !a->relay_host || !a->relay_port || !a->identity || !a->lookup) return -1;

    // The instance a session listener serves is the one derived from its
    // static key: the session prologue binds InstanceID(identity).
    char own_id[PIGEON_INSTANCE_ID_LEN + 1];
    if (pigeon_instance_id_from_public_key(a->identity->public_key, own_id, sizeof(own_id)) != 0) {
        return -1;
    }
    const char *instance_id = (a->instance_id && a->instance_id[0] != '\0') ? a->instance_id : own_id;

    // 1. Dial the register control connection. The relay demands proof
    //    of the key behind the ID and holds the connection open for the
    //    instance's lifetime.
    pigeon_ngtcp2_transport *ctrl =
        (pigeon_ngtcp2_transport *)calloc(1, sizeof(*ctrl));
    if (!ctrl) return -1;

    pigeon_ngtcp2_config ctrl_cfg = {
        .host        = a->relay_host,
        .port        = a->relay_port,
        .instance_id = instance_id,
        .tls         = a->tls,
        .timeout_ms  = 0,
        .role        = PIGEON_ROLE_REGISTER,
        .token       = a->token,
        .identity    = a->identity,
    };
    if (pigeon_ngtcp2_transport_init(ctrl, &ctrl_cfg) != 0) {
        free(ctrl);
        return -1;
    }

    if (out_instance_id != NULL && out_instance_id_cap > 0) {
        size_t n = strlen(ctrl->instance_id);
        if (n >= out_instance_id_cap) n = out_instance_id_cap - 1;
        memcpy(out_instance_id, ctrl->instance_id, n);
        out_instance_id[n] = '\0';
    }

    // 2. The listen-dialer context. It keeps the identity for the listen
    //    dials' ownership proofs and as the handshake's static key.
    listen_dial_ctx *dctx = (listen_dial_ctx *)calloc(1, sizeof(*dctx));
    if (!dctx) {
        pigeon_ngtcp2_transport_close(ctrl);
        free(ctrl);
        return -1;
    }
    snprintf(dctx->host, sizeof(dctx->host), "%s", a->relay_host);
    snprintf(dctx->port, sizeof(dctx->port), "%s", a->relay_port);
    snprintf(dctx->instance_id, sizeof(dctx->instance_id), "%s", ctrl->instance_id);
    if (a->token && a->token[0] != '\0') {
        snprintf(dctx->token, sizeof(dctx->token), "%s", a->token);
        dctx->have_token = true;
    }
    dctx->identity = *a->identity;
    dctx->have_identity = true;
    if (tls_config_copy(&dctx->tls, &a->tls) != 0) {
        listen_dial_ctx_free(dctx);
        pigeon_ngtcp2_transport_close(ctrl);
        free(ctrl);
        return -1;
    }

    // 3. The listener around the control transport and listen-dialer.
    pigeon_noise_static_key key;
    pigeon_noise_static_key_from_keypair(&key, &dctx->identity);
    pigeon_listener_args la = {
        .control = pigeon_ngtcp2_as_transport(ctrl),
        .identity = &key,
        .dial_listen = ngtcp2_dial_listen,
        .dial_userdata = dctx,
        .owner_close = ngtcp2_close_trampoline,
        .owner_free = ngtcp2_free_trampoline,
        .lookup = a->lookup,
        .lookup_userdata = a->lookup_userdata,
        .datagrams = a->datagrams,
        .datagram_count = a->datagram_count,
    };
    if (pigeon_listener_init(&la, out_listener) != 0) {
        listen_dial_ctx_free(dctx);
        pigeon_ngtcp2_transport_close(ctrl);
        free(ctrl);
        return -1;
    }

    // Hand ownership of the register control transport and the listen-
    // dialer context to the listener so pigeon_listener_close tears
    // both down.
    pigeon_listener_set_owned_control(*out_listener, ctrl,
                                      ngtcp2_close_trampoline,
                                      ngtcp2_free_trampoline);
    pigeon_listener_set_dial_userdata_free(*out_listener, listen_dial_ctx_free);
    return 0;
}

// --- pigeon_connect (T32.4) ---
//
// Fused client-side bring-up: spin up PIGEON_ROLE_CONNECT to the
// record's peer instance, bind the primary stream as a multi-channel
// slot, and run the session handshake as the initiator. The returned
// pigeon_connection owns the ngtcp2 transport and the session;
// pigeon_connect_close tears both down.

struct pigeon_connection {
    pigeon_ngtcp2_transport *transport;
    pigeon_session          *session;
    pigeon_keypair           identity; // the handshake's static key; wiped on close
};

int pigeon_connect(const pigeon_connect_args *a, pigeon_connection **out_conn)
{
    if (!out_conn) return -1;
    *out_conn = NULL;
    if (!a || !a->relay_host || !a->relay_port || !a->identity || !a->record) return -1;

    pigeon_connection *c = (pigeon_connection *)calloc(1, sizeof(*c));
    if (!c) return -1;
    c->identity = *a->identity;
    c->transport = (pigeon_ngtcp2_transport *)calloc(1, sizeof(*c->transport));
    if (!c->transport) {
        sodium_memzero(c, sizeof(*c));
        free(c);
        return -1;
    }

    // connect:<peer instance ID>, the ID computed from the record's peer
    // key (the record decoder checks the stored ID against it).
    pigeon_ngtcp2_config cfg = {
        .host         = a->relay_host,
        .port         = a->relay_port,
        .instance_id  = a->record->peer_instance_id,
        .tls          = a->tls,
        .timeout_ms   = 0,
        .role         = PIGEON_ROLE_CONNECT,
        .token        = a->token,
    };
    if (pigeon_ngtcp2_transport_init(c->transport, &cfg) != 0) {
        free(c->transport);
        sodium_memzero(c, sizeof(*c));
        free(c);
        return -1;
    }

    pigeon_stream_handle *primary = pigeon_ngtcp2_transport_primary_handle(c->transport);
    pigeon_noise_static_key key;
    pigeon_noise_static_key_from_keypair(&key, &c->identity);
    pigeon_session_handshake_args ha = {
        .identity = &key,
        .record = a->record,
        .route = a->route,
        .transport = pigeon_ngtcp2_as_transport(c->transport),
        .primary = primary,
        .datagrams = a->datagrams,
        .datagram_count = a->datagram_count,
    };
    int rv = primary ? pigeon_session_connect(&ha, &c->session) : -1;
    if (rv != PIGEON_OK) {
        pigeon_ngtcp2_transport_close(c->transport);
        free(c->transport);
        sodium_memzero(c, sizeof(*c));
        free(c);
        return rv;
    }
    *out_conn = c;
    return 0;
}

pigeon_session *pigeon_connect_session(pigeon_connection *c)
{
    if (!c) return NULL;
    return c->session;
}

pigeon_ngtcp2_transport *pigeon_connect_transport(pigeon_connection *c)
{
    return c ? c->transport : NULL;
}

void pigeon_connect_close(pigeon_connection *c)
{
    if (!c) return;
    pigeon_session_free(c->session);
    c->session = NULL;
    if (c->transport) {
        pigeon_ngtcp2_transport_close(c->transport);
        free(c->transport);
        c->transport = NULL;
    }
    sodium_memzero(c, sizeof(*c));
    free(c);
}
