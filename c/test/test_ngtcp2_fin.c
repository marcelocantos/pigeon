// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Deterministic regressions for the ngtcp2 transport's receive side and
// slot lifetime (🎯T73.12): no network or timer. It #includes the
// transport to drive its real ngtcp2 callbacks and framed reads with
// t->conn == NULL (the transport's test seam), rather than a model of
// them.

#include "../src/ngtcp2_transport.c"

#include <assert.h>

static int checks = 0;
#define CHECK(cond) do { checks++; if (!(cond)) { \
    fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); exit(1); } } while (0)

static pigeon_ngtcp2_transport *seam_new(void)
{
    pigeon_ngtcp2_transport *t = calloc(1, sizeof(*t));
    CHECK(t != NULL);
    t->fd = -1;
    t->stream_id = -1;
    for (int i = 0; i < PIGEON_NGTCP2_MAX_SLOTS; i++) t->slots[i].stream_id = -1;
    pthread_mutex_init(&t->io_mu, NULL);
    pthread_cond_init(&t->io_idle, NULL);
    t->io_ready = true;
    return t;
}

static void seam_free(pigeon_ngtcp2_transport *t)
{
    pigeon_ngtcp2_transport_close(t);
    pthread_cond_destroy(&t->io_idle);
    pthread_mutex_destroy(&t->io_mu);
    free(t);
}

// A peer-opened stream, delivered through the callbacks, accepted.
static pigeon_stream_handle *peer_stream(pigeon_ngtcp2_transport *t, int64_t id)
{
    CHECK(stream_open_cb(NULL, id, t) == 0);
    pigeon_stream_handle *h = NULL;
    CHECK(transport_accept_stream(t, &h) == 0 && h != NULL);
    return h;
}

static void deliver(pigeon_ngtcp2_transport *t, int64_t id, const uint8_t *p, size_t n, bool fin)
{
    CHECK(recv_stream_data_cb(NULL, fin ? NGTCP2_STREAM_DATA_FLAG_FIN : 0, id, 0, p, n, t, NULL) == 0);
}

static const uint8_t k_frame[] = {0, 0, 0, 3, 'y', 'e', 's'};

static void check_frame(size_t size, uint32_t close_flags, bool expect_reply)
{
    pigeon_ngtcp2_transport *t = seam_new();
    pigeon_stream_handle *h = peer_stream(t, 1);
    deliver(t, 1, k_frame, size, true);
    CHECK(stream_close_cb(NULL, close_flags, 1, 0, t, NULL) == 0);
    CHECK(slot_of(t, h) != NULL); // a callback never disposes of an application handle
    uint8_t reply[16] = {0};
    size_t n = 99;
    int rc = transport_recv_on_stream(t, h, reply, sizeof(reply), &n);
    if (expect_reply) {
        CHECK(rc == 0 && n == 3 && memcmp(reply, "yes", 3) == 0);
        CHECK(transport_recv_on_stream(t, h, reply, sizeof(reply), &n) == PIGEON_TRANSPORT_STREAM_END);
    } else {
        CHECK(rc == -1); // partial header/payload or reset, never success
    }
    // The read half ended and ngtcp2 closed the stream: the slot is freed
    // and its handle refused from now on.
    CHECK(slot_of(t, h) == NULL);
    CHECK(transport_recv_on_stream(t, h, reply, sizeof(reply), &n) == -1);
    seam_free(t);
}

// A stream ngtcp2 closes with an application error code. Whose error it is
// decides what the application may still read (🎯T97.12): a RESET_STREAM
// from the peer, or a close before the peer's FIN, aborts what it sent; the
// code of a STOP_SENDING (the peer stopped reading while still answering)
// is the write half's, and the reply the peer sent before its FIN is whole.
static void check_error_close(bool fin, bool peer_reset, bool expect_reply)
{
    pigeon_ngtcp2_transport *t = seam_new();
    pigeon_stream_handle *h = peer_stream(t, 1);
    deliver(t, 1, k_frame, sizeof(k_frame), fin);
    if (peer_reset) CHECK(stream_reset_cb(NULL, 1, sizeof(k_frame), 7, t, NULL) == 0);
    CHECK(stream_close_cb(NULL, NGTCP2_STREAM_CLOSE_FLAG_APP_ERROR_CODE_SET, 1, 0, t, NULL) == 0);
    uint8_t reply[16] = {0};
    size_t n = 99;
    int rc = transport_recv_on_stream(t, h, reply, sizeof(reply), &n);
    if (expect_reply) {
        CHECK(rc == 0 && n == 3 && memcmp(reply, "yes", 3) == 0);
        CHECK(transport_recv_on_stream(t, h, reply, sizeof(reply), &n) == PIGEON_TRANSPORT_STREAM_END);
    } else {
        CHECK(rc == -1);
    }
    CHECK(slot_of(t, h) == NULL);
    seam_free(t);
}

