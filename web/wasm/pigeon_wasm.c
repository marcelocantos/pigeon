// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// The web SDK's entry points into the C core (🎯T73.9).
//
// This file is compiled together with the amalgamation (dist/pigeon.c,
// included below as one translation unit) and libsodium into
// web/src/wasm/pigeon_core.wasm. It adds no handshake, KDF or AEAD code:
// every protocol step runs in the core's own functions (pairing.c,
// session_handshake.c, session.c, record.c, noise.c).
//
// The core's network boundary is the blocking pigeon_transport vtable.
// WebTransport is asynchronous, so the core never touches the network
// here. Instead each connection gets an in-memory transport (pw_conn):
//
//   * every send, open, FIN or reset the core makes is appended to an
//     outbox that TypeScript drains and writes to WebTransport;
//   * TypeScript reads whole frames (and stream ends, and datagrams)
//     from WebTransport, pushes them into per-stream inboxes, and only
//     then calls the core step that consumes them.
//
// So a core "blocking" read always finds its frame already queued and
// returns at once. A read that finds nothing is a driver bug: it fails
// (the core sees a transport error) and is counted in pw_conn_starved.
//
// Keys never leave WASM memory. TypeScript holds opaque pointers to the
// identity, token, ceremony, handshake, session and stream objects; the
// identity and the pairing record cross the boundary only as opaque
// blobs this file produces and consumes.

#include "pigeon.c"

#include <emscripten/emscripten.h>

#define PW_EXPORT EMSCRIPTEN_KEEPALIVE

// --- Opaque blobs -----------------------------------------------------

// Identity blob: "PGI" || version 0x02 || X25519 private key. Its
// public key and instance ID are derived on load.
static const uint8_t k_identity_magic[3] = {'P', 'G', 'I'};
#define PW_IDENTITY_VERSION 0x02
#define PW_IDENTITY_BLOB_LEN (3 + 1 + 32)

typedef struct {
    pigeon_keypair          kp;
    pigeon_noise_static_key static_key; // DH through kp, inside WASM
    char                    instance_id[PIGEON_INSTANCE_ID_LEN + 1];
} pw_identity;

static pw_identity *identity_from_keypair(pigeon_keypair *kp)
{
    pw_identity *id = (pw_identity *)calloc(1, sizeof(*id));
    if (!id) return NULL;
    id->kp = *kp;
    pigeon_noise_static_key_from_keypair(&id->static_key, &id->kp);
    if (pigeon_instance_id_from_public_key(id->kp.public_key, id->instance_id,
                                           sizeof(id->instance_id)) != 0) {
        sodium_memzero(id, sizeof(*id));
        free(id);
        return NULL;
    }
    return id;
}

PW_EXPORT int pw_init(void)
{
    return sodium_init() < 0 ? PIGEON_ERR : PIGEON_OK;
}

PW_EXPORT pw_identity *pw_identity_generate(void)
{
    pigeon_keypair kp;
    if (pigeon_generate_keypair(&kp) != 0) return NULL;
    pw_identity *id = identity_from_keypair(&kp);
    sodium_memzero(&kp, sizeof(kp));
    return id;
}

PW_EXPORT pw_identity *pw_identity_load(const uint8_t *blob, size_t len)
{
    if (!blob || len != PW_IDENTITY_BLOB_LEN) return NULL;
    if (memcmp(blob, k_identity_magic, sizeof(k_identity_magic)) != 0) return NULL;
    if (blob[3] != PW_IDENTITY_VERSION) return NULL;
    pigeon_keypair kp;
    pw_identity *id = NULL;
    if (pigeon_keypair_from_private(&kp, blob + 4) == 0) id = identity_from_keypair(&kp);
    sodium_memzero(&kp, sizeof(kp));
    return id;
}

// Writes the blob into out; returns its length or PIGEON_ERR.
PW_EXPORT int pw_identity_export(const pw_identity *id, uint8_t *out, size_t cap)
{
    if (!id || !out || cap < PW_IDENTITY_BLOB_LEN) return PIGEON_ERR;
    memcpy(out, k_identity_magic, sizeof(k_identity_magic));
    out[3] = PW_IDENTITY_VERSION;
    memcpy(out + 4, id->kp.private_key, 32);
    return PW_IDENTITY_BLOB_LEN;
}

PW_EXPORT const uint8_t *pw_identity_public_key(const pw_identity *id)
{
    return id ? id->kp.public_key : NULL;
}

