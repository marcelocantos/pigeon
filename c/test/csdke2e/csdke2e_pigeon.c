// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build csdke2e
//
// Wraps the C library's ngtcp2-only pieces into the cgo build of
// package csdke2e:
//
//   * c/src/ngtcp2_transport.c — QUIC transport backed by vendored
//                                ngtcp2 + OpenSSL (linked via
//                                cgo LDFLAGS to the static .a libs).
//   * c/src/listener_ngtcp2.c  — pigeon_register / pigeon_connect
//                                fused wrappers that bind the ngtcp2
//                                transport to the high-level API.
//
// The amalgamated core (dist/pigeon.c) is NOT compiled here — the
// package transitively imports github.com/marcelocantos/pigeon which
// imports cwire, and cwire's cgo build already compiles dist/pigeon.c
// into the same test binary. Duplicating the compilation would emit
// duplicate symbols at link time. Both .c files included below
// reference pigeon_* symbols by linkage only; the actual definitions
// resolve via the cwire compilation unit in the same binary.
//
// Cgo build only — guarded by the same csdke2e build tag as the
// package's .go files so `go vet ./...` / `go build ./...` (which
// don't pass -tags csdke2e) skip it cleanly.

#ifdef CSDKE2E_BUILD

#include "ngtcp2_transport.c"
#include "listener_ngtcp2.c"

// --- Relay certificate trust (🎯T72.2) ---
//
// Every C dial in these tests verifies the relay's certificate against
// the package's shared test relay certificate (testRelayCert in Go),
// handed over once by csdke2e_set_ca_pem, rather than opting out.

const char *csdke2e_ca_pem = NULL;

void csdke2e_set_ca_pem(const char *pem)
{
    size_t n = strlen(pem) + 1;
    char *copy = malloc(n);
    if (!copy) return;
    memcpy(copy, pem, n);
    free((char *)csdke2e_ca_pem);
    csdke2e_ca_pem = copy;
}

static pigeon_tls_config csdke2e_tls(void)
{
    pigeon_tls_config tls = { .ca_pem = csdke2e_ca_pem };
    return tls;
}

// Dials one raw transport (REGISTER with a relay-assigned ID, or CONNECT
// to instance_id) with the given relay certificate checks, then closes
// it. Returns 0 if the dial completed (greeting and ack included), or -1
// with the transport's last_error in err.
int csdke2e_dial(const char *host, const char *port, int role, const char *instance_id,
                 const char *token, const char *ca_pem, int insecure,
                 char *err, size_t err_cap)
{
    pigeon_ngtcp2_transport *t = calloc(1, sizeof(*t));
    if (!t) return -1;
    pigeon_ngtcp2_config cfg = {
        .host = host, .port = port, .instance_id = instance_id,
        .role = (pigeon_role)role, .token = token, .timeout_ms = 5000,
        .tls = { .ca_pem = ca_pem, .insecure_skip_verify = insecure != 0 },
    };
    int rv = pigeon_ngtcp2_transport_init(t, &cfg);
    snprintf(err, err_cap, "%s", rv == 0 ? "" : t->last_error);
    if (rv == 0) pigeon_ngtcp2_transport_close(t);
    free(t);
    return rv;
}

// Dials one raw REGISTER or LISTEN transport on instance_id, answering
// the relay's ownership challenge with identity's key proof, against
// the trusted test relay certificate, then closes it. Returns 0 if the
// relay acked (greeting, proof and ack done), or -1 with last_error in
// err. 🎯T97.15's relay X test points it at a relay that forwards the
// primary stream to another relay.
int csdke2e_dial_proof(const char *host, const char *port, int role,
                       const char *instance_id, const pigeon_keypair *identity,
                       char *err, size_t err_cap)
{
    pigeon_ngtcp2_transport *t = calloc(1, sizeof(*t));
    if (!t) return -1;
    pigeon_ngtcp2_config cfg = {
        .host = host, .port = port, .instance_id = instance_id,
        .role = (pigeon_role)role, .identity = identity, .timeout_ms = 5000,
        .tls = csdke2e_tls(),
    };
    int rv = pigeon_ngtcp2_transport_init(t, &cfg);
    snprintf(err, err_cap, "%s", rv == 0 ? "" : t->last_error);
    if (rv == 0) pigeon_ngtcp2_transport_close(t);
    free(t);
    return rv;
}