// Bytes beyond the stream window are a hard failure, never a silent
// truncation; within it nothing is lost however the bytes arrive.
static void check_window(void)
{
    pigeon_ngtcp2_transport *t = seam_new();
    pigeon_stream_handle *h = peer_stream(t, 1);
    static uint8_t big[PIGEON_NGTCP2_STREAM_WINDOW];
    // One frame filling the window exactly: header + window - 4 bytes.
    size_t payload = PIGEON_NGTCP2_STREAM_WINDOW - FRAME_HEADER_LEN;
    big[0] = (uint8_t)(payload >> 24);
    big[1] = (uint8_t)(payload >> 16);
    big[2] = (uint8_t)(payload >> 8);
    big[3] = (uint8_t)payload;
    for (size_t i = FRAME_HEADER_LEN; i < sizeof(big); i++) big[i] = (uint8_t)(i * 7);
    // Delivered in odd-sized pieces so the ring grows and wraps.
    size_t off = 0, step = 1;
    while (off < sizeof(big)) {
        size_t n = sizeof(big) - off < step ? sizeof(big) - off : step;
        deliver(t, 1, big + off, n, false);
        off += n;
        step = step * 3 + 1;
    }
    CHECK(!t->broken);
    uint8_t one = 0;
    CHECK(recv_stream_data_cb(NULL, 0, 1, 0, &one, 1, t, NULL) == NGTCP2_ERR_CALLBACK_FAILURE);
    CHECK(t->broken); // loud: the connection fails rather than drop a byte
    t->broken = false;
    static uint8_t out[PIGEON_NGTCP2_STREAM_WINDOW];
    size_t n = 0;
    CHECK(transport_recv_on_stream(t, h, out, sizeof(out), &n) == 0 && n == payload);
    CHECK(memcmp(out, big + FRAME_HEADER_LEN, payload) == 0);
    // Reading freed the window: the next bytes fit again.
    deliver(t, 1, k_frame, sizeof(k_frame), false);
    CHECK(transport_recv_on_stream(t, h, out, sizeof(out), &n) == 0 && n == 3);
    seam_free(t);
}

