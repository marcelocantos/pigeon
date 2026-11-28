// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// The protocol v2 session handshake (docs/protocol-v2.md sections 6, 7,
// 10 and 14): Noise_IKpsk2 with purpose "session" on the bridged primary
// stream, the route inside message 1's encrypted payload, the responder's
// record lookup by the initiator's authenticated static key, and key
// confirmation before the responder hands out a session.

#include "pigeon/pigeon.h"
#include "pigeon/noise.h"
#include "pigeon/pairing.h"
#include "pigeon/connect.h"
#include "noise_internal.h"
#include "record_internal.h"
#include "session_internal.h"

#include <sodium.h>
#include <stdlib.h>
#include <string.h>

// Message 1's payload is RL || route (section 6.7); message 2's is empty.
#define SESSION_ROUTE_LEN_LEN    1
#define SESSION_MESSAGE1_MIN_LEN (PIGEON_NOISE_MESSAGE1_OVERHEAD + SESSION_ROUTE_LEN_LEN)
#define SESSION_MESSAGE1_MAX_LEN (SESSION_MESSAGE1_MIN_LEN + PIGEON_SESSION_ROUTE_MAX)
#define SESSION_MESSAGE2_LEN     PIGEON_NOISE_MESSAGE2_OVERHEAD
#define SESSION_PAYLOAD1_MAX     (SESSION_ROUTE_LEN_LEN + PIGEON_SESSION_ROUTE_MAX)

_Static_assert(SESSION_MESSAGE1_MIN_LEN == 97, "session message 1 is at least 97 bytes");
_Static_assert(SESSION_MESSAGE1_MAX_LEN == 225, "session message 1 is at most 225 bytes");
_Static_assert(SESSION_MESSAGE2_LEN == 48, "session message 2 is 48 bytes");
_Static_assert(PIGEON_SESSION_ROUTE_MAX == PIGEON_RECORD_ROUTE_MAX, "one route limit");

// Every handshake frame fits; a larger one is refused by the transport
// (which never allocates more) and fails the handshake.
#define HS_FRAME_CAP SESSION_MESSAGE1_MAX_LEN

// Prologue (section 6.3): "pigeon/v2" || "session" || InstanceID(responder).
static const char k_session_prologue_version[] = "pigeon/v2";
static const char k_session_prologue_purpose[] = "session";
#define SESSION_PROLOGUE_LEN \
    (sizeof(k_session_prologue_version) - 1 + sizeof(k_session_prologue_purpose) - 1 + PIGEON_INSTANCE_ID_LEN)

typedef enum {
    HS_INITIATOR_START,
    HS_INITIATOR_SENT_MESSAGE1,
    HS_RESPONDER_START,
    HS_RESPONDER_SENT_MESSAGE2,
    HS_DONE, // a session was built, or the handshake failed
} hs_state;

struct pigeon_session_handshake {
    hs_state                state;
    bool                    initiator;
    pigeon_noise_handshake *noise;

    pigeon_transport        transport;
    pigeon_stream_handle   *primary;
    pigeon_dgchannel_def    datagrams[PIGEON_MAX_DATAGRAM_CHANNELS];
    size_t                  datagram_count;

    uint8_t                 local_static[PIGEON_NOISE_KEY_LEN];
    uint8_t                 psk[PIGEON_NOISE_PSK_LEN]; // initiator: from the record
    char                    route[PIGEON_SESSION_ROUTE_MAX + 1];
    size_t                  route_len;

    pigeon_pairing_lookup_fn lookup;
    void                    *lookup_userdata;

    pigeon_noise_result    *result; // after message 2
};

// Arms (timeout_ms > 0) or clears (0) the transport's read deadline,
// when it has one (section 14).
static void hs_deadline(pigeon_session_handshake *hs, uint32_t timeout_ms, unsigned flags)
{
    if (hs->transport.set_read_deadline) {
        (void)hs->transport.set_read_deadline(hs->transport.userdata, timeout_ms, flags);
    }
}

// Ends the handshake: wipes every secret it holds. Returns rv.
static int hs_end(pigeon_session_handshake *hs, int rv)
{
    hs->state = HS_DONE;
    pigeon_noise_handshake_free(hs->noise);
    hs->noise = NULL;
    pigeon_noise_result_free(hs->result);
    hs->result = NULL;
    sodium_memzero(hs->psk, sizeof(hs->psk));
    return rv;
}