PW_EXPORT const char *pw_identity_instance_id(const pw_identity *id)
{
    return id ? id->instance_id : NULL;
}

PW_EXPORT void pw_identity_free(pw_identity *id)
{
    if (!id) return;
    sodium_memzero(id, sizeof(*id));
    free(id);
}

// --- In-memory transport ---------------------------------------------

typedef struct pw_frame {
    struct pw_frame *next;
    size_t           len;
    uint8_t          data[];
} pw_frame;

typedef enum {
    PW_END_NONE = 0,
    PW_END_FIN = 1,   // the peer's direction ended (STREAM FIN)
    PW_END_RESET = 2, // RESET_STREAM, or the carrier failed
    PW_END_OVERSIZE = 3, // the next frame's length prefix is over 1 MiB (section 4)
} pw_end;

// The transport's view of one stream. pigeon_stream_handle is opaque to
// the core, so this struct is the handle.
struct pigeon_stream_handle {
    struct pigeon_stream_handle *next; // conn's list of live handles
    struct pigeon_stream_handle *accept_next;
    uint32_t                     id;
    pw_frame                    *in_head;
    pw_frame                    *in_tail;
    size_t                       in_count;
    pw_end                       in_end;
    bool                         queued_for_accept;
};
typedef struct pigeon_stream_handle pw_handle;

// Outbox event kinds, read by TypeScript.
typedef enum {
    PW_OUT_NONE = 0,
    PW_OUT_OPEN = 1,  // the core opened stream id: create a bidi stream for it
    PW_OUT_FRAME = 2, // write one frame on stream id
    PW_OUT_FIN = 3,   // end the write side of stream id
    PW_OUT_RESET = 4, // reset stream id
    PW_OUT_DATAGRAM = 5,
} pw_out_kind;

typedef struct pw_out {
    struct pw_out *next;
    pw_out_kind    kind;
    uint32_t       id;
    size_t         len;
    uint8_t        data[];
} pw_out;

// A driver pushes at most one frame ahead of each consuming call; this
// bound only turns a runaway driver into an error.
#define PW_MAX_QUEUED_FRAMES 64
#define PW_MAX_QUEUED_DATAGRAMS 64
#define PW_PRIMARY_ID 1

typedef struct {
    pigeon_transport vt;
    pw_handle       *handles;
    pw_handle       *accept_head;
    pw_handle       *accept_tail;
    pw_frame        *dg_head;
    pw_frame        *dg_tail;
    size_t           dg_count;
    pw_out          *out_head;
    pw_out          *out_tail;
    uint32_t         next_id;
    uint32_t         starved;
} pw_conn;

static pw_handle *conn_find(pw_conn *c, uint32_t id)
{
    for (pw_handle *h = c->handles; h; h = h->next) {
        if (h->id == id) return h;
    }
    return NULL;
}

static pw_handle *conn_new_handle(pw_conn *c)
{
    pw_handle *h = (pw_handle *)calloc(1, sizeof(*h));
    if (!h) return NULL;
    h->id = c->next_id++;
    h->next = c->handles;
    c->handles = h;
    return h;
}

static void frames_free(pw_frame *f)
{
    while (f) {
        pw_frame *n = f->next;
        sodium_memzero(f->data, f->len); // ciphertext, but cheap to wipe
        free(f);
        f = n;
    }
}

static int out_push(pw_conn *c, pw_out_kind kind, uint32_t id, const uint8_t *data, size_t len)
{
    pw_out *o = (pw_out *)malloc(sizeof(*o) + len);
    if (!o) return -1;
    o->next = NULL;
    o->kind = kind;
    o->id = id;
    o->len = len;
    if (len) memcpy(o->data, data, len);
    if (c->out_tail) c->out_tail->next = o; else c->out_head = o;
    c->out_tail = o;
    return 0;
}

static int t_open_stream(void *ud, pigeon_stream_handle **out)
{
    pw_conn *c = (pw_conn *)ud;
    pw_handle *h = conn_new_handle(c);
    if (!h) return -1;
    if (out_push(c, PW_OUT_OPEN, h->id, NULL, 0) != 0) return -1;
    *out = h;
    return 0;
}

