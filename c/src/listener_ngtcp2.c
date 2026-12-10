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
// pigeon_ngtcp2_transport (which links against ngtcp2 + OpenSSL /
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
        // The relay's admit requests (section 5.5) arrive on the
        // control's primary stream; the listener answers them.
        .control_primary = pigeon_ngtcp2_transport_primary_handle(ctrl),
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
// pigeon_connection owns the ngtcp2 transports and the session;
// pigeon_connect_close tears them down.
//
// LAN upgrade (🎯T94). The session never holds an ngtcp2 vtable
// directly: it runs on the connection's switching transport, which
// forwards every call to the active carrier, the relay connection and
// then, after an upgrade, the direct one. The swap happens inside
// pigeon_connect, before any caller can hold a stream, so the only
// relay handle that outlives it is the primary's, which the switch maps
// to the direct connection's control stream (the session's primary from
// then on, as in Go's swapTransport). The relay connection stays open
// until pigeon_connect_close: the backend writes "ok" (the LAN server's
// ack) before it swaps its own carrier, then closes the relay side
// itself.

// Library stream name of the LAN offer (section 11.5): 0x00 || "pigeon.lan".
static const uint8_t k_lan_stream_name[] = "\0pigeon.lan";
#define LAN_STREAM_NAME_LEN (sizeof(k_lan_stream_name) - 1)

#define LAN_DEFAULT_TIMEOUT_MS 3000
#define LAN_OFFER_MAX 1024
#define LAN_ADDR_MAX 128
#define LAN_CHALLENGE_MAX 64

// Library-stream hooks from session.c (internal, not in the public header).
void pigeon_session_set_deliver_library_streams(pigeon_session *s, bool deliver);
int pigeon_session_accept_library_stream(pigeon_session *s,
                                         const uint8_t *name, size_t name_len,
                                         pigeon_stream **out_stream);

struct pigeon_connection {
    pigeon_ngtcp2_transport *transport;     // the relay connection
    pigeon_ngtcp2_transport *lan;           // the direct connection, once upgraded
    pigeon_transport         sw;            // the switching vtable the session runs on
    pigeon_transport        *active;        // &transport->transport or &lan->transport
    pigeon_stream_handle    *relay_primary;
    pigeon_stream_handle    *lan_primary;
    pigeon_session          *session;
    pigeon_keypair           identity;      // the handshake's static key; wiped on close
    char                     lan_status[192];
};

// The relay's primary handle names the direct connection's control
// stream once the session has moved; every other handle is the active
// carrier's own.
static pigeon_stream_handle *sw_handle(pigeon_connection *c, pigeon_stream_handle *h)
{
    return (c->lan && h == c->relay_primary) ? c->lan_primary : h;
}

static int sw_send_datagram(void *u, const uint8_t *data, size_t len)
{
    pigeon_transport *a = ((pigeon_connection *)u)->active;
    return a->send_datagram(a->userdata, data, len);
}

static int sw_recv_datagram(void *u, uint8_t *buf, size_t len, size_t *out)
{
    pigeon_transport *a = ((pigeon_connection *)u)->active;
    return a->recv_datagram(a->userdata, buf, len, out);
}

static int sw_open_stream(void *u, pigeon_stream_handle **out)
{
    pigeon_transport *a = ((pigeon_connection *)u)->active;
    return a->open_stream(a->userdata, out);
}

static int sw_accept_stream(void *u, pigeon_stream_handle **out)
{
    pigeon_transport *a = ((pigeon_connection *)u)->active;
    return a->accept_stream(a->userdata, out);
}

static int sw_send_on_stream(void *u, pigeon_stream_handle *h, const uint8_t *data, size_t len)
{
    pigeon_connection *c = u;
    return c->active->send_on_stream(c->active->userdata, sw_handle(c, h), data, len);
}

static int sw_recv_on_stream(void *u, pigeon_stream_handle *h, uint8_t *buf, size_t len, size_t *out)
{
    pigeon_connection *c = u;
    return c->active->recv_on_stream(c->active->userdata, sw_handle(c, h), buf, len, out);
}

static int sw_close_stream(void *u, pigeon_stream_handle *h)
{
    pigeon_connection *c = u;
    return c->active->close_stream(c->active->userdata, sw_handle(c, h));
}

static int sw_reset_stream(void *u, pigeon_stream_handle *h)
{
    pigeon_connection *c = u;
    return c->active->reset_stream(c->active->userdata, sw_handle(c, h));
}

static int sw_set_read_deadline(void *u, uint32_t timeout_ms, unsigned flags)
{
    pigeon_transport *a = ((pigeon_connection *)u)->active;
    return a->set_read_deadline(a->userdata, timeout_ms, flags);
}