// A failed handshake aborts (section 14): it ends, and the connection
// is closed with application error 0x1 so the peer learns nothing more.
static int hs_fail(pigeon_session_handshake *hs, int rv)
{
    hs_deadline(hs, 0, 0);
    if (hs->transport.abort) hs->transport.abort(hs->transport.userdata, PIGEON_ABORT_ERROR_CODE);
    return hs_end(hs, rv);
}

// A route is 0..128 bytes of UTF-8 with no 0x00 byte (section 6.7).
static bool route_valid(const char *route, size_t len)
{
    if (len > PIGEON_SESSION_ROUTE_MAX) return false;
    if (len == 0) return true;
    if (memchr(route, 0x00, len) != NULL) return false;
    return pigeon_record_utf8_valid((const uint8_t *)route, len);
}

static bool datagram_args_valid(const pigeon_session_handshake_args *a)
{
    return a->datagram_count <= PIGEON_MAX_DATAGRAM_CHANNELS &&
           (a->datagram_count == 0 || a->datagrams != NULL);
}

static int hs_alloc(const pigeon_session_handshake_args *a, bool initiator,
                    pigeon_session_handshake **out)
{
    pigeon_session_handshake *hs = (pigeon_session_handshake *)calloc(1, sizeof(*hs));
    if (!hs) return PIGEON_ERR;
    hs->initiator = initiator;
    hs->transport = *a->transport;
    hs->primary = a->primary;
    for (size_t i = 0; i < a->datagram_count; i++) hs->datagrams[i] = a->datagrams[i];
    hs->datagram_count = a->datagram_count;
    memcpy(hs->local_static, a->identity->public_key, PIGEON_NOISE_KEY_LEN);
    *out = hs;
    return PIGEON_OK;
}

static size_t session_prologue(const char instance_id[PIGEON_INSTANCE_ID_LEN + 1],
                               uint8_t out[SESSION_PROLOGUE_LEN])
{
    size_t off = 0;
    memcpy(out + off, k_session_prologue_version, sizeof(k_session_prologue_version) - 1);
    off += sizeof(k_session_prologue_version) - 1;
    memcpy(out + off, k_session_prologue_purpose, sizeof(k_session_prologue_purpose) - 1);
    off += sizeof(k_session_prologue_purpose) - 1;
    memcpy(out + off, instance_id, PIGEON_INSTANCE_ID_LEN);
    return off + PIGEON_INSTANCE_ID_LEN;
}

static bool common_args_valid(const pigeon_session_handshake_args *a)
{
    return a && a->identity && a->identity->dh && a->transport && a->primary &&
           a->transport->send_on_stream && a->transport->recv_on_stream &&
           datagram_args_valid(a);
}

int pigeon_session_handshake_initiator_new(const pigeon_session_handshake_args *a,
                                           pigeon_session_handshake **out)
{
    if (!out) return PIGEON_ERR;
    *out = NULL;
    if (!common_args_valid(a) || !a->record) return PIGEON_ERR;
    const pigeon_pairing_record *rec = a->record;
    if (rec->role != PIGEON_PAIRING_ROLE_INITIATOR) return PIGEON_ERR;
    if (sodium_memcmp(rec->local_static_public, a->identity->public_key, PIGEON_NOISE_KEY_LEN) != 0) {
        return PIGEON_ERR;
    }
    const char *route = a->route ? a->route : "";
    size_t route_len = strnlen(route, PIGEON_SESSION_ROUTE_MAX + 1);
    if (!route_valid(route, route_len)) return PIGEON_ERR;
    if (sodium_init() < 0) return PIGEON_ERR;

    // The relay instance ID in the prologue is InstanceID(responder static
    // key), computed from the record's key, not taken from its ID field.
    char responder_id[PIGEON_INSTANCE_ID_LEN + 1];
    if (pigeon_instance_id_from_public_key(rec->peer_static_public, responder_id,
                                           sizeof(responder_id)) != 0) {
        return PIGEON_ERR;
    }
    pigeon_session_handshake *hs = NULL;
    if (hs_alloc(a, true, &hs) != PIGEON_OK) return PIGEON_ERR;
    memcpy(hs->psk, rec->pairing_secret, PIGEON_NOISE_PSK_LEN);
    memcpy(hs->route, route, route_len);
    hs->route[route_len] = '\0';
    hs->route_len = route_len;

    uint8_t prologue[SESSION_PROLOGUE_LEN];
    size_t prologue_len = session_prologue(responder_id, prologue);
    if (pigeon_noise_initiator_new_with_static(&hs->noise, a->identity, rec->peer_static_public,
                                               prologue, prologue_len) != PIGEON_NOISE_OK) {
        pigeon_session_handshake_free(hs);
        return PIGEON_ERR;
    }
    hs->state = HS_INITIATOR_START;
    *out = hs;
    return PIGEON_OK;
}