static int t_accept_stream(void *ud, pigeon_stream_handle **out)
{
    pw_conn *c = (pw_conn *)ud;
    pw_handle *h = c->accept_head;
    if (!h) return -1; // nothing ready: the core reports PIGEON_ERR, no abort
    c->accept_head = h->accept_next;
    if (!c->accept_head) c->accept_tail = NULL;
    h->accept_next = NULL;
    h->queued_for_accept = false;
    *out = h;
    return 0;
}

static int t_send_on_stream(void *ud, pigeon_stream_handle *h, const uint8_t *data, size_t len)
{
    pw_conn *c = (pw_conn *)ud;
    if (!h || len > PIGEON_MAX_MSG) return -1;
    return out_push(c, PW_OUT_FRAME, h->id, data, len);
}

static int t_recv_on_stream(void *ud, pigeon_stream_handle *h, uint8_t *buf, size_t buf_len,
                            size_t *out_len)
{
    pw_conn *c = (pw_conn *)ud;
    if (!h) return -1;
    pw_frame *f = h->in_head;
    if (!f) {
        if (h->in_end == PW_END_FIN) return PIGEON_TRANSPORT_STREAM_END;
        // The core aborts the session on this (section 14), whatever
        // stream carries it; a reset affects only that stream.
        if (h->in_end == PW_END_OVERSIZE) return PIGEON_TRANSPORT_FRAME_TOO_LARGE;
        if (h->in_end == PW_END_NONE) c->starved++;
        return -1;
    }
    if (f->len > buf_len) return -1;
    h->in_head = f->next;
    if (!h->in_head) h->in_tail = NULL;
    h->in_count--;
    if (f->len) memcpy(buf, f->data, f->len);
    *out_len = f->len;
    f->next = NULL;
    frames_free(f);
    return 0;
}

static int t_close_stream(void *ud, pigeon_stream_handle *h)
{
    return h ? out_push((pw_conn *)ud, PW_OUT_FIN, h->id, NULL, 0) : -1;
}

static int t_reset_stream(void *ud, pigeon_stream_handle *h)
{
    return h ? out_push((pw_conn *)ud, PW_OUT_RESET, h->id, NULL, 0) : -1;
}

static int t_send_datagram(void *ud, const uint8_t *data, size_t len)
{
    return out_push((pw_conn *)ud, PW_OUT_DATAGRAM, 0, data, len);
}

static int t_recv_datagram(void *ud, uint8_t *buf, size_t buf_len, size_t *out_len)
{
    pw_conn *c = (pw_conn *)ud;
    pw_frame *f = c->dg_head;
    if (!f) return -1; // the datagram just pushed was dropped by the core
    c->dg_head = f->next;
    if (!c->dg_head) c->dg_tail = NULL;
    c->dg_count--;
    int rv = -1;
    if (f->len <= buf_len) {
        if (f->len) memcpy(buf, f->data, f->len);
        *out_len = f->len;
        rv = 0;
    }
    f->next = NULL;
    frames_free(f);
    return rv;
}

// Drops every datagram queued so far (section 7). The core calls it
// through the vtable on a responder when the confirm record verifies. The
// web SDK only ever initiates, so the core never calls it here; it is
// implemented so that a responder driver on this transport is correct.
static void t_discard_datagrams(void *ud)
{
    pw_conn *c = (pw_conn *)ud;
    frames_free(c->dg_head);
    c->dg_head = c->dg_tail = NULL;
    c->dg_count = 0;
}

PW_EXPORT pw_conn *pw_conn_new(void)
{
    pw_conn *c = (pw_conn *)calloc(1, sizeof(*c));
    if (!c) return NULL;
    c->next_id = PW_PRIMARY_ID;
    if (!conn_new_handle(c)) { // the primary stream
        free(c);
        return NULL;
    }
    c->vt.userdata = c;
    c->vt.open_stream = t_open_stream;
    c->vt.accept_stream = t_accept_stream;
    c->vt.send_on_stream = t_send_on_stream;
    c->vt.recv_on_stream = t_recv_on_stream;
    c->vt.close_stream = t_close_stream;
    c->vt.reset_stream = t_reset_stream;
    c->vt.send_datagram = t_send_datagram;
    c->vt.recv_datagram = t_recv_datagram;
    c->vt.discard_datagrams = t_discard_datagrams;
    return c;
}

PW_EXPORT uint32_t pw_conn_primary_id(void) { return PW_PRIMARY_ID; }