// Slot budgets, generations and the accept queue.
static void check_slots(void)
{
    pigeon_ngtcp2_transport *t = seam_new();
    // The peer gets exactly its budget; a stream beyond it is refused,
    // not queued over another's slot.
    pigeon_stream_handle *hs[PIGEON_NGTCP2_MAX_PEER_STREAMS];
    for (int i = 0; i < PIGEON_NGTCP2_MAX_PEER_STREAMS; i++) {
        CHECK(stream_open_cb(NULL, 1 + 4 * i, t) == 0);
    }
    CHECK(t->peer_streams == PIGEON_NGTCP2_MAX_PEER_STREAMS);
    int64_t extra = 1 + 4 * PIGEON_NGTCP2_MAX_PEER_STREAMS;
    CHECK(stream_open_cb(NULL, extra, t) == 0);
    CHECK(find_slot(t, extra) < 0 && t->accept_count == PIGEON_NGTCP2_MAX_PEER_STREAMS);
    for (int i = 0; i < PIGEON_NGTCP2_MAX_PEER_STREAMS; i++) {
        CHECK(transport_accept_stream(t, &hs[i]) == 0);
        CHECK(slot_of(t, hs[i]) != NULL && slot_of(t, hs[i])->stream_id == 1 + 4 * i);
    }
    // A reset stream is released once ngtcp2 closes it; its slot is
    // reused under a new generation, and the old handle stays dead.
    CHECK(transport_reset_stream(t, hs[0]) == 0);
    CHECK(slot_of(t, hs[0]) != NULL); // not before ngtcp2's stream_close
    CHECK(stream_close_cb(NULL, NGTCP2_STREAM_CLOSE_FLAG_APP_ERROR_CODE_SET, 1, 0, t, NULL) == 0);
    CHECK(slot_of(t, hs[0]) == NULL && t->peer_streams == PIGEON_NGTCP2_MAX_PEER_STREAMS - 1);
    pigeon_stream_handle *again = peer_stream(t, extra + 4);
    CHECK(again != hs[0] && slot_of(t, again) != NULL && slot_of(t, hs[0]) == NULL);
    uint8_t buf[8];
    size_t n = 0;
    CHECK(transport_recv_on_stream(t, hs[0], buf, sizeof(buf), &n) == -1);
    CHECK(transport_send_on_stream(t, hs[0], buf, 1) == -1);
    CHECK(transport_close_stream(t, hs[0]) == -1 && transport_reset_stream(t, hs[0]) == -1);
    // release_stream gives a handle up: the slot recycles once ngtcp2
    // has closed the stream, without the application reading to the end.
    pigeon_stream_handle *rel = hs[1];
    transport_release_stream(t, rel);
    CHECK(slot_of(t, rel) != NULL && slot_of(t, rel)->released);
    CHECK(stream_close_cb(NULL, 0, slot_of(t, rel)->stream_id, 0, t, NULL) == 0);
    CHECK(slot_of(t, rel) == NULL);
    // Garbage handles are refused.
    CHECK(slot_of(t, NULL) == NULL);
    CHECK(slot_of(t, (pigeon_stream_handle *)(uintptr_t)0xFF) == NULL);
    // Data for an unknown local stream is ignored (credit returned), and
    // a uni stream never takes a slot.
    deliver(t, 0x10, k_frame, sizeof(k_frame), false);
    CHECK(stream_open_cb(NULL, 0x3, t) == 0 && find_slot(t, 0x3) < 0);
    seam_free(t);
}

// The primary stream's data and FIN go to slot 0.
static void check_primary(void)
{
    pigeon_ngtcp2_transport *t = seam_new();
    t->stream_id = 0;
    bind_primary(t);
    pigeon_stream_handle *h = pigeon_ngtcp2_transport_primary_handle(t);
    CHECK(h != NULL && slot_of(t, h) == &t->slots[PRIMARY_SLOT]);
    deliver(t, 0, k_frame, sizeof(k_frame), false);
    deliver(t, 0, k_frame, sizeof(k_frame), true);
    uint8_t buf[8];
    size_t n = 0;
    for (int i = 0; i < 2; i++) {
        CHECK(transport_recv_on_stream(t, h, buf, sizeof(buf), &n) == 0 && n == 3);
    }
    CHECK(transport_recv_on_stream(t, h, buf, sizeof(buf), &n) == PIGEON_TRANSPORT_STREAM_END);
    // Even closed, the primary keeps its slot until the transport closes.
    CHECK(stream_close_cb(NULL, 0, 0, 0, t, NULL) == 0 && slot_of(t, h) != NULL);
    seam_free(t);
}

// A frame that arrived before the connection ended is still read (the
// peer's close record, section 13, is the last thing it sends before it
// closes the connection); the read after it fails, and so does a read of
// a frame the end cut short. A local close still fails every read.
static void check_buffered_frame_survives_connection_end(void)
{
    pigeon_ngtcp2_transport *t = seam_new();
    t->stream_id = 0;
    bind_primary(t);
    pigeon_stream_handle *h = pigeon_ngtcp2_transport_primary_handle(t);
    deliver(t, 0, k_frame, sizeof(k_frame), false);
    (void)set_broken(t, "the peer closed the connection");
    uint8_t buf[8];
    size_t n = 0;
    CHECK(transport_recv_on_stream(t, h, buf, sizeof(buf), &n) == 0 && n == 3 &&
          memcmp(buf, "yes", 3) == 0);
    CHECK(transport_recv_on_stream(t, h, buf, sizeof(buf), &n) == -1);
    seam_free(t);

    // Half a frame, then the end: a failure, not a wait and not a frame.
    t = seam_new();
    t->stream_id = 0;
    bind_primary(t);
    h = pigeon_ngtcp2_transport_primary_handle(t);
    deliver(t, 0, k_frame, sizeof(k_frame) - 1, false);
    (void)set_broken(t, "the peer closed the connection");
    CHECK(transport_recv_on_stream(t, h, buf, sizeof(buf), &n) == -1);
    seam_free(t);

    // A peer-opened stream keeps its buffered frame the same way.
    t = seam_new();
    pigeon_stream_handle *ph = peer_stream(t, 1);
    deliver(t, 1, k_frame, sizeof(k_frame), false);
    (void)set_broken(t, "the peer closed the connection");
    CHECK(transport_recv_on_stream(t, ph, buf, sizeof(buf), &n) == 0 && n == 3);
    CHECK(transport_recv_on_stream(t, ph, buf, sizeof(buf), &n) == -1);
    seam_free(t);
}