// --- v2 pairing over the native C stack (🎯T73.5) ---
//
// The C side of the C <-> Go cross-implementation pairing tests: the
// pairing core (dist/pigeon.c, compiled by cwire) driven over ngtcp2
// transports, exactly as a C application would pair. The Go side runs
// the pairing package over quic-go.

#include "pigeon/pairing.h"

#include <time.h>

#include <pthread.h>

typedef struct {
    pigeon_ngtcp2_transport ctrl; // register control: holds the relay-assigned P
    bool                    ctrl_up;
    pigeon_keypair          id;
    pigeon_pairing_token   *token;
    char                    token_text[PIGEON_PAIRING_TOKEN_TEXT_CAP];

    // Answers the relay's admit requests on ctrl (docs/protocol-v2.md
    // section 5.5) with pigeon_pairing_admit_check.
    pigeon_noise_static_key   admit_key;
    pigeon_pairing_admit_args admit;
    pthread_t                 admit_thread;
    bool                      admit_running;
} csdke2e_pair_responder;

static void *pair_admission_main(void *arg)
{
    csdke2e_pair_responder *r = arg;
    (void)pigeon_admission_serve(pigeon_ngtcp2_as_transport(&r->ctrl),
                                 pigeon_ngtcp2_transport_primary_handle(&r->ctrl),
                                 pigeon_pairing_admit_check, &r->admit);
    return NULL;
}

// Registers a relay-assigned instance and mints the token.
int csdke2e_pair_responder_new(const char *host, const char *port, const char *relay_url,
                               const pigeon_keypair *id, uint64_t expiry,
                               csdke2e_pair_responder **out)
{
    *out = NULL;
    csdke2e_pair_responder *r = calloc(1, sizeof(*r));
    if (!r) return PIGEON_ERR;
    r->id = *id;
    pigeon_ngtcp2_config cfg = {
        .host = host, .port = port, .instance_id = NULL,
        .role = PIGEON_ROLE_REGISTER,
        .tls = csdke2e_tls(),
    };
    if (pigeon_ngtcp2_transport_init(&r->ctrl, &cfg) != 0 || !r->ctrl.has_listen_capability) {
        free(r);
        return PIGEON_ERR;
    }
    r->ctrl_up = true;
    pigeon_pairing_token_args ta = {
        .responder_static_public = r->id.public_key,
        .relay_instance_id = r->ctrl.instance_id,
        .relay_url = relay_url,
        .expiry = expiry,
    };
    int rv = pigeon_pairing_token_new(&ta, &r->token);
    if (rv == PIGEON_OK) rv = pigeon_pairing_token_encode_text(r->token, r->token_text, sizeof(r->token_text));
    if (rv != PIGEON_OK) {
        pigeon_pairing_token_free(r->token);
        pigeon_ngtcp2_transport_close(&r->ctrl);
        free(r);
        return rv;
    }
    pigeon_noise_static_key_from_keypair(&r->admit_key, &r->id);
    r->admit = (pigeon_pairing_admit_args){.token = r->token, .identity = &r->admit_key};
    if (pthread_create(&r->admit_thread, NULL, pair_admission_main, r) != 0) {
        pigeon_pairing_token_free(r->token);
        pigeon_ngtcp2_transport_close(&r->ctrl);
        free(r);
        return PIGEON_ERR;
    }
    r->admit_running = true;
    *out = r;
    return PIGEON_OK;
}

const char *csdke2e_pair_responder_token(const csdke2e_pair_responder *r)
{
    return r->token_text;
}