// A stream the peer opened: returns its id (0 on failure). Push its
// first frame, then pw_conn_queue_accept, then pw_session_accept.
PW_EXPORT uint32_t pw_conn_incoming(pw_conn *c)
{
    if (!c) return 0;
    pw_handle *h = conn_new_handle(c);
    return h ? h->id : 0;
}

PW_EXPORT int pw_conn_push_frame(pw_conn *c, uint32_t id, const uint8_t *data, size_t len)
{
    if (!c || len > PIGEON_MAX_MSG || (len && !data)) return PIGEON_ERR;
    pw_handle *h = conn_find(c, id);
    if (!h || h->in_end != PW_END_NONE || h->in_count >= PW_MAX_QUEUED_FRAMES) return PIGEON_ERR;
    pw_frame *f = (pw_frame *)malloc(sizeof(*f) + len);
    if (!f) return PIGEON_ERR;
    f->next = NULL;
    f->len = len;
    if (len) memcpy(f->data, data, len);
    if (h->in_tail) h->in_tail->next = f; else h->in_head = f;
    h->in_tail = f;
    h->in_count++;
    return PIGEON_OK;
}

// The peer's direction of stream id ended: reset = 0 for a FIN at a
// frame boundary or in the middle of a frame (both are a truncation
// unless a close record came first), 1 for RESET_STREAM or a failed
// carrier.
PW_EXPORT int pw_conn_push_end(pw_conn *c, uint32_t id, int reset)
{
    if (!c) return PIGEON_ERR;
    pw_handle *h = conn_find(c, id);
    if (!h) return PIGEON_ERR;
    if (h->in_end == PW_END_NONE) h->in_end = reset ? PW_END_RESET : PW_END_FIN;
    return PIGEON_OK;
}

// The next frame on stream id has a length prefix over 1 MiB (section 4):
// once the frames pushed before it are read, the core's read reports
// PIGEON_TRANSPORT_FRAME_TOO_LARGE and aborts the session.
PW_EXPORT int pw_conn_push_oversize(pw_conn *c, uint32_t id)
{
    if (!c) return PIGEON_ERR;
    pw_handle *h = conn_find(c, id);
    if (!h) return PIGEON_ERR;
    if (h->in_end == PW_END_NONE) h->in_end = PW_END_OVERSIZE;
    return PIGEON_OK;
}

PW_EXPORT int pw_conn_queue_accept(pw_conn *c, uint32_t id)
{
    if (!c) return PIGEON_ERR;
    pw_handle *h = conn_find(c, id);
    if (!h || h->queued_for_accept || id == PW_PRIMARY_ID) return PIGEON_ERR;
    h->queued_for_accept = true;
    if (c->accept_tail) c->accept_tail->accept_next = h; else c->accept_head = h;
    c->accept_tail = h;
    return PIGEON_OK;
}

PW_EXPORT int pw_conn_push_datagram(pw_conn *c, const uint8_t *data, size_t len)
{
    if (!c || len > PIGEON_MAX_MSG || (len && !data)) return PIGEON_ERR;
    if (c->dg_count >= PW_MAX_QUEUED_DATAGRAMS) return PIGEON_ERR;
    pw_frame *f = (pw_frame *)malloc(sizeof(*f) + len);
    if (!f) return PIGEON_ERR;
    f->next = NULL;
    f->len = len;
    if (len) memcpy(f->data, data, len);
    if (c->dg_tail) c->dg_tail->next = f; else c->dg_head = f;
    c->dg_tail = f;
    c->dg_count++;
    return PIGEON_OK;
}

// For a responder driver and the tests: the transport's own
// discard_datagrams, and how many datagrams are queued.
PW_EXPORT void pw_conn_discard_datagrams(pw_conn *c)
{
    if (c) c->vt.discard_datagrams(c);
}

PW_EXPORT uint32_t pw_conn_datagrams_queued(const pw_conn *c) { return c ? (uint32_t)c->dg_count : 0; }

// The outbox, oldest event first. kind 0 = empty.
PW_EXPORT int pw_conn_out_kind(const pw_conn *c) { return c && c->out_head ? (int)c->out_head->kind : PW_OUT_NONE; }
PW_EXPORT uint32_t pw_conn_out_id(const pw_conn *c) { return c && c->out_head ? c->out_head->id : 0; }
PW_EXPORT const uint8_t *pw_conn_out_data(const pw_conn *c) { return c && c->out_head ? c->out_head->data : NULL; }
PW_EXPORT size_t pw_conn_out_len(const pw_conn *c) { return c && c->out_head ? c->out_head->len : 0; }