int pigeon_session_handshake_responder_new(const pigeon_session_handshake_args *a,
                                           pigeon_session_handshake **out)
{
    if (!out) return PIGEON_ERR;
    *out = NULL;
    if (!common_args_valid(a) || !a->lookup) return PIGEON_ERR;
    if (sodium_init() < 0) return PIGEON_ERR;

    char own_id[PIGEON_INSTANCE_ID_LEN + 1];
    if (pigeon_instance_id_from_public_key(a->identity->public_key, own_id, sizeof(own_id)) != 0) {
        return PIGEON_ERR;
    }
    pigeon_session_handshake *hs = NULL;
    if (hs_alloc(a, false, &hs) != PIGEON_OK) return PIGEON_ERR;
    hs->lookup = a->lookup;
    hs->lookup_userdata = a->lookup_userdata;

    uint8_t prologue[SESSION_PROLOGUE_LEN];
    size_t prologue_len = session_prologue(own_id, prologue);
    if (pigeon_noise_responder_new_with_static(&hs->noise, a->identity,
                                               prologue, prologue_len) != PIGEON_NOISE_OK) {
        pigeon_session_handshake_free(hs);
        return PIGEON_ERR;
    }
    hs->state = HS_RESPONDER_START;
    *out = hs;
    return PIGEON_OK;
}

static int hs_send(pigeon_session_handshake *hs, const uint8_t *frame, size_t len)
{
    return hs->transport.send_on_stream(hs->transport.userdata, hs->primary, frame, len) == 0
               ? PIGEON_OK : PIGEON_ERR;
}

// Reads one frame. Any transport failure, a clean end of stream, or a
// frame over HS_FRAME_CAP fails the handshake; the deadline passing is
// PIGEON_ERR_TIMEOUT.
static int hs_recv(pigeon_session_handshake *hs, uint8_t frame[HS_FRAME_CAP], size_t *len)
{
    int rv = hs->transport.recv_on_stream(hs->transport.userdata, hs->primary,
                                          frame, HS_FRAME_CAP, len);
    if (rv == PIGEON_TRANSPORT_TIMEOUT) return PIGEON_ERR_TIMEOUT;
    return rv == 0 ? PIGEON_OK : PIGEON_ERR_HANDSHAKE;
}

int pigeon_session_handshake_write_message1(pigeon_session_handshake *hs)
{
    if (!hs) return PIGEON_ERR;
    if (hs->state != HS_INITIATOR_START) return PIGEON_ERR_STATE;

    uint8_t payload[SESSION_PAYLOAD1_MAX];
    payload[0] = (uint8_t)hs->route_len;
    memcpy(payload + SESSION_ROUTE_LEN_LEN, hs->route, hs->route_len);
    size_t payload_len = SESSION_ROUTE_LEN_LEN + hs->route_len;

    uint8_t msg[SESSION_MESSAGE1_MAX_LEN];
    size_t n = 0;
    int nrv = pigeon_noise_write_message1(hs->noise, payload, payload_len, msg, sizeof(msg), &n);
    sodium_memzero(payload, sizeof(payload));
    if (nrv != PIGEON_NOISE_OK || n != PIGEON_NOISE_MESSAGE1_OVERHEAD + payload_len) {
        return hs_fail(hs, PIGEON_ERR_HANDSHAKE);
    }
    // The initiator's deadline runs from the relay's "ok", which the
    // caller read just before this (section 14).
    hs_deadline(hs, PIGEON_SESSION_DEADLINE_MS, 0);
    if (hs_send(hs, msg, n) != PIGEON_OK) return hs_fail(hs, PIGEON_ERR);
    hs->state = HS_INITIATOR_SENT_MESSAGE1;
    return PIGEON_OK;
}