// Runs one ceremony on a parked listen. The pointer and code buffer are
// the caller's.
static int pair_run(pigeon_pairing *p, int accept, pigeon_pairing_record *out, char *code)
{
    int rv = pigeon_pairing_handshake(p);
    if (rv == PIGEON_OK) rv = pigeon_pairing_code(p, code);
    if (rv == PIGEON_OK) rv = pigeon_pairing_finish(p, accept != 0, out);
    return rv;
}

int csdke2e_pair_responder_run(csdke2e_pair_responder *r, int accept,
                               pigeon_pairing_record *out, char *code)
{
    pigeon_ngtcp2_transport *listen = calloc(1, sizeof(*listen));
    if (!listen) return PIGEON_ERR;
    pigeon_ngtcp2_config cfg = {
        .host = r->ctrl.host, .port = r->ctrl.port,
        .instance_id = r->ctrl.instance_id,
        .role = PIGEON_ROLE_LISTEN,
        .tls = csdke2e_tls(),
        .listen_capability = r->ctrl.listen_capability,
    };
    if (pigeon_ngtcp2_transport_init(listen, &cfg) != 0) {
        free(listen);
        return PIGEON_ERR;
    }
    pigeon_stream_handle *primary = pigeon_ngtcp2_transport_primary_handle(listen);
    pigeon_noise_static_key key;
    pigeon_noise_static_key_from_keypair(&key, &r->id);
    pigeon_pairing_args a = {
        .token = r->token, .identity = &key,
        .transport = pigeon_ngtcp2_as_transport(listen), .primary = primary,
    };
    pigeon_pairing *p = NULL;
    int rv = primary ? pigeon_pairing_responder_new(&a, &p) : PIGEON_ERR;
    if (rv == PIGEON_OK) rv = pair_run(p, accept, out, code);
    pigeon_pairing_free(p);
    pigeon_ngtcp2_transport_close(listen);
    free(listen);
    return rv;
}

void csdke2e_pair_responder_free(csdke2e_pair_responder *r)
{
    if (!r) return;
    // Closing the control connection ends the admission thread's read.
    if (r->ctrl_up) pigeon_ngtcp2_transport_close(&r->ctrl);
    if (r->admit_running) pthread_join(r->admit_thread, NULL);
    pigeon_pairing_token_free(r->token);
    pigeon_secure_zero(r, sizeof(*r));
    free(r);
}

int csdke2e_pair_initiate(const char *host, const char *port, const char *token_text,
                          const pigeon_keypair *id, int accept,
                          pigeon_pairing_record *out, char *code)
{
    pigeon_pairing_token *token = NULL;
    int rv = pigeon_pairing_token_decode_text(token_text, strlen(token_text), &token);
    if (rv != PIGEON_OK) return rv;
    if (pigeon_pairing_token_expired(token, (uint64_t)time(NULL))) {
        pigeon_pairing_token_free(token);
        return PIGEON_ERR_TOKEN_EXPIRED; // before any network I/O
    }
    pigeon_ngtcp2_transport *conn = calloc(1, sizeof(*conn));
    if (!conn) {
        pigeon_pairing_token_free(token);
        return PIGEON_ERR;
    }
    pigeon_ngtcp2_config cfg = {
        .host = host, .port = port,
        .instance_id = pigeon_pairing_token_relay_instance_id(token),
        .role = PIGEON_ROLE_CONNECT,
        .tls = csdke2e_tls(),
    };
    if (pigeon_ngtcp2_transport_init(conn, &cfg) != 0) {
        free(conn);
        pigeon_pairing_token_free(token);
        return PIGEON_ERR;
    }
    pigeon_stream_handle *primary = pigeon_ngtcp2_transport_primary_handle(conn);
    pigeon_noise_static_key key;
    pigeon_noise_static_key_from_keypair(&key, id);
    pigeon_pairing_args a = {
        .token = token, .identity = &key,
        .transport = pigeon_ngtcp2_as_transport(conn), .primary = primary,
        .challenge = pigeon_ngtcp2_transport_admit_challenge(conn), // section 5.5
    };
    pigeon_pairing *p = NULL;
    rv = primary ? pigeon_pairing_initiator_new(&a, &p) : PIGEON_ERR;
    if (rv == PIGEON_OK) rv = pair_run(p, accept, out, code);
    pigeon_pairing_free(p);
    pigeon_pairing_token_free(token); // a bearer secret: never kept after the ceremony
    pigeon_ngtcp2_transport_close(conn);
    free(conn);
    return rv;
}