static void sw_abort(void *u, uint64_t app_error_code)
{
    pigeon_transport *a = ((pigeon_connection *)u)->active;
    a->abort(a->userdata, app_error_code);
}

static void sw_release_stream(void *u, pigeon_stream_handle *h)
{
    pigeon_connection *c = u;
    c->active->release_stream(c->active->userdata, sw_handle(c, h));
}

static int sw_set_read_cap(void *u, uint32_t timeout_ms)
{
    pigeon_transport *a = ((pigeon_connection *)u)->active;
    return a->set_read_cap ? a->set_read_cap(a->userdata, timeout_ms) : -1;
}

static void sw_discard_datagrams(void *u)
{
    pigeon_transport *a = ((pigeon_connection *)u)->active;
    if (a->discard_datagrams) a->discard_datagrams(a->userdata);
}

static void sw_init(pigeon_connection *c)
{
    c->active = pigeon_ngtcp2_as_transport(c->transport);
    c->sw = (pigeon_transport){
        .userdata          = c,
        .send_datagram     = sw_send_datagram,
        .recv_datagram     = sw_recv_datagram,
        .open_stream       = sw_open_stream,
        .accept_stream     = sw_accept_stream,
        .send_on_stream    = sw_send_on_stream,
        .recv_on_stream    = sw_recv_on_stream,
        .close_stream      = sw_close_stream,
        .reset_stream      = sw_reset_stream,
        .set_read_deadline = sw_set_read_deadline,
        .abort             = sw_abort,
        .release_stream    = sw_release_stream,
        .set_read_cap      = sw_set_read_cap,
        .discard_datagrams = sw_discard_datagrams,
    };
}

// --- The LAN offer (lan.go lanOffer, encoding/json) ---
//
// {"addr":"<host:port>","challenge":"<base64>","cert_hash":"<base64>"}.
// Go marshals []byte as standard base64 with padding. The parser takes
// a flat object of string members and nothing else, which is all Go
// emits for this type.

typedef struct {
    char    host[LAN_ADDR_MAX];
    char    port[8];
    char    addr[LAN_ADDR_MAX];
    uint8_t challenge[LAN_CHALLENGE_MAX];
    size_t  challenge_len;
    uint8_t cert_hash[PIGEON_LAN_CERT_HASH_LEN];
    bool    has_cert_hash;
} lan_offer;

static const char *json_ws(const char *p, const char *end)
{
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++;
    return p;
}

