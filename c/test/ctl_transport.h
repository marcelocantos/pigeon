// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// A blocking, thread-safe in-memory transport with the connection
// control hooks (🎯T73.12): set_read_deadline and abort. Tests use it
// to check that the core arms and honours the handshake deadline
// (docs/protocol-v2.md section 14), aborts the connection with
// application error 0x1, and that a stream reset interrupts a sender
// blocked in the transport.
//
// Two endpoints share one lock. Each endpoint has one stream (the
// primary), opened by one side and accepted by the other. Reads block
// until a message, the peer's FIN, an abort or the deadline. Deadlines
// run CTL_TIME_SCALE times faster than asked so the 10 s handshake
// deadline takes 100 ms in a test. With block_sends set, a send on an
// endpoint blocks until that stream is reset or the connection aborts.

#ifndef PIGEON_CTL_TRANSPORT_H
#define PIGEON_CTL_TRANSPORT_H

#include "pigeon.h"

#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define CTL_TIME_SCALE 100
#define CTL_MAX_MSGS 32
#define CTL_MSG_CAP 512

typedef struct ctl_pair ctl_pair;

typedef struct {
    ctl_pair *pair;
    int       side; // 0 or 1
    // Inbound primary-stream messages.
    uint8_t   msgs[CTL_MAX_MSGS][CTL_MSG_CAP];
    size_t    lens[CTL_MAX_MSGS];
    size_t    head, count;
    bool      peer_fin;
    bool      reset;
    // Deadline state, in CLOCK_MONOTONIC nanoseconds (0 = none).
    uint32_t  armed_ms;        // the last deadline the core armed (unscaled)
    unsigned  armed_flags;     // and its flags
    uint64_t  deadline_ns;
    uint64_t  pending_ns;      // FROM_FIRST_BYTE: duration to start at the next byte
    int       deadline_arms;   // set_read_deadline calls with timeout_ms > 0
    int       deadline_clears; // calls with 0
    int       timeouts;        // reads that returned PIGEON_TRANSPORT_TIMEOUT
    // set_read_cap (🎯T97.11 L4): an independent bound, in real time (not
    // scaled like the deadline), on every blocked read.
    uint64_t  cap_ns;
    uint32_t  cap_ms;          // the last cap armed (0 = none armed yet)
    int       cap_arms;        // set_read_cap calls with timeout_ms > 0
    int       cap_clears;      // calls with 0
    bool      block_sends;
    bool      sender_blocked;
    pigeon_transport vt;
} ctl_end;

struct ctl_pair {
    pthread_mutex_t mu;
    pthread_cond_t  cv;
    ctl_end         end[2];
    bool            aborted;
    uint64_t        abort_code;
    int             aborts;
};

static uint64_t ctl_now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static ctl_end *ctl_peer(ctl_end *e) { return &e->pair->end[1 - e->side]; }