PW_EXPORT void pw_conn_out_pop(pw_conn *c)
{
    if (!c || !c->out_head) return;
    pw_out *o = c->out_head;
    c->out_head = o->next;
    if (!c->out_head) c->out_tail = NULL;
    free(o);
}

// Reads that found no frame since the last call (a driver bug).
PW_EXPORT uint32_t pw_conn_starved(pw_conn *c)
{
    if (!c) return 0;
    uint32_t n = c->starved;
    c->starved = 0;
    return n;
}

// Forgets stream id once its pigeon_stream is freed (or it was never
// accepted). The primary stream lives as long as the connection.
PW_EXPORT void pw_conn_release(pw_conn *c, uint32_t id)
{
    if (!c || id == PW_PRIMARY_ID) return;
    pw_handle **pp = &c->handles;
    while (*pp && (*pp)->id != id) pp = &(*pp)->next;
    pw_handle *h = *pp;
    if (!h) return;
    if (h->queued_for_accept) {
        pw_handle **ap = &c->accept_head;
        pw_handle *prev = NULL;
        while (*ap && *ap != h) { prev = *ap; ap = &(*ap)->accept_next; }
        if (*ap) {
            *ap = h->accept_next;
            if (c->accept_tail == h) c->accept_tail = prev;
        }
    }
    *pp = h->next;
    frames_free(h->in_head);
    free(h);
}

PW_EXPORT void pw_conn_free(pw_conn *c)
{
    if (!c) return;
    while (c->handles) {
        pw_handle *h = c->handles;
        c->handles = h->next;
        frames_free(h->in_head);
        free(h);
    }
    frames_free(c->dg_head);
    while (c->out_head) pw_conn_out_pop(c);
    free(c);
}

static pw_handle *conn_primary(pw_conn *c) { return conn_find(c, PW_PRIMARY_ID); }

// The length of the next queued frame on stream id, or -1.
static long conn_peek_len(pw_handle *h)
{
    return h && h->in_head ? (long)h->in_head->len : -1;
}

// --- Pairing token (section 8.2) ---------------------------------------

PW_EXPORT pigeon_pairing_token *pw_token_decode(const char *text, size_t len, int *err)
{
    pigeon_pairing_token *t = NULL;
    int rv = pigeon_pairing_token_decode_text(text, len, &t);
    if (err) *err = rv;
    return rv == PIGEON_OK ? t : NULL;
}

PW_EXPORT int pw_token_expired(const pigeon_pairing_token *t, double now_seconds)
{
    if (!t || now_seconds < 0) return 1;
    return pigeon_pairing_token_expired(t, (uint64_t)now_seconds) ? 1 : 0;
}

// --- Pairing ceremony, initiator (section 8) ------------------------------

// challenge is the relay's admission challenge (PIGEON_ADMIT_CHALLENGE_LEN
// bytes, docs/protocol-v2.md section 5.5), message 1's payload.
PW_EXPORT pigeon_pairing *pw_pair_new(pw_conn *c, pw_identity *id, pigeon_pairing_token *t,
                                      const uint8_t *challenge, int *err)
{
    if (!c || !id || !t || !challenge) {
        if (err) *err = PIGEON_ERR;
        return NULL;
    }
    pigeon_pairing_args args = {
        .token = t,
        .identity = &id->static_key,
        .transport = &c->vt,
        .primary = conn_primary(c),
        .challenge = challenge,
    };
    pigeon_pairing *p = NULL;
    int rv = pigeon_pairing_initiator_new(&args, &p);
    if (err) *err = rv;
    return rv == PIGEON_OK ? p : NULL;
}

// Writes the 6-digit code (NUL-terminated) into out[7].
PW_EXPORT int pw_pair_code(const pigeon_pairing *p, char *out)
{
    return pigeon_pairing_code(p, out);
}

// The stored record (section 9) as a blob; returns its length or an
// error. Wipes the decoded struct.
PW_EXPORT int pw_pair_record(const pigeon_pairing *p, uint8_t *out, size_t cap)
{
    pigeon_pairing_record r;
    int rv = pigeon_pairing_get_record(p, &r);
    if (rv == PIGEON_OK) {
        size_t n = 0;
        rv = pigeon_pairing_record_encode(&r, out, cap, &n);
        if (rv == PIGEON_OK) rv = (int)n;
    }
    pigeon_pairing_record_wipe(&r);
    return rv;
}

