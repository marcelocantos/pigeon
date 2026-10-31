// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Activation drives the session.yaml pairing-phase auth states
// (Paired -> AuthCheck -> SessionActive on the backend; Reconnect ->
// SendAuth -> SessionActive on the client) on a per-client
// SessionMachine. The machine instance is exclusive to this client
// connection -- no shared state between clients on the backend side.
//
// The exchange is two messages on the relay's primary stream,
// immediately after the stream-name binding header:
//
//	client  -> backend: auth_request{device_id}
//	backend -> client:  auth_ok{ok, reason?}
//
// Both messages are sent via the transport's send_on_stream /
// recv_on_stream callbacks (which handle the 4-byte big-endian
// length prefix). The wire format below is byte-for-byte identical
// to the Go-side activation.go shipped under T39.1.

#ifndef PIGEON_ACTIVATION_H
#define PIGEON_ACTIVATION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// We deliberately do NOT #include "pigeon.h" or "session_gen.h" here.
// Activation's API surface only needs opaque pointers, so keep this
// header dependency-light — implementation files include the right
// generated headers for their TU.

#ifdef __cplusplus
extern "C" {
#endif

// Opaque type aliases. The driver functions take void* for the
// machine arguments so this header doesn't need to include
// session_gen.h. Caller passes a real `pigeon_backend_machine *` /
// `pigeon_client_machine *` (zero-initialised); activation.c casts
// internally. Same shape for the transport / stream / pairing-
// record types defined in pigeon.h.

// --- Wire constants (mirror activation.go) ---

// authMsgTagAuthRequest tags an auth_request payload.
#define PIGEON_AUTH_MSG_TAG_AUTH_REQUEST ((uint8_t)0x01)
// authMsgTagAuthOk tags an auth_ok payload.
#define PIGEON_AUTH_MSG_TAG_AUTH_OK      ((uint8_t)0x02)
// authOkAccepted is the ok flag value for an accepted activation.
#define PIGEON_AUTH_OK_ACCEPTED          ((uint8_t)0x01)
// authOkRejected is the ok flag value for a rejected activation
// (carries a reason string).
#define PIGEON_AUTH_OK_REJECTED          ((uint8_t)0x00)

// PIGEON_AUTH_MAX_DEVICE_ID is a hard cap on the device-id string we
// accept on the wire. Mirrors the Go side's implicit bound (device
// IDs in pigeon are 32-byte hex strings = 64 chars + NUL).
#define PIGEON_AUTH_MAX_DEVICE_ID 128

// PIGEON_AUTH_MAX_REASON is a hard cap on the reason string in a
// rejected auth_ok. Keeps wire decode bounded.
#define PIGEON_AUTH_MAX_REASON    256

// PIGEON_AUTH_NONCE_LEN is the length of the fresh per-session nonce the
// client mints and carries in auth_request. Both sides fold it into the
// session-key HKDF info so that concurrent or reconnecting sessions under
// one PairingRecord derive distinct AEAD keys (🎯T44.1). Client-contributed
// only: auth_ok carries no nonce.
#define PIGEON_AUTH_NONCE_LEN     16

// PIGEON_AUTH_MAX_ROUTE bounds the optional route sub-address a client
// declares in auth_request to select a service under a multi-service node
// (🎯T44.2). An empty route selects the node's default / control service.
// The relay never sees the route — it rides the end-to-end activation
// handshake, not the relay greeting.
#define PIGEON_AUTH_MAX_ROUTE     128

// --- Wire encoders / decoders ---

// pigeon_encode_auth_request builds the binary payload for the client's
// auth_request message:
//   [tag][uvarint device-id len][device-id][PIGEON_AUTH_NONCE_LEN nonce]
//   [uvarint route len][route].
// `nonce` must point to PIGEON_AUTH_NONCE_LEN bytes. `route` is a
// NUL-terminated sub-address (may be "" for the default service). Returns
// the encoded length on success, or -1 if buf_len is too small.
int pigeon_encode_auth_request(const char *device_id,
                               const uint8_t *nonce,
                               const char *route,
                               uint8_t *buf, size_t buf_len);

// pigeon_decode_auth_request parses an auth_request payload, copies the
// device ID (NUL-terminated) into out_device_id, copies the
// PIGEON_AUTH_NONCE_LEN-byte session nonce into out_nonce, and copies the
// NUL-terminated route into out_route (out_route_cap bytes). Returns 0 on
// success, -1 on malformed payload or oversized device id / route.
int pigeon_decode_auth_request(const uint8_t *payload, size_t payload_len,
                               char *out_device_id, size_t out_cap,
                               uint8_t *out_nonce,
                               char *out_route, size_t out_route_cap);

// pigeon_encode_auth_ok builds the binary payload for the backend's
// auth_ok reply. ok=true: [tag][0x01]; ok=false: [tag][0x00][uvarint
// reason len][reason]. Returns encoded length or -1 on overflow.
int pigeon_encode_auth_ok(bool ok, const char *reason,
                          uint8_t *buf, size_t buf_len);

// pigeon_decode_auth_ok parses an auth_ok payload. Sets *out_ok and
// (on rejection) copies the reason into out_reason. Returns 0 on
// success, -1 on malformed payload.
int pigeon_decode_auth_ok(const uint8_t *payload, size_t payload_len,
                          bool *out_ok,
                          char *out_reason, size_t out_reason_cap);

// --- Auth nonce lifetime (backend used-set) ---

// PIGEON_AUTH_USED_NONCE_MAX is the maximum consumed auth nonces tracked
// per pigeon_auth_nonce_store (matches bounded TLC SessionEnrollment slice;
// intentionally small — not a sustained-traffic window size).
//
// Semantics (fail-closed, no eviction):
//   - Each successful verify_device atomically records one wire nonce.
//   - When used_count == PIGEON_AUTH_USED_NONCE_MAX, further activations
//     on this store fail (recv may succeed for a fresh nonce, verify rejects).
//   - Used entries are never evicted, so replay protection is not silently
//     weakened by dropping old nonces.
//   - A long-lived backend instance therefore needs a fresh store when the
//     cap is reached (e.g. pigeon_listener_close + re-register, or a new
//     listener). Raising this constant without an eviction/TTL policy would
//     only postpone the same permanent denial once the table fills.
#define PIGEON_AUTH_USED_NONCE_MAX 32

typedef struct pigeon_auth_nonce_store pigeon_auth_nonce_store;

struct pigeon_auth_nonce_store {
    uint8_t used[PIGEON_AUTH_USED_NONCE_MAX][PIGEON_AUTH_NONCE_LEN];
    size_t  used_count;
    void   *lock; // opaque pthread_mutex_t; NULL before init
};

void pigeon_auth_nonce_store_init(pigeon_auth_nonce_store *store);
void pigeon_auth_nonce_store_destroy(pigeon_auth_nonce_store *store);

// --- Per-side drive helpers ---

// pigeon_resolve_device_fn is invoked by pigeon_run_backend_activation
// to look up a connecting client's PairingRecord by its device ID.
// The callback owns the record memory; the activation driver only
// reads it for the duration of the call.
//
// Return values: 0 on success (out_record populated), -1 if the
// device is unknown or the lookup fails. Mirrors Go's
// runBackendActivation's `resolve(deviceID) (*crypto.PairingRecord,
// error)` shape.
// out_record is a `pigeon_pairing_record *` (cast from void *). The
// callback writes the resolved record into *out_record.
typedef int (*pigeon_resolve_device_fn)(void *userdata,
                                        const char *device_id,
                                        void *out_record);

// pigeon_run_backend_activation drives the backend's per-client
// SessionMachine through Paired -> AuthCheck -> SessionActive on a
// valid auth_request, or Paired -> AuthCheck -> Idle on an unknown
// device.
//
// Reads the auth_request from `stream`, looks up the PairingRecord
// via `resolve`, writes the auth_ok reply, populates `out_machine`
// with the post-activation backend machine state, copies the
// resolved device ID into `out_device_id`, and (on success) writes
// the looked-up PairingRecord into `out_record`.
//
// Returns 0 on success. Returns -1 on wire / transition failure
// (out_device_id empty); returns 1 when the device ID was decoded
// but the lookup rejected the client (out_device_id populated, no
// record). Mirrors Go's runBackendActivation's tri-valued return.
// transport / stream / out_machine / out_record are all opaque
// pointer types here — see the comment block above. Pass real
// pigeon_transport* / pigeon_stream_handle* / pigeon_backend_machine*
// / pigeon_pairing_record* values (cast happens internally).
//
// On success (return 0), out_nonce receives the PIGEON_AUTH_NONCE_LEN-byte
// session nonce decoded from the client's auth_request; the caller folds it
// into session-key derivation (🎯T44.1). out_nonce must point to at least
// PIGEON_AUTH_NONCE_LEN bytes; it is untouched on the -1/1 paths.
//
// out_route (out_route_cap bytes) receives the NUL-terminated route
// sub-address the client declared (🎯T44.2); it is "" for the default
// service. Populated on the 0 and 1 paths (decoded before the auth
// decision), emptied on wire-decode failure. Pass NULL/0 to ignore.
//
// nonce_store holds consumed auth nonces for replay rejection across
// repeated auth_request handling on this backend instance. Pass NULL
// to use an ephemeral store scoped to this call only (no cross-call replay
// protection). Production backends should pass a persistent store per
// device or per listener context.
int pigeon_run_backend_activation(const void *transport,
                                  void *stream,
                                  pigeon_resolve_device_fn resolve,
                                  void *resolve_userdata,
                                  void *out_machine,
                                  char *out_device_id, size_t out_device_id_cap,
                                  void *out_record,
                                  uint8_t *out_nonce,
                                  char *out_route, size_t out_route_cap,
                                  pigeon_auth_nonce_store *nonce_store);

// pigeon_run_client_activation drives the client's per-client
// SessionMachine through Reconnect -> SendAuth -> SessionActive.
// Mints a fresh PIGEON_AUTH_NONCE_LEN-byte session nonce, writes
// auth_request{device_id, nonce, route} to `stream`, reads the auth_ok
// reply, and on acceptance populates `out_machine`. `route` is a
// NUL-terminated sub-address selecting a service under the peer node
// (🎯T44.2); pass "" or NULL for the default service. On rejection returns
// -1 and (if out_reason is non-NULL) copies the backend's reason into
// out_reason.
//
// On success (return 0), out_nonce receives the minted session nonce; the
// caller folds it into session-key derivation (🎯T44.1). out_nonce must
// point to at least PIGEON_AUTH_NONCE_LEN bytes.
//
// Returns 0 on success, -1 on transport / decode / rejection.
int pigeon_run_client_activation(const void *transport,
                                 void *stream,
                                 const char *device_id,
                                 const char *route,
                                 void *out_machine,
                                 char *out_reason, size_t out_reason_cap,
                                 uint8_t *out_nonce);

#ifdef __cplusplus
}
#endif

#endif // PIGEON_ACTIVATION_H