// --- A client that goes silent after message 1 (🎯T73.12) ---
//
// Dials connect:<record's peer> over ngtcp2 and sends session-handshake
// message 1, then nothing: the backend's handshake deadline must end
// its accept. Returns the open transport (csdke2e_silent_close tears it
// down) or NULL.
pigeon_ngtcp2_transport *csdke2e_connect_silent(const char *host, const char *port,
                                                const pigeon_keypair *id,
                                                const pigeon_pairing_record *rec)
{
    pigeon_ngtcp2_transport *t = calloc(1, sizeof(*t));
    if (!t) return NULL;
    pigeon_ngtcp2_config cfg = {
        .host = host, .port = port,
        .instance_id = rec->peer_instance_id,
        .role = PIGEON_ROLE_CONNECT,
        .tls = csdke2e_tls(),
    };
    if (pigeon_ngtcp2_transport_init(t, &cfg) != 0) {
        free(t);
        return NULL;
    }
    pigeon_noise_static_key key;
    pigeon_noise_static_key_from_keypair(&key, id);
    pigeon_session_handshake_args a = {
        .identity = &key,
        .record = rec,
        .challenge = pigeon_ngtcp2_transport_admit_challenge(t), // section 5.5
        .transport = pigeon_ngtcp2_as_transport(t),
        .primary = pigeon_ngtcp2_transport_primary_handle(t),
    };
    pigeon_session_handshake *hs = NULL;
    int rv = a.primary ? pigeon_session_handshake_initiator_new(&a, &hs) : PIGEON_ERR;
    if (rv == PIGEON_OK) rv = pigeon_session_handshake_write_message1(hs);
    pigeon_session_handshake_free(hs); // does not touch the transport
    if (rv != PIGEON_OK) {
        pigeon_ngtcp2_transport_close(t);
        free(t);
        return NULL;
    }
    return t;
}

void csdke2e_silent_close(pigeon_ngtcp2_transport *t)
{
    if (!t) return;
    pigeon_ngtcp2_transport_close(t);
    free(t);
}

// --- A silent peer (🎯T97.13) ---
//
// A REGISTER transport on a relay connection that the test then silences
// (the Go side's UDP proxy drops every packet). idle_ms is the QUIC idle
// timeout the transport advertises (0 = the default, 60 s).
pigeon_ngtcp2_transport *csdke2e_idle_open(const char *host, const char *port, unsigned idle_ms)
{
    pigeon_ngtcp2_transport *t = calloc(1, sizeof(*t));
    if (!t) return NULL;
    pigeon_ngtcp2_config cfg = {
        .host = host, .port = port, .instance_id = NULL,
        .role = PIGEON_ROLE_REGISTER, .tls = csdke2e_tls(), .timeout_ms = 5000,
        .idle_timeout_ms = idle_ms,
    };
    if (pigeon_ngtcp2_transport_init(t, &cfg) != 0) {
        free(t);
        return NULL;
    }
    return t;
}

// The max_idle_timeout the connection advertised, in ms.
unsigned csdke2e_idle_advertised_ms(pigeon_ngtcp2_transport *t)
{
    const ngtcp2_transport_params *p = ngtcp2_conn_get_local_transport_params(conn_of(t));
    return (unsigned)(p->max_idle_timeout / NGTCP2_MILLISECONDS);
}