// The non-secret fields of a stored record, for dialling: the peer
// instance ID (out_id, PIGEON_INSTANCE_ID_LEN + 1) and the relay URL
// (out_url, PIGEON_PAIRING_RELAY_URL_MAX + 1). Checks the record against
// the identity.
PW_EXPORT int pw_record_info(const pw_identity *id, const uint8_t *blob, size_t len,
                             char *out_id, char *out_url)
{
    if (!id || !blob || !out_id || !out_url) return PIGEON_ERR;
    pigeon_pairing_record r;
    int rv = pigeon_pairing_record_decode(blob, len, id->kp.public_key, &r);
    if (rv == PIGEON_OK) {
        memcpy(out_id, r.peer_instance_id, sizeof(r.peer_instance_id));
        memcpy(out_url, r.relay_url, sizeof(r.relay_url));
        rv = r.role;
    }
    pigeon_pairing_record_wipe(&r);
    return rv;
}

// --- Session handshake, initiator (section 10) -------------------------

typedef struct {
    pigeon_session_handshake *hs;
} pw_connect;

// Datagram channel declarations, packed by TypeScript as repeated
// u8 name_len || name || LE64 channel_id.
static int parse_datagram_defs(const uint8_t *in, size_t len, pigeon_dgchannel_def *defs,
                               size_t *count)
{
    size_t off = 0;
    size_t n = 0;
    while (off < len) {
        if (n == PIGEON_MAX_DATAGRAM_CHANNELS) return PIGEON_ERR;
        size_t name_len = in[off++];
        if (name_len == 0 || name_len >= PIGEON_MAX_NAME_LEN || len - off < name_len + 8) {
            return PIGEON_ERR;
        }
        memset(&defs[n], 0, sizeof(defs[n]));
        memcpy(defs[n].name, in + off, name_len);
        if (memchr(defs[n].name, 0, name_len)) return PIGEON_ERR;
        off += name_len;
        defs[n].channel_id = pigeon_record_get_le64(in + off);
        off += 8;
        n++;
    }
    *count = n;
    return PIGEON_OK;
}

// challenge is the relay's admission challenge (PIGEON_ADMIT_CHALLENGE_LEN
// bytes, docs/protocol-v2.md section 5.5), which message 1 carries first.
PW_EXPORT pw_connect *pw_connect_new(pw_conn *c, pw_identity *id,
                                     const uint8_t *record, size_t record_len,
                                     const char *route, const uint8_t *challenge,
                                     const uint8_t *dg_defs, size_t dg_defs_len,
                                     int *err)
{
    int rv = PIGEON_ERR;
    pw_connect *pc = NULL;
    pigeon_pairing_record r;
    memset(&r, 0, sizeof(r));
    pigeon_dgchannel_def defs[PIGEON_MAX_DATAGRAM_CHANNELS];
    size_t def_count = 0;
    if (!c || !id || !record) goto done;
    rv = pigeon_pairing_record_decode(record, record_len, id->kp.public_key, &r);
    if (rv != PIGEON_OK) goto done;
    rv = PIGEON_ERR;
    if (dg_defs_len && parse_datagram_defs(dg_defs, dg_defs_len, defs, &def_count) != PIGEON_OK) {
        goto done;
    }
    pc = (pw_connect *)calloc(1, sizeof(*pc));
    if (!pc) goto done;
    pigeon_session_handshake_args args = {
        .identity = &id->static_key,
        .record = &r,
        .route = route,
        .challenge = challenge,
        .transport = &c->vt,
        .primary = conn_primary(c),
        .datagrams = def_count ? defs : NULL,
        .datagram_count = def_count,
    };
    rv = pigeon_session_handshake_initiator_new(&args, &pc->hs);
    if (rv != PIGEON_OK) {
        free(pc);
        pc = NULL;
    }
done:
    pigeon_pairing_record_wipe(&r);
    if (err) *err = rv;
    return pc;
}

PW_EXPORT int pw_connect_write_message1(pw_connect *pc)
{
    return pc ? pigeon_session_handshake_write_message1(pc->hs) : PIGEON_ERR;
}

// Reads message 2 (already pushed) and sends the confirm record.
PW_EXPORT pigeon_session *pw_connect_read_message2(pw_connect *pc, int *err)
{
    pigeon_session *s = NULL;
    int rv = pc ? pigeon_session_handshake_read_message2(pc->hs, &s) : PIGEON_ERR;
    if (err) *err = rv;
    return rv == PIGEON_OK ? s : NULL;
}

