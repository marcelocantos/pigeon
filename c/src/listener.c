// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Multi-client listener (T45 remote-Listen L1). Mirrors Go's
// pigeon.Register / pigeon.Listener.Accept in api.go.
//
// Each accepted client rides its OWN end-to-end QUIC pipe: the backend
// holds one register control connection open for the instance's
// lifetime, then dials a fresh `listen` connection per client. The relay
// matches each arriving client to a parked listen and bridges the two
// connections opaquely. pigeon_listener_accept:
//
//   1. dials a listen connection (the dial-listen callback);
//   2. runs the v2 session handshake as the responder on its bridged
//      primary stream (docs/protocol-v2.md section 10), finding the
//      client's pairing record by its authenticated static key;
//   3. returns the session only after the client's confirm record
//      verifies (section 7). The session ADOPTS the listen transport
//      and closes it on pigeon_session_free.
//
// Admission (section 5.5): the relay sends admit requests on the
// register control stream; a thread started by pigeon_listener_init
// answers them with pigeon_session_admit_check before the relay matches
// any listen, and pigeon_listener_close joins it. When that thread ends
// on its own (the control stream ended or failed), the relay can admit
// no more connects for the instance: a blocked pigeon_listener_accept
// is woken (the listen transport is aborted) and it and every later
// accept fail with PIGEON_ERR_ADMISSION_ENDED (🎯T97.16).
//
// Memory: each accepted session owns its listen transport; the caller
// owns the session. The register control transport is owned by the
// listener and torn down by pigeon_listener_close.

#include "pigeon/pigeon.h"
#include "pigeon/noise.h"
#include "pigeon/pairing.h"
#include "pigeon/connect.h"
#include "record_internal.h"
#include "session_internal.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

struct pigeon_listener {
    // Register control transport. Kept open for the instance's
    // lifetime; the relay's admit requests arrive on its primary stream.
    pigeon_transport          control;
    pigeon_stream_handle     *control_primary;

    // Answers admit requests (section 5.5) while control_primary is set.
    pigeon_session_admit_args admit;
    pthread_t                 admit_thread;
    bool                      admit_running;

    // Guards admission_ended and inflight. The admission thread sets the
    // first when it ends and aborts the listen transport an accept is
    // blocked on (inflight, which that accept clears under the lock
    // before it lets the transport go).
    pthread_mutex_t           mu;
    bool                      admission_ended;
    pigeon_transport         *inflight;
    char                      instance_id[PIGEON_INSTANCE_ID_LEN + 1];
    pigeon_noise_static_key   identity;

    pigeon_listen_dialer      dial_listen;
    void                     *dial_userdata;
    void                    (*dial_userdata_free)(void *); // optional
    pigeon_listen_owner_fn    owner_close;
    pigeon_listen_owner_fn    owner_free;

    pigeon_pairing_lookup_fn  lookup;
    void                     *lookup_userdata;

    pigeon_dgchannel_def      datagrams[PIGEON_MAX_DATAGRAM_CHANNELS];
    size_t                    datagram_count;

    // Optional owned register-control closer, parked by pigeon_register
    // so pigeon_listener_close tears the control connection down. NULL
    // when the caller owns the control transport.
    void  (*owned_control_close)(void *t);
    void  (*owned_control_free)(void *t);
    void   *owned_control;

    bool                      closed;
};

// The admission thread: answers the relay's admit requests on the
// control stream until it ends or the listener closes it.
static void *admission_main(void *arg)
{
    pigeon_listener *l = (pigeon_listener *)arg;
    (void)pigeon_admission_serve(&l->control, l->control_primary, pigeon_session_admit_check,
                                 &l->admit);
    // The thread ends because the control stream did, or the listener is
    // being closed. Either way no accept can succeed from here on.
    pthread_mutex_lock(&l->mu);
    l->admission_ended = true;
    if (l->inflight != NULL && l->inflight->abort != NULL) {
        l->inflight->abort(l->inflight->userdata, PIGEON_ABORT_ERROR_CODE);
    }
    pthread_mutex_unlock(&l->mu);
    return NULL;
}

int pigeon_listener_init(const pigeon_listener_args *a, pigeon_listener **out)
{
    if (!out) return -1;
    *out = NULL;
    if (!a || !a->control || !a->identity || !a->identity->dh || !a->dial_listen || !a->lookup) {
        return -1;
    }
    if (a->datagram_count > PIGEON_MAX_DATAGRAM_CHANNELS ||
        (a->datagram_count > 0 && !a->datagrams)) {
        return -1;
    }
    // The same rules as the session: no channel ID 0, no duplicate IDs,
    // bounded names.
    for (size_t i = 0; i < a->datagram_count; i++) {
        if (a->datagrams[i].channel_id == 0) return -1;
        size_t nl = strnlen(a->datagrams[i].name, PIGEON_MAX_NAME_LEN);
        if (nl == 0 || nl >= PIGEON_MAX_NAME_LEN) return -1;
        for (size_t j = 0; j < i; j++) {
            if (a->datagrams[j].channel_id == a->datagrams[i].channel_id) return -1;
        }
    }

    pigeon_listener *l = (pigeon_listener *)calloc(1, sizeof(*l));
    if (!l) return -1;
    if (pigeon_instance_id_from_public_key(a->identity->public_key, l->instance_id,
                                           sizeof(l->instance_id)) != 0) {
        free(l);
        return -1;
    }
    if (pthread_mutex_init(&l->mu, NULL) != 0) {
        free(l);
        return -1;
    }
    l->control          = *a->control;
    l->identity         = *a->identity;
    l->dial_listen      = a->dial_listen;
    l->dial_userdata    = a->dial_userdata;
    l->owner_close      = a->owner_close;
    l->owner_free       = a->owner_free;
    l->lookup           = a->lookup;
    l->lookup_userdata  = a->lookup_userdata;
    for (size_t i = 0; i < a->datagram_count; i++) l->datagrams[i] = a->datagrams[i];
    l->datagram_count = a->datagram_count;
    l->control_primary  = a->control_primary;
    l->admit = (pigeon_session_admit_args){
        .identity = &l->identity,
        .lookup = l->lookup,
        .lookup_userdata = l->lookup_userdata,
    };
    if (l->control_primary != NULL) {
        if (pthread_create(&l->admit_thread, NULL, admission_main, l) != 0) {
            pthread_mutex_destroy(&l->mu);
            free(l);
            return -1;
        }
        l->admit_running = true;
    }
    *out = l;
    return 0;
}