// Waits on the pair's condition until woken or until deadline_ns (0 =
// a short poll, so state changes are re-checked).
static void ctl_wait(ctl_pair *p, uint64_t deadline_ns)
{
    uint64_t now = ctl_now_ns();
    uint64_t until = deadline_ns != 0 && deadline_ns > now ? deadline_ns : now + 5000000ull;
    if (deadline_ns != 0 && until > now + 5000000ull) until = now + 5000000ull;
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    uint64_t real = (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec + (until - now);
    ts.tv_sec = (time_t)(real / 1000000000ull);
    ts.tv_nsec = (long)(real % 1000000000ull);
    int rc = pthread_cond_timedwait(&p->cv, &p->mu, &ts);
    (void)rc;
}

static int ctl_open(void *ud, pigeon_stream_handle **out)
{
    ctl_end *e = (ctl_end *)ud;
    *out = (pigeon_stream_handle *)e;
    return 0;
}

static int ctl_accept(void *ud, pigeon_stream_handle **out)
{
    ctl_end *e = (ctl_end *)ud;
    *out = (pigeon_stream_handle *)e;
    return 0;
}

static int ctl_send(void *ud, pigeon_stream_handle *h, const uint8_t *data, size_t len)
{
    ctl_end *e = (ctl_end *)ud;
    (void)h;
    ctl_pair *p = e->pair;
    int rv = 0;
    pthread_mutex_lock(&p->mu);
    if (e->block_sends) {
        e->sender_blocked = true;
        pthread_cond_broadcast(&p->cv);
        while (!e->reset && !p->aborted) ctl_wait(p, 0);
        e->sender_blocked = false;
        rv = -1;
    } else if (p->aborted || e->reset || len > CTL_MSG_CAP) {
        rv = -1;
    } else {
        ctl_end *q = ctl_peer(e);
        if (q->count >= CTL_MAX_MSGS) {
            rv = -1;
        } else {
            size_t slot = (q->head + q->count) % CTL_MAX_MSGS;
            if (len > 0) memcpy(q->msgs[slot], data, len);
            q->lens[slot] = len;
            q->count++;
            if (q->pending_ns != 0) { // the first byte starts the peer's clock
                q->deadline_ns = ctl_now_ns() + q->pending_ns;
                q->pending_ns = 0;
            }
            pthread_cond_broadcast(&p->cv);
        }
    }
    pthread_mutex_unlock(&p->mu);
    return rv;
}

static int ctl_recv(void *ud, pigeon_stream_handle *h, uint8_t *buf, size_t cap, size_t *out_len)
{
    ctl_end *e = (ctl_end *)ud;
    (void)h;
    ctl_pair *p = e->pair;
    int rv;
    pthread_mutex_lock(&p->mu);
    for (;;) {
        if (p->aborted || e->reset) { rv = -1; break; }
        if (e->count > 0) {
            size_t n = e->lens[e->head];
            if (n > cap) { rv = -1; break; }
            if (n > 0) memcpy(buf, e->msgs[e->head], n);
            e->head = (e->head + 1) % CTL_MAX_MSGS;
            e->count--;
            *out_len = n;
            rv = 0;
            break;
        }
        if (e->peer_fin) { rv = PIGEON_TRANSPORT_STREAM_END; break; }
        uint64_t limit = e->deadline_ns;
        if (e->cap_ns != 0 && (limit == 0 || e->cap_ns < limit)) limit = e->cap_ns;
        if (limit != 0 && ctl_now_ns() >= limit) {
            e->timeouts++;
            rv = PIGEON_TRANSPORT_TIMEOUT;
            break;
        }
        ctl_wait(p, limit);
    }
    pthread_mutex_unlock(&p->mu);
    return rv;
}

static int ctl_close(void *ud, pigeon_stream_handle *h)
{
    ctl_end *e = (ctl_end *)ud;
    (void)h;
    pthread_mutex_lock(&e->pair->mu);
    ctl_peer(e)->peer_fin = true;
    pthread_cond_broadcast(&e->pair->cv);
    pthread_mutex_unlock(&e->pair->mu);
    return 0;
}

static int ctl_reset(void *ud, pigeon_stream_handle *h)
{
    ctl_end *e = (ctl_end *)ud;
    (void)h;
    pthread_mutex_lock(&e->pair->mu);
    e->reset = true;
    pthread_cond_broadcast(&e->pair->cv);
    pthread_mutex_unlock(&e->pair->mu);
    return 0;
}

static int ctl_set_deadline(void *ud, uint32_t timeout_ms, unsigned flags)
{
    ctl_end *e = (ctl_end *)ud;
    pthread_mutex_lock(&e->pair->mu);
    if (timeout_ms > 0) {
        e->armed_ms = timeout_ms;
        e->armed_flags = flags;
    }
    e->deadline_ns = 0;
    e->pending_ns = 0;
    if (timeout_ms == 0) {
        e->deadline_clears++;
    } else {
        e->deadline_arms++;
        uint64_t d = (uint64_t)timeout_ms * 1000000ull / CTL_TIME_SCALE;
        if ((flags & PIGEON_TRANSPORT_DEADLINE_FROM_FIRST_BYTE) && e->count == 0) {
            e->pending_ns = d;
        } else {
            e->deadline_ns = ctl_now_ns() + d;
        }
    }
    pthread_cond_broadcast(&e->pair->cv);
    pthread_mutex_unlock(&e->pair->mu);
    return 0;
}

static int ctl_set_cap(void *ud, uint32_t timeout_ms)
{
    ctl_end *e = (ctl_end *)ud;
    pthread_mutex_lock(&e->pair->mu);
    e->cap_ns = timeout_ms > 0 ? ctl_now_ns() + (uint64_t)timeout_ms * 1000000ull : 0;
    if (timeout_ms > 0) {
        e->cap_ms = timeout_ms;
        e->cap_arms++;
    } else {
        e->cap_clears++;
    }
    pthread_cond_broadcast(&e->pair->cv);
    pthread_mutex_unlock(&e->pair->mu);
    return 0;
}

static void ctl_abort(void *ud, uint64_t code)
{
    ctl_end *e = (ctl_end *)ud;
    pthread_mutex_lock(&e->pair->mu);
    if (!e->pair->aborted) {
        e->pair->aborted = true;
        e->pair->abort_code = code;
    }
    e->pair->aborts++;
    pthread_cond_broadcast(&e->pair->cv);
    pthread_mutex_unlock(&e->pair->mu);
}

static int ctl_no_datagram(void *ud, uint8_t *buf, size_t cap, size_t *out_len)
{
    (void)ud; (void)buf; (void)cap; (void)out_len;
    return -1;
}

static int ctl_send_datagram(void *ud, const uint8_t *data, size_t len)
{
    (void)ud; (void)data; (void)len;
    return 0;
}

static ctl_pair *ctl_pair_new(void)
{
    ctl_pair *p = (ctl_pair *)calloc(1, sizeof(*p));
    if (!p) abort();
    pthread_mutex_init(&p->mu, NULL);
    pthread_cond_init(&p->cv, NULL);
    for (int i = 0; i < 2; i++) {
        ctl_end *e = &p->end[i];
        e->pair = p;
        e->side = i;
        pigeon_transport *t = &e->vt;
        memset(t, 0, sizeof(*t));
        t->userdata = e;
        t->open_stream = ctl_open;
        t->accept_stream = ctl_accept;
        t->send_on_stream = ctl_send;
        t->recv_on_stream = ctl_recv;
        t->close_stream = ctl_close;
        t->reset_stream = ctl_reset;
        t->send_datagram = ctl_send_datagram;
        t->recv_datagram = ctl_no_datagram;
        t->set_read_deadline = ctl_set_deadline;
        t->set_read_cap = ctl_set_cap;
        t->abort = ctl_abort;
    }
    return p;
}

static void ctl_pair_free(ctl_pair *p)
{
    pthread_cond_destroy(&p->cv);
    pthread_mutex_destroy(&p->mu);
    free(p);
}

#endif // PIGEON_CTL_TRANSPORT_H