// A FROM_FIRST_BYTE deadline starts with the first byte received, and a
// read past the deadline reports a timeout (the frame is not consumed).
static void check_deadline(void)
{
    pigeon_ngtcp2_transport *t = seam_new();
    pigeon_stream_handle *h = peer_stream(t, 1);
    CHECK(transport_set_read_deadline(t, 1, PIGEON_TRANSPORT_DEADLINE_FROM_FIRST_BYTE) == 0);
    CHECK(t->read_deadline_ns == 0 && t->deadline_pending_ns != 0);
    deliver(t, 1, k_frame, 2, false); // half a header
    CHECK(t->read_deadline_ns != 0 && t->deadline_pending_ns == 0);
    struct timespec ts = {0, 5 * 1000 * 1000};
    nanosleep(&ts, NULL);
    uint8_t buf[8];
    size_t n = 0;
    CHECK(transport_recv_on_stream(t, h, buf, sizeof(buf), &n) == PIGEON_TRANSPORT_TIMEOUT);
    // Two bytes of the header were consumed: the stream cannot resume.
    CHECK(slot_of(t, h)->peer_reset);
    CHECK(transport_set_read_deadline(t, 0, 0) == 0 && t->read_deadline_ns == 0);
    seam_free(t);
}

// Datagrams are queued as they arrive; one too big for the caller's
// buffer is refused and consumed, never truncated.
static void check_datagrams(void)
{
    pigeon_ngtcp2_transport *t = seam_new();
    uint8_t d[64];
    memset(d, 0x5a, sizeof(d));
    for (int i = 0; i < PIGEON_NGTCP2_DGRAM_QUEUE + 3; i++) {
        d[0] = (uint8_t)i;
        CHECK(recv_datagram_cb(NULL, 0, d, sizeof(d), t) == 0);
    }
    CHECK(t->dgram_count == PIGEON_NGTCP2_DGRAM_QUEUE); // oldest dropped
    uint8_t small[8], out[64];
    size_t n = 0;
    CHECK(transport_recv_datagram(t, small, sizeof(small), &n) == -1);
    CHECK(transport_recv_datagram(t, out, sizeof(out), &n) == 0 && n == sizeof(d) && out[0] == 4);
    seam_free(t);
}

// 🎯T97.11 L1, docs/protocol-v2.md section 4: a length prefix over
// PIGEON_MAX_MSG is refused without reading or allocating the frame and
// reported as PIGEON_TRANSPORT_FRAME_TOO_LARGE, so an established session
// aborts (section 14). A length that is within the protocol but over the
// caller's buffer (a handshake or pairing frame) is an ordinary failure.
static void check_oversized_frame(void)
{
    pigeon_ngtcp2_transport *t = seam_new();
    pigeon_stream_handle *h = peer_stream(t, 1);
    const uint8_t over[FRAME_HEADER_LEN] = {0x00, 0x10, 0x00, 0x01}; // 1048577
    deliver(t, 1, over, sizeof(over), false);
    uint8_t *buf = malloc(PIGEON_MAX_MSG);
    CHECK(buf != NULL);
    size_t n = 99;
    CHECK(transport_recv_on_stream(t, h, buf, PIGEON_MAX_MSG, &n) == PIGEON_TRANSPORT_FRAME_TOO_LARGE);
    CHECK(slot_of(t, h)->peer_reset); // the stream cannot resynchronise
    CHECK(!t->broken);                // the transport leaves the abort to the session

    // The same prefix to a reader with a small buffer is the same refusal:
    // the cap is the protocol's, not the caller's.
    pigeon_stream_handle *h2 = peer_stream(t, 5);
    deliver(t, 5, over, sizeof(over), false);
    uint8_t small[225];
    CHECK(transport_recv_on_stream(t, h2, small, sizeof(small), &n) == PIGEON_TRANSPORT_FRAME_TOO_LARGE);

    // PIGEON_MAX_MSG itself is a legal length; a buffer smaller than it is
    // an ordinary failure, not a protocol abort.
    pigeon_stream_handle *h3 = peer_stream(t, 9);
    const uint8_t at_max[FRAME_HEADER_LEN] = {0x00, 0x10, 0x00, 0x00}; // 1048576
    deliver(t, 9, at_max, sizeof(at_max), false);
    CHECK(transport_recv_on_stream(t, h3, small, sizeof(small), &n) == -1);

    // A normal frame on another stream still reads.
    pigeon_stream_handle *h4 = peer_stream(t, 13);
    deliver(t, 13, k_frame, sizeof(k_frame), false);
    CHECK(transport_recv_on_stream(t, h4, small, sizeof(small), &n) == 0 && n == 3);
    free(buf);
    seam_free(t);
}