static int hex_digit(char ch)
{
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

// Parses a JSON string at *pp into out (NUL-terminated, at most cap - 1
// bytes). Escapes other than ASCII \uXXXX are refused: none of the
// offer's values can need them.
static int json_string(const char **pp, const char *end, char *out, size_t cap)
{
    const char *p = *pp;
    if (p >= end || *p != '"') return -1;
    p++;
    size_t n = 0;
    while (p < end && *p != '"') {
        char ch = *p++;
        if ((unsigned char)ch < 0x20) return -1;
        if (ch == '\\') {
            if (p >= end) return -1;
            char e = *p++;
            switch (e) {
            case '"': case '\\': case '/': ch = e; break;
            case 'u': {
                if (end - p < 4) return -1;
                int v = 0;
                for (int i = 0; i < 4; i++) {
                    int d = hex_digit(p[i]);
                    if (d < 0) return -1;
                    v = v * 16 + d;
                }
                p += 4;
                if (v == 0 || v > 0x7f) return -1;
                ch = (char)v;
                break;
            }
            default:
                return -1;
            }
        }
        if (n + 1 >= cap) return -1;
        out[n++] = ch;
    }
    if (p >= end) return -1;
    out[n] = '\0';
    *pp = p + 1;
    return 0;
}

static int b64_decode(const char *in, uint8_t *out, size_t cap, size_t *out_len)
{
    return sodium_base642bin(out, cap, in, strlen(in), NULL, out_len, NULL,
                             sodium_base64_VARIANT_ORIGINAL);
}

// "host:port" or "[v6]:port" into o->host / o->port.
static int split_addr(lan_offer *o)
{
    const char *a = o->addr;
    const char *host = a, *host_end, *colon;
    if (*a == '[') {
        host = a + 1;
        host_end = strchr(host, ']');
        if (!host_end || host_end[1] != ':') return -1;
        colon = host_end + 1;
    } else {
        colon = strrchr(a, ':');
        if (!colon) return -1;
        host_end = colon;
    }
    size_t hl = (size_t)(host_end - host);
    const char *port = colon + 1;
    size_t pl = strlen(port);
    if (hl == 0 || hl >= sizeof(o->host) || pl == 0 || pl >= sizeof(o->port)) return -1;
    for (size_t i = 0; i < pl; i++) {
        if (port[i] < '0' || port[i] > '9') return -1;
    }
    memcpy(o->host, host, hl);
    o->host[hl] = '\0';
    memcpy(o->port, port, pl + 1);
    return 0;
}

static int parse_lan_offer(const uint8_t *buf, size_t len, lan_offer *o)
{
    memset(o, 0, sizeof(*o));
    const char *p = (const char *)buf, *end = p + len;
    p = json_ws(p, end);
    if (p >= end || *p++ != '{') return -1;
    p = json_ws(p, end);
    if (p < end && *p == '}') return -1; // empty: no address
    char key[32], val[LAN_OFFER_MAX];
    for (;;) {
        p = json_ws(p, end);
        if (json_string(&p, end, key, sizeof(key)) != 0) return -1;
        p = json_ws(p, end);
        if (p >= end || *p++ != ':') return -1;
        p = json_ws(p, end);
        if (json_string(&p, end, val, sizeof(val)) != 0) return -1;
        if (strcmp(key, "addr") == 0) {
            if (strlen(val) >= sizeof(o->addr)) return -1;
            memcpy(o->addr, val, strlen(val) + 1);
        } else if (strcmp(key, "challenge") == 0) {
            if (b64_decode(val, o->challenge, sizeof(o->challenge), &o->challenge_len) != 0) return -1;
        } else if (strcmp(key, "cert_hash") == 0) {
            size_t hl = 0;
            if (b64_decode(val, o->cert_hash, sizeof(o->cert_hash), &hl) != 0 ||
                hl != sizeof(o->cert_hash)) return -1;
            o->has_cert_hash = true;
        }
        p = json_ws(p, end);
        if (p >= end) return -1;
        if (*p == ',') { p++; continue; }
        if (*p++ != '}') return -1;
        break;
    }
    if (json_ws(p, end) != end) return -1;
    if (o->addr[0] == '\0' || o->challenge_len == 0) return -1;
    return split_addr(o);
}

// lanVerify: {"challenge":"<base64>","instance_id":"<id>"}. The instance
// ID is key-derived, so it needs no escaping; anything else is refused.
static int build_lan_verify(const lan_offer *o, const char *instance_id,
                            uint8_t *out, size_t cap, size_t *out_len)
{
    for (const char *q = instance_id; *q; q++) {
        char ch = *q;
        bool safe = (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
                    (ch >= '0' && ch <= '9') || ch == '-' || ch == '_';
        if (!safe) return -1;
    }
    char b64[sodium_base64_ENCODED_LEN(LAN_CHALLENGE_MAX, sodium_base64_VARIANT_ORIGINAL)];
    sodium_bin2base64(b64, sizeof(b64), o->challenge, o->challenge_len,
                      sodium_base64_VARIANT_ORIGINAL);
    int n = snprintf((char *)out, cap, "{\"challenge\":\"%s\",\"instance_id\":\"%s\"}",
                     b64, instance_id);
    if (n < 0 || (size_t)n >= cap) return -1;
    *out_len = (size_t)n;
    return 0;
}

// Waits for the backend's LAN offer and, on one, moves the session onto
// the direct connection. Leaves c->lan_status saying what happened. The
// session is single-threaded here: pigeon_connect has not returned it.
static void try_lan_upgrade(pigeon_connection *c, const pigeon_connect_args *a)
{
    pigeon_session *s = c->session;
    pigeon_transport *relay = pigeon_ngtcp2_as_transport(c->transport);

    // The offer stream is a library stream (section 11.5): admit it only
    // for this wait, so the default policy (reset) holds afterwards.
    pigeon_session_set_deliver_library_streams(s, true);
    relay->set_read_deadline(relay->userdata, (uint32_t)a->lan_wait_ms, 0);
    pigeon_stream *st = NULL;
    int rv = pigeon_session_accept_library_stream(s, k_lan_stream_name, LAN_STREAM_NAME_LEN, &st);
    uint8_t buf[LAN_OFFER_MAX];
    int got = rv == PIGEON_OK ? pigeon_stream_recv(st, buf, sizeof(buf)) : rv;
    relay->set_read_deadline(relay->userdata, 0, 0);
    pigeon_session_set_deliver_library_streams(s, false);
    // The offer stream ends here: the backend only keeps its side open
    // until the direct connection verifies, and its handle must go back
    // to the relay connection before the switch.
    pigeon_stream_free(st);
    if (rv != PIGEON_OK) {
        snprintf(c->lan_status, sizeof(c->lan_status), "relay: no LAN offer");
        return;
    }
    lan_offer offer;
    if (got <= 0 || parse_lan_offer(buf, (size_t)got, &offer) != 0) {
        snprintf(c->lan_status, sizeof(c->lan_status), "relay: bad LAN offer");
        return;
    }
    if (!offer.has_cert_hash) {
        snprintf(c->lan_status, sizeof(c->lan_status),
                 "relay: LAN offer from %s has no certificate hash", offer.addr);
        return;
    }

    char my_id[PIGEON_INSTANCE_ID_LEN + 1];
    uint8_t greeting[PIGEON_LAN_GREETING_MAX];
    size_t greeting_len = 0;
    if (pigeon_instance_id_from_public_key(c->identity.public_key, my_id, sizeof(my_id)) != 0 ||
        build_lan_verify(&offer, my_id, greeting, sizeof(greeting), &greeting_len) != 0) {
        snprintf(c->lan_status, sizeof(c->lan_status), "relay: cannot build the LAN verify");
        return;
    }

    pigeon_ngtcp2_transport *lan = (pigeon_ngtcp2_transport *)calloc(1, sizeof(*lan));
    if (!lan) {
        snprintf(c->lan_status, sizeof(c->lan_status), "relay: out of memory");
        return;
    }
    pigeon_ngtcp2_config cfg = {
        .host          = offer.host,
        .port          = offer.port,
        .timeout_ms    = a->lan_timeout_ms > 0 ? a->lan_timeout_ms : LAN_DEFAULT_TIMEOUT_MS,
        .role          = PIGEON_ROLE_LAN,
        .lan_cert_hash = offer.cert_hash,
        .greeting      = greeting,
        .greeting_len  = greeting_len,
    };
    if (pigeon_ngtcp2_transport_init(lan, &cfg) != 0) {
        snprintf(c->lan_status, sizeof(c->lan_status), "relay: LAN dial %s failed: %s",
                 offer.addr, lan->last_error[0] ? lan->last_error : "unknown");
        free(lan);
        return;
    }
    c->lan = lan;
    c->lan_primary = pigeon_ngtcp2_transport_primary_handle(lan);
    c->active = pigeon_ngtcp2_as_transport(lan);
    snprintf(c->lan_status, sizeof(c->lan_status), "lan %s", offer.addr);
}

int pigeon_connect(const pigeon_connect_args *a, pigeon_connection **out_conn)
{
    if (!out_conn) return -1;
    *out_conn = NULL;
    if (!a || !a->relay_host || !a->relay_port || !a->identity || !a->record) return -1;

    pigeon_connection *c = (pigeon_connection *)calloc(1, sizeof(*c));
    if (!c) return -1;
    c->identity = *a->identity;
    snprintf(c->lan_status, sizeof(c->lan_status), "relay: LAN upgrade off");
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
    sw_init(c);

    c->relay_primary = pigeon_ngtcp2_transport_primary_handle(c->transport);
    pigeon_noise_static_key key;
    pigeon_noise_static_key_from_keypair(&key, &c->identity);
    pigeon_session_handshake_args ha = {
        .identity = &key,
        .record = a->record,
        .route = a->route,
        .challenge = pigeon_ngtcp2_transport_admit_challenge(c->transport), // section 5.5
        .transport = &c->sw,
        .primary = c->relay_primary,
        .datagrams = a->datagrams,
        .datagram_count = a->datagram_count,
    };
    int rv = c->relay_primary ? pigeon_session_connect(&ha, &c->session) : -1;
    if (rv != PIGEON_OK) {
        pigeon_ngtcp2_transport_close(c->transport);
        free(c->transport);
        sodium_memzero(c, sizeof(*c));
        free(c);
        return rv;
    }
    if (a->lan_wait_ms > 0) try_lan_upgrade(c, a);
    *out_conn = c;
    return 0;
}

pigeon_session *pigeon_connect_session(pigeon_connection *c)
{
    if (!c) return NULL;
    return c->session;
}

bool pigeon_connect_using_lan(const pigeon_connection *c)
{
    return c && c->lan != NULL;
}

const char *pigeon_connect_lan_status(const pigeon_connection *c)
{
    return c ? c->lan_status : "relay: no connection";
}

pigeon_ngtcp2_transport *pigeon_connect_transport(pigeon_connection *c)
{
    if (!c) return NULL;
    return c->lan ? c->lan : c->transport;
}

void pigeon_connect_close(pigeon_connection *c)
{
    if (!c) return;
    pigeon_session_free(c->session);
    c->session = NULL;
    if (c->lan) {
        pigeon_ngtcp2_transport_close(c->lan);
        free(c->lan);
        c->lan = NULL;
    }
    if (c->transport) {
        pigeon_ngtcp2_transport_close(c->transport);
        free(c->transport);
        c->transport = NULL;
    }
    sodium_memzero(c, sizeof(*c));
    free(c);
}