// Checks the record the lookup returned against the initiator's
// authenticated key and this side's identity (section 10, step 3).
static bool lookup_record_matches(const pigeon_session_handshake *hs,
                                  const pigeon_pairing_record *rec,
                                  const uint8_t rs[PIGEON_NOISE_KEY_LEN])
{
    return rec->role == PIGEON_PAIRING_ROLE_RESPONDER &&
           sodium_memcmp(rec->peer_static_public, rs, PIGEON_NOISE_KEY_LEN) == 0 &&
           sodium_memcmp(rec->local_static_public, hs->local_static, PIGEON_NOISE_KEY_LEN) == 0;
}

int pigeon_session_handshake_read_message1(pigeon_session_handshake *hs)
{
    if (!hs) return PIGEON_ERR;
    if (hs->state != HS_RESPONDER_START) return PIGEON_ERR_STATE;

    // The relay does not signal a match, so the responder's deadline
    // runs from the first byte it reads (section 14).
    hs_deadline(hs, PIGEON_SESSION_DEADLINE_MS, PIGEON_TRANSPORT_DEADLINE_FROM_FIRST_BYTE);
    uint8_t frame[HS_FRAME_CAP];
    size_t n = 0;
    int rv = hs_recv(hs, frame, &n);
    if (rv != PIGEON_OK) return hs_fail(hs, rv);
    // The exact length is checked before any DH (section 6.7).
    if (n < SESSION_MESSAGE1_MIN_LEN || n > SESSION_MESSAGE1_MAX_LEN) {
        return hs_fail(hs, PIGEON_ERR_HANDSHAKE);
    }

    uint8_t payload[SESSION_PAYLOAD1_MAX];
    size_t payload_len = 0;
    uint8_t rs[PIGEON_NOISE_KEY_LEN];
    if (pigeon_noise_read_message1(hs->noise, frame, n, payload, sizeof(payload),
                                   &payload_len) != PIGEON_NOISE_OK ||
        pigeon_noise_remote_static(hs->noise, rs) != PIGEON_NOISE_OK) {
        sodium_memzero(payload, sizeof(payload));
        return hs_fail(hs, PIGEON_ERR_HANDSHAKE);
    }
    // RL || route, with nothing after it.
    size_t route_len = payload_len >= SESSION_ROUTE_LEN_LEN ? payload[0] : 0;
    if (payload_len < SESSION_ROUTE_LEN_LEN ||
        payload_len != SESSION_ROUTE_LEN_LEN + route_len ||
        !route_valid((const char *)payload + SESSION_ROUTE_LEN_LEN, route_len)) {
        sodium_memzero(payload, sizeof(payload));
        return hs_fail(hs, PIGEON_ERR_HANDSHAKE);
    }
    memcpy(hs->route, payload + SESSION_ROUTE_LEN_LEN, route_len);
    hs->route[route_len] = '\0';
    hs->route_len = route_len;
    sodium_memzero(payload, sizeof(payload));

    // The record is found by the authenticated static key, never by a
    // wire-supplied ID (section 10). No record: abort, and tell the peer
    // nothing (section 14).
    pigeon_pairing_record rec;
    memset(&rec, 0, sizeof(rec));
    bool found = hs->lookup(hs->lookup_userdata, rs, &rec) == 0 &&
                 lookup_record_matches(hs, &rec, rs);
    if (found) memcpy(hs->psk, rec.pairing_secret, PIGEON_NOISE_PSK_LEN);
    pigeon_pairing_record_wipe(&rec);
    if (!found) return hs_fail(hs, PIGEON_ERR_UNKNOWN_PEER);

    uint8_t msg[SESSION_MESSAGE2_LEN];
    int nrv = pigeon_noise_write_message2(hs->noise, hs->psk, NULL, 0, msg, sizeof(msg), &n);
    sodium_memzero(hs->psk, sizeof(hs->psk));
    if (nrv != PIGEON_NOISE_OK || n != SESSION_MESSAGE2_LEN) return hs_fail(hs, PIGEON_ERR_HANDSHAKE);
    if (pigeon_noise_handshake_finish(hs->noise, &hs->result) != PIGEON_NOISE_OK) {
        return hs_fail(hs, PIGEON_ERR_HANDSHAKE);
    }
    pigeon_noise_handshake_free(hs->noise);
    hs->noise = NULL;
    if (hs_send(hs, msg, n) != PIGEON_OK) return hs_fail(hs, PIGEON_ERR);
    hs->state = HS_RESPONDER_SENT_MESSAGE2;
    return PIGEON_OK;
}