// 🎯T97.11 L3, section 7: discard_datagrams drops the datagrams that
// arrived before the last frame the core read (the confirm record on a
// responder) and keeps the ones that arrived after it, even when both were
// processed in one batch before the core read the frame.
static void check_discard_datagrams(void)
{
    pigeon_ngtcp2_transport *t = seam_new();
    pigeon_stream_handle *h = peer_stream(t, 1);
    uint8_t d[32];
    memset(d, 0x11, sizeof(d));
    for (int i = 0; i < 5; i++) CHECK(recv_datagram_cb(NULL, 0, d, sizeof(d), t) == 0);
    deliver(t, 1, k_frame, sizeof(k_frame), false); // the confirm record arrives
    for (uint8_t i = 0; i < 2; i++) {               // then datagrams sent after it
        d[0] = (uint8_t)(0x30 + i);
        CHECK(recv_datagram_cb(NULL, 0, d, sizeof(d), t) == 0);
    }
    CHECK(t->dgram_count == 7);
    uint8_t buf[8];
    size_t n = 0;
    CHECK(transport_recv_on_stream(t, h, buf, sizeof(buf), &n) == 0 && n == 3); // the core reads it
    transport_discard_datagrams(t);
    CHECK(t->dgram_count == 2); // only the ones that arrived after it
    uint8_t out[32];
    CHECK(transport_recv_datagram(t, out, sizeof(out), &n) == 0 && out[0] == 0x30);
    CHECK(transport_recv_datagram(t, out, sizeof(out), &n) == 0 && out[0] == 0x31);
    CHECK(t->dgram_count == 0);

    // With nothing read since the datagrams arrived, they all go; and after
    // a discard the queue still works.
    for (int i = 0; i < 3; i++) CHECK(recv_datagram_cb(NULL, 0, d, sizeof(d), t) == 0);
    deliver(t, 1, k_frame, sizeof(k_frame), false);
    CHECK(transport_recv_on_stream(t, h, buf, sizeof(buf), &n) == 0);
    transport_discard_datagrams(t);
    CHECK(t->dgram_count == 0);
    d[0] = 0x22;
    CHECK(recv_datagram_cb(NULL, 0, d, sizeof(d), t) == 0);
    CHECK(transport_recv_datagram(t, out, sizeof(out), &n) == 0 && out[0] == 0x22);
    seam_free(t);
}