// One blocking read of the primary stream, bounded by limit_ms so that a
// transport with no idle timeout cannot hang the test. Returns the
// transport's result (-1: the connection ended; PIGEON_TRANSPORT_TIMEOUT:
// only the bound ended the read) and the time it took.
int csdke2e_idle_read(pigeon_ngtcp2_transport *t, unsigned limit_ms, unsigned *elapsed_ms)
{
    pigeon_transport *vt = pigeon_ngtcp2_as_transport(t);
    uint8_t buf[256];
    size_t n = 0;
    uint64_t t0 = now_ns();
    vt->set_read_deadline(vt->userdata, limit_ms, 0);
    int rv = vt->recv_on_stream(vt->userdata, pigeon_ngtcp2_transport_primary_handle(t),
                                buf, sizeof(buf), &n);
    *elapsed_ms = (unsigned)((now_ns() - t0) / NS_PER_MS);
    return rv;
}

// --- Driving an idle side's connection ---
//
// The C SDK has no I/O thread: a connection makes progress (acks,
// retransmissions, flow-control credit) only while a call is inside
// it. A pigeon_stream_send returns once its bytes are handed to QUIC,
// not once the peer has them, so a test side that sends its last bytes
// and then waits on a Go channel would never resend a lost packet, as
// an application's event loop would. Every session here (listener- or
// connection-owned) runs over an ngtcp2 transport.

#include "record_internal.h"
#include "session_internal.h"

static pigeon_ngtcp2_transport *csdke2e_session_transport(pigeon_session *s)
{
    return (pigeon_ngtcp2_transport *)s->transport.userdata;
}

// Services s's connection for up to ms milliseconds. Returns 0, or -1
// once the connection is closed or broken.
int csdke2e_session_drive(pigeon_session *s, int ms)
{
    pigeon_ngtcp2_transport *t = csdke2e_session_transport(s);
    if (io_enter(t) != 0) return -1;
    uint64_t until = now_ns() + (uint64_t)ms * NS_PER_MS;
    int rv = 0;
    while (rv == 0 && now_ns() < until) {
        if (pump(t, until) != 0) rv = -1;
    }
    io_leave(t);
    return rv;
}

// Bounds every later blocking read on s's transport (stream recv,
// accept, datagram recv) by ms milliseconds; 0 clears the bound.
// Returns 0, or -1 if the transport has no read deadline (🎯T97.4: the
// tamper harness bounds every wait).
int csdke2e_session_set_deadline(pigeon_session *s, int ms)
{
    if (!s->transport.set_read_deadline) return -1;
    return s->transport.set_read_deadline(s->transport.userdata, (uint32_t)ms, 0);
}

// 🎯T99: s's transport's own account of the datagrams that reached it: how
// many arrived, how many it still queues, and how many it dropped because
// its queue (PIGEON_NGTCP2_DGRAM_QUEUE, every channel together) was full
// when another arrived. Only the last excuses a datagram the application
// did not get: it is counted where the drop happens, so a datagram lost
// anywhere else (in the session, or to the early-datagram discard of
// section 7) is in no count and stays a shortfall.
void csdke2e_session_dgram_counts(pigeon_session *s, uint64_t *arrived, uint64_t *queued,
                                  uint64_t *overflowed)
{
    pigeon_ngtcp2_transport *t = csdke2e_session_transport(s);
    pthread_mutex_lock(&t->io_mu);
    *arrived = t->dgram_arrivals;
    *queued = (uint64_t)t->dgram_count;
    *overflowed = t->dgram_overflows;
    pthread_mutex_unlock(&t->io_mu);
}

// 1 while s's connection is up: an accept that found no stream is then
// worth retrying (ACCEPT_IDLE_MS), unlike one that failed with it.
int csdke2e_session_alive(pigeon_session *s)
{
    pigeon_ngtcp2_transport *t = csdke2e_session_transport(s);
    pthread_mutex_lock(&t->io_mu);
    int alive = t->conn && !t->closed && !t->broken;
    pthread_mutex_unlock(&t->io_mu);
    return alive;
}

#endif