// Builds the session from the finished handshake: the initiator's sends
// the confirm record, the responder's waits for it to verify (section 7).
static int hs_build_session(pigeon_session_handshake *hs, pigeon_session **out)
{
    pigeon_session_args sa = {
        .handshake = hs->result,
        .transport = &hs->transport,
        .primary = hs->primary,
        .datagrams = hs->datagram_count > 0 ? hs->datagrams : NULL,
        .datagram_count = hs->datagram_count,
    };
    pigeon_session *s = NULL;
    int rv = pigeon_session_new(&sa, &s);
    if (rv != PIGEON_OK) {
        // The responder's failed key confirmation is a handshake failure.
        if (!hs->initiator && rv != PIGEON_ERR_TIMEOUT) rv = PIGEON_ERR_HANDSHAKE;
        return hs_fail(hs, rv);
    }
    pigeon_session_set_route(s, hs->route, hs->route_len);
    hs_deadline(hs, 0, 0); // the handshake is done: the session has no deadline
    hs_end(hs, PIGEON_OK); // wipes what the handshake still holds
    *out = s;
    return PIGEON_OK;
}

int pigeon_session_handshake_read_message2(pigeon_session_handshake *hs, pigeon_session **out)
{
    if (!hs || !out) return PIGEON_ERR;
    *out = NULL;
    if (hs->state != HS_INITIATOR_SENT_MESSAGE1) return PIGEON_ERR_STATE;

    uint8_t frame[HS_FRAME_CAP];
    size_t n = 0;
    int rv = hs_recv(hs, frame, &n);
    if (rv != PIGEON_OK) return hs_fail(hs, rv);
    if (n != SESSION_MESSAGE2_LEN) return hs_fail(hs, PIGEON_ERR_HANDSHAKE);

    size_t payload_len = 0;
    int nrv = pigeon_noise_read_message2(hs->noise, hs->psk, frame, n, NULL, 0, &payload_len);
    sodium_memzero(hs->psk, sizeof(hs->psk));
    if (nrv != PIGEON_NOISE_OK || payload_len != 0) return hs_fail(hs, PIGEON_ERR_HANDSHAKE);
    if (pigeon_noise_handshake_finish(hs->noise, &hs->result) != PIGEON_NOISE_OK) {
        return hs_fail(hs, PIGEON_ERR_HANDSHAKE);
    }
    pigeon_noise_handshake_free(hs->noise);
    hs->noise = NULL;
    return hs_build_session(hs, out);
}

int pigeon_session_handshake_read_confirm(pigeon_session_handshake *hs, pigeon_session **out)
{
    if (!hs || !out) return PIGEON_ERR;
    *out = NULL;
    if (hs->state != HS_RESPONDER_SENT_MESSAGE2) return PIGEON_ERR_STATE;
    return hs_build_session(hs, out);
}

void pigeon_session_handshake_free(pigeon_session_handshake *hs)
{
    if (!hs) return;
    pigeon_noise_handshake_free(hs->noise);
    pigeon_noise_result_free(hs->result);
    sodium_memzero(hs, sizeof(*hs));
    free(hs);
}

int pigeon_session_connect(const pigeon_session_handshake_args *args, pigeon_session **out)
{
    if (!out) return PIGEON_ERR;
    *out = NULL;
    pigeon_session_handshake *hs = NULL;
    int rv = pigeon_session_handshake_initiator_new(args, &hs);
    if (rv == PIGEON_OK) rv = pigeon_session_handshake_write_message1(hs);
    if (rv == PIGEON_OK) rv = pigeon_session_handshake_read_message2(hs, out);
    pigeon_session_handshake_free(hs);
    return rv;
}

int pigeon_session_accept(const pigeon_session_handshake_args *args, pigeon_session **out)
{
    if (!out) return PIGEON_ERR;
    *out = NULL;
    pigeon_session_handshake *hs = NULL;
    int rv = pigeon_session_handshake_responder_new(args, &hs);
    if (rv == PIGEON_OK) rv = pigeon_session_handshake_read_message1(hs);
    if (rv == PIGEON_OK) rv = pigeon_session_handshake_read_confirm(hs, out);
    pigeon_session_handshake_free(hs);
    return rv;
}