// 🎯T97.11 L4, section 8.3: set_read_cap bounds a blocked read whatever
// the read deadline does, including a FROM_FIRST_BYTE deadline whose
// clock has not started, and consumes nothing.
static void check_read_cap(void)
{
    pigeon_ngtcp2_transport *t = seam_new();
    pigeon_stream_handle *h = peer_stream(t, 1);
    CHECK(transport_set_read_deadline(t, 60000, PIGEON_TRANSPORT_DEADLINE_FROM_FIRST_BYTE) == 0);
    CHECK(t->read_deadline_ns == 0 && t->deadline_pending_ns != 0); // no byte yet: no deadline
    CHECK(transport_set_read_cap(t, 1) == 0 && t->read_cap_ns != 0);
    struct timespec ts = {0, 5 * 1000 * 1000};
    nanosleep(&ts, NULL);
    uint8_t buf[8];
    size_t n = 0;
    CHECK(transport_recv_on_stream(t, h, buf, sizeof(buf), &n) == PIGEON_TRANSPORT_TIMEOUT);
    CHECK(!slot_of(t, h)->peer_reset); // nothing was consumed: the stream is still readable
    pigeon_stream_handle *acc = NULL;
    CHECK(transport_accept_stream(t, &acc) == PIGEON_TRANSPORT_TIMEOUT);
    CHECK(transport_recv_datagram(t, buf, sizeof(buf), &n) == PIGEON_TRANSPORT_TIMEOUT);

    // Cleared, the cap no longer ends reads, and the frame arrives whole.
    CHECK(transport_set_read_cap(t, 0) == 0 && t->read_cap_ns == 0);
    deliver(t, 1, k_frame, sizeof(k_frame), false);
    CHECK(transport_recv_on_stream(t, h, buf, sizeof(buf), &n) == 0 && n == 3);

    // The cap and the deadline are independent: the earlier ends the read.
    CHECK(transport_set_read_deadline(t, 1, 0) == 0);
    CHECK(transport_set_read_cap(t, 60000) == 0);
    nanosleep(&ts, NULL);
    CHECK(transport_recv_datagram(t, buf, sizeof(buf), &n) == PIGEON_TRANSPORT_TIMEOUT);
    seam_free(t);
}

// docs/protocol-v2.md section 5/7 and the audit's row 64: 0-RTT is off, so
// no application bytes travel before the handshake completes. The client
// context never enables early data and never resumes a session.
static void check_no_early_data(void)
{
    pigeon_ngtcp2_transport *t = seam_new();
    pigeon_ngtcp2_config cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.host = "127.0.0.1";
    cfg.port = "4433";
    cfg.instance_id = "x";
    cfg.role = PIGEON_ROLE_CONNECT;
    cfg.tls.insecure_skip_verify = true;
    CHECK(init_ssl(t, &cfg) == 0);
    CHECK(SSL_CTX_get_max_early_data((SSL_CTX *)t->ssl_ctx) == 0);
    CHECK(SSL_get_max_early_data((SSL *)t->ssl) == 0);
    CHECK(SSL_get_session((SSL *)t->ssl) == NULL); // nothing to resume
    seam_free(t);
}

// docs/protocol-v2.md section 13, 🎯T97.13: a side that closed after its
// peer's close record answered it, and its own record is safe only once the
// relay has read it, which the relay shows by closing the connection. The
// peer's FIN reaches this side after its close record, and may reach it
// after this side's own FIN left (the relay forwards them as separate
// packets); the order of the two FINs must not decide who answered.
static void check_close_answered(void)
{
    pigeon_ngtcp2_transport *t = seam_new();
    t->stream_id = 0;
    bind_primary(t);
    pigeon_ngtcp2_stream_slot *s = &t->slots[PRIMARY_SLOT];

    // The peer's close record arrives, we close, then the peer's FIN: we answered.
    deliver(t, 0, k_frame, sizeof(k_frame), false);
    note_write_closed(s);
    CHECK(!close_answered(s)); // no FIN yet: not known
    deliver(t, 0, NULL, 0, true);
    CHECK(s->fin_received && !s->fin_first && close_answered(s));

    // Reset the slot: we close, the peer answers with its record, then its FIN: we were first.
    memset(s, 0, sizeof(*s));
    s->stream_id = 0;
    s->in_use = true;
    deliver(t, 0, k_frame, sizeof(k_frame), false); // the stream's earlier traffic
    note_write_closed(s);
    deliver(t, 0, k_frame, sizeof(k_frame), false); // the peer's answer
    CHECK(!close_answered(s));
    deliver(t, 0, NULL, 0, true);
    CHECK(s->fin_received && !close_answered(s));

    // The peer's record and FIN both arrive before we close: we answered.
    memset(s, 0, sizeof(*s));
    s->stream_id = 0;
    s->in_use = true;
    deliver(t, 0, k_frame, sizeof(k_frame), true);
    note_write_closed(s);
    CHECK(s->fin_first && close_answered(s));

    // The peer's FIN with nothing in or since: it ended first, we answered.
    memset(s, 0, sizeof(*s));
    s->stream_id = 0;
    s->in_use = true;
    note_write_closed(s);
    deliver(t, 0, NULL, 0, true);
    CHECK(close_answered(s));
    seam_free(t);
}