PW_EXPORT void pw_connect_free(pw_connect *pc)
{
    if (!pc) return;
    pigeon_session_handshake_free(pc->hs);
    free(pc);
}

// --- Session (sections 11-13) -----------------------------------------

PW_EXPORT pigeon_stream *pw_session_open(pigeon_session *s, const char *name, int *err)
{
    pigeon_stream *st = NULL;
    int rv = pigeon_session_open_stream(s, name, &st);
    if (err) *err = rv;
    return rv == PIGEON_OK ? st : NULL;
}

// Accepts the stream queued with pw_conn_queue_accept. PIGEON_ERR with
// no stream means the core discarded it (a library name it resets).
PW_EXPORT pigeon_stream *pw_session_accept(pigeon_session *s, int *err)
{
    pigeon_stream *st = NULL;
    int rv = pigeon_session_accept_next_stream(s, &st);
    if (err) *err = rv;
    return rv == PIGEON_OK ? st : NULL;
}

PW_EXPORT uint32_t pw_stream_id(const pigeon_stream *st)
{
    const pw_handle *h = st ? pigeon_stream_transport_handle(st) : NULL;
    return h ? h->id : 0;
}

// Opens the next queued record. With a frame queued: returns the
// plaintext length and sets *out to a malloc'd buffer (the caller wipes
// and frees it), or PIGEON_ERR_EOF after a close record, or an aborting
// error. With only the stream's end queued: PIGEON_ERR_TRUNCATED,
// PIGEON_ERR_RESET or PIGEON_ERR_EOF.
PW_EXPORT int pw_stream_recv(pigeon_stream *st, uint8_t **out)
{
    if (!st || !out) return PIGEON_ERR;
    *out = NULL;
    long frame_len = conn_peek_len((pw_handle *)pigeon_stream_transport_handle(st));
    size_t cap = frame_len > (long)PIGEON_RECORD_OVERHEAD
                     ? (size_t)frame_len - PIGEON_RECORD_OVERHEAD : 0;
    uint8_t *buf = (uint8_t *)malloc(cap ? cap : 1);
    if (!buf) return PIGEON_ERR;
    int rv = pigeon_stream_recv(st, buf, cap);
    if (rv < 0) {
        sodium_memzero(buf, cap);
        free(buf);
        return rv;
    }
    *out = buf;
    return rv;
}

PW_EXPORT int pw_datagram_send(pigeon_session *s, const char *name, const uint8_t *data, size_t len)
{
    pigeon_datagram d;
    if (pigeon_session_get_datagram(s, name, &d) != PIGEON_OK) return PIGEON_ERR;
    return pigeon_datagram_send(&d, data, len);
}

// Opens the datagram pushed with pw_conn_push_datagram. Returns the chunk
// length with *out a malloc'd buffer and meta = {channel id low 32, high
// 32, msg_id, index | total << 16}; or PIGEON_ERR when the core dropped
// it (window, tag, plaintext or channel), or an error.
PW_EXPORT int pw_datagram_recv(pigeon_session *s, uint8_t **out, uint32_t *meta)
{
    if (!s || !out || !meta) return PIGEON_ERR;
    *out = NULL;
    // A datagram's chunk is never longer than the datagram itself.
    size_t cap = PIGEON_MAX_MSG;
    uint8_t *buf = (uint8_t *)malloc(cap);
    if (!buf) return PIGEON_ERR;
    uint64_t channel = 0;
    pigeon_datagram_part part;
    int rv = pigeon_session_datagram_recv_any(s, buf, cap, &channel, &part);
    if (rv < 0) {
        free(buf);
        return rv;
    }
    meta[0] = (uint32_t)channel;
    meta[1] = (uint32_t)(channel >> 32);
    meta[2] = part.msg_id;
    meta[3] = (uint32_t)part.index | ((uint32_t)part.total << 16);
    *out = buf;
    return rv;
}

PW_EXPORT double pw_session_datagrams_dropped(const pigeon_session *s)
{
    return (double)pigeon_session_datagrams_dropped(s);
}

// Wipes len bytes at p and frees it.
PW_EXPORT void pw_wipe_free(void *p, size_t len)
{
    if (!p) return;
    sodium_memzero(p, len);
    free(p);
}