const char *pigeon_listener_instance_id(const pigeon_listener *l)
{
    return l ? l->instance_id : NULL;
}

static bool listener_admission_ended(pigeon_listener *l)
{
    pthread_mutex_lock(&l->mu);
    bool ended = l->admission_ended;
    pthread_mutex_unlock(&l->mu);
    return ended;
}

int pigeon_listener_accept(pigeon_listener *l, pigeon_session **out_session)
{
    if (!out_session) return -1;
    *out_session = NULL;
    if (!l || l->closed) return -1;
    if (listener_admission_ended(l)) return PIGEON_ERR_ADMISSION_ENDED;

    // 1. Dial a fresh listen connection. The relay bridges a client onto
    //    it; message 1 is the first frame on the primary stream.
    pigeon_transport      tr;
    pigeon_stream_handle *primary = NULL;
    void                 *owner   = NULL;
    if (l->dial_listen(l->dial_userdata, &tr, &primary, &owner) != 0) {
        return listener_admission_ended(l) ? PIGEON_ERR_ADMISSION_ENDED : -1;
    }

    // Publish the listen transport so the admission thread can abort a
    // handshake blocked on it. If admission ended while the dial ran,
    // the abort already missed this transport: end it here.
    pthread_mutex_lock(&l->mu);
    bool ended = l->admission_ended;
    if (!ended) l->inflight = &tr;
    pthread_mutex_unlock(&l->mu);
    if (ended) {
        if (tr.abort) tr.abort(tr.userdata, PIGEON_ABORT_ERROR_CODE);
        if (l->owner_close && owner) l->owner_close(owner);
        if (l->owner_free  && owner) l->owner_free(owner);
        return PIGEON_ERR_ADMISSION_ENDED;
    }

    // 2. The session handshake, which returns a session only once the
    //    client's confirm record verified. A failed handshake tears the
    //    listen connection down and materialises no session.
    pigeon_session_handshake_args ha = {
        .identity = &l->identity,
        .lookup = l->lookup,
        .lookup_userdata = l->lookup_userdata,
        .transport = &tr,
        .primary = primary,
        .datagrams = l->datagram_count > 0 ? l->datagrams : NULL,
        .datagram_count = l->datagram_count,
    };
    pigeon_session *sess = NULL;
    int rv = pigeon_session_accept(&ha, &sess);
    pthread_mutex_lock(&l->mu);
    l->inflight = NULL;
    ended = l->admission_ended;
    pthread_mutex_unlock(&l->mu);
    if (rv != PIGEON_OK) {
        if (l->owner_close && owner) l->owner_close(owner);
        if (l->owner_free  && owner) l->owner_free(owner);
        // A handshake the admission thread cut short failed because of
        // that, not because of the client.
        return ended ? PIGEON_ERR_ADMISSION_ENDED : rv;
    }
    sess->owner       = owner;
    sess->owner_close = l->owner_close;
    sess->owner_free  = l->owner_free;
    *out_session = sess;
    return 0;
}

void pigeon_listener_close(pigeon_listener *l)
{
    if (!l) return;
    l->closed = true;
    // Stop the admission thread: closing (an owned) or aborting (a
    // borrowed) control transport fails its blocked read. Join it
    // before the transport's memory goes.
    if (l->owned_control != NULL && l->owned_control_close != NULL) {
        l->owned_control_close(l->owned_control);
    } else if (l->admit_running && l->control.abort) {
        l->control.abort(l->control.userdata, 0);
    }
    if (l->admit_running) {
        pthread_join(l->admit_thread, NULL);
        l->admit_running = false;
    }
    if (l->owned_control != NULL) {
        if (l->owned_control_free != NULL) l->owned_control_free(l->owned_control);
        l->owned_control = NULL;
    }
    if (l->dial_userdata_free != NULL && l->dial_userdata != NULL) {
        l->dial_userdata_free(l->dial_userdata);
        l->dial_userdata = NULL;
    }
    pthread_mutex_destroy(&l->mu);
    free(l);
}

// Internal hook for pigeon_register (and any other control-transport-
// owning wrapper) to park the register control transport so
// pigeon_listener_close tears it down. Not declared in the public
// header — wrappers in this library forward-declare it.
void pigeon_listener_set_owned_control(
        pigeon_listener *l,
        void *transport,
        void (*close_fn)(void *),
        void (*free_fn)(void *))
{
    if (!l) return;
    l->owned_control       = transport;
    l->owned_control_close = close_fn;
    l->owned_control_free  = free_fn;
}

// Internal hook: park a free callback for the listen-dialer's userdata
// so pigeon_listener_close releases it. Not in the public header.
void pigeon_listener_set_dial_userdata_free(
        pigeon_listener *l,
        void (*free_fn)(void *))
{
    if (!l) return;
    l->dial_userdata_free = free_fn;
}