// The relay's greeting ack names the ID the backend asked for, and only
// that one (scan 2026-12-23, P2): a register or listen whose ack is another
// ID fails and adopts nothing; a relay-assigned ID is still adopted.
static int ack_read(pigeon_role role, const char *asked, const uint8_t *ack, size_t n,
                    char *adopted, size_t adopted_cap)
{
    pigeon_ngtcp2_transport *t = seam_new();
    t->stream_id = 0;
    bind_primary(t);
    t->role = role;
    snprintf(t->instance_id, sizeof(t->instance_id), "%s", asked);
    uint8_t frame[256];
    frame[0] = 0; frame[1] = 0; frame[2] = (uint8_t)(n >> 8); frame[3] = (uint8_t)n;
    memcpy(frame + 4, ack, n);
    deliver(t, 0, frame, 4 + n, false);
    int rv = read_greeting_ack(t);
    snprintf(adopted, adopted_cap, "%s", t->instance_id);
    seam_free(t);
    return rv;
}

static void check_greeting_ack(void)
{
    char got[128];
    const uint8_t mine[] = "abcdef0123456789abcdef0123456789";
    const uint8_t other[] = "ffffff0123456789abcdef0123456789";
    const char *want = "abcdef0123456789abcdef0123456789";
    size_t n = sizeof(mine) - 1;
    // Register with a requested ID: the same ID, and only that, is accepted.
    CHECK(ack_read(PIGEON_ROLE_REGISTER, want, mine, n, got, sizeof(got)) == 0 && strcmp(got, want) == 0);
    CHECK(ack_read(PIGEON_ROLE_REGISTER, want, other, n, got, sizeof(got)) == -1 && strcmp(got, want) == 0);
    CHECK(ack_read(PIGEON_ROLE_REGISTER, want, mine, n - 1, got, sizeof(got)) == -1);  // shorter
    CHECK(ack_read(PIGEON_ROLE_REGISTER, want, other, 0, got, sizeof(got)) == -1);     // empty
    uint8_t longer[64];
    memcpy(longer, mine, n);
    longer[n] = 'x';
    CHECK(ack_read(PIGEON_ROLE_REGISTER, want, longer, n + 1, got, sizeof(got)) == -1); // longer
    // A relay-assigned ID (none requested) is the ID and then the capability.
    uint8_t assigned[40 + PIGEON_LISTEN_CAPABILITY_LEN];
    memset(assigned, 0xAB, sizeof(assigned));
    memcpy(assigned, mine, n);
    CHECK(ack_read(PIGEON_ROLE_REGISTER, "", assigned, n + PIGEON_LISTEN_CAPABILITY_LEN, got, sizeof(got)) == 0
          && strcmp(got, want) == 0);
    // Listen: the relay echoes the ID asked for.
    CHECK(ack_read(PIGEON_ROLE_LISTEN, want, mine, n, got, sizeof(got)) == 0);
    CHECK(ack_read(PIGEON_ROLE_LISTEN, want, other, n, got, sizeof(got)) == -1);
    CHECK(ack_read(PIGEON_ROLE_LISTEN, want, mine, n - 1, got, sizeof(got)) == -1);
}

int main(void)
{
    if (sodium_init() < 0) return 1;
    check_frame(sizeof(k_frame), 0, true);
    check_frame(2, 0, false);              // truncated prefix
    check_frame(6, 0, false);              // truncated payload
    check_frame(sizeof(k_frame), NGTCP2_STREAM_CLOSE_FLAG_APP_ERROR_CODE_SET, true); // the write half's error
    check_error_close(true, false, true);   // STOP_SENDING after the peer's FIN: the reply is whole
    check_error_close(true, true, false);   // RESET_STREAM after the FIN: reset
    check_error_close(false, false, false); // an error close before any FIN: reset
    check_window();
    check_slots();
    check_primary();
    check_buffered_frame_survives_connection_end();
    check_deadline();
    check_datagrams();
    check_oversized_frame();
    check_discard_datagrams();
    check_read_cap();
    check_no_early_data();
    check_close_answered();
    check_greeting_ack();
    printf("ngtcp2 receive path, slots, deadline and datagram regressions: OK (%d checks)\n", checks);
    return 0;
}
