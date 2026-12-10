// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build csdke2e

// Package csdke2e holds the cgo-driven end-to-end tests for the C
// SDK against an in-process Go relay (🎯T32.4).
//
// Build tag: this package only compiles when -tags csdke2e is in
// effect. The default Go build skips it because the link line
// requires the vendored ngtcp2 + OpenSSL static libraries (built by
// `make build-vendor-deps`), which most callers (and `go test ./...`
// inside `make bullseye`) do not have on hand.
//
// Build / test invocation:
//
//	make test-c-ngtcp2          # bullseye-friendly entry point
//
// The Makefile target builds the vendored deps if needed, then runs
//
//	go test -count=1 -tags csdke2e ./c/test/csdke2e/
//
// with the cgo CFLAGS / LDFLAGS picking up the static libs.
package csdke2e

// #cgo CFLAGS: -I${SRCDIR}/../../../dist
// #cgo CFLAGS: -I${SRCDIR}/../../../c/include
// #cgo CFLAGS: -I${SRCDIR}/../../../c/src
// #cgo CFLAGS: -I${SRCDIR}/../../../c/vendor/build/include
// #cgo CFLAGS: -DPIGEON_CRYPTO_LIBSODIUM
// #cgo CFLAGS: -DCSDKE2E_BUILD
// #cgo LDFLAGS: ${SRCDIR}/../../../c/vendor/build/lib/libngtcp2_crypto_ossl.a
// #cgo LDFLAGS: ${SRCDIR}/../../../c/vendor/build/lib/libngtcp2.a
// #cgo LDFLAGS: ${SRCDIR}/../../../c/vendor/build/lib/libssl.a
// #cgo LDFLAGS: ${SRCDIR}/../../../c/vendor/build/lib/libcrypto.a
// #cgo LDFLAGS: ${SRCDIR}/../../../c/vendor/build/lib/libsodium.a
// #cgo LDFLAGS: -lpthread
// #cgo darwin LDFLAGS: -framework Security -framework CoreFoundation
//
// // The record-lookup trampoline (csdke2eLookupTrampoline below) is
// // exported from Go; the C lookup function pointer needs a stable name.
// #include <stdlib.h>
// #include <stdint.h>
// #include <stddef.h>
// #include "pigeon.h"
// #include "pigeon/ngtcp2_transport.h"
//
// // csdke2e_pigeon.c: the relay certificate C dials trust (🎯T72.2).
// extern const char *csdke2e_ca_pem;
// extern void csdke2e_set_ca_pem(const char *pem);
// extern int csdke2e_dial(const char *host, const char *port, int role, const char *instance_id,
//                         const char *token, const char *ca_pem, int insecure,
//                         char *err, size_t err_cap);
//
// extern int csdke2e_dial_proof(const char *host, const char *port, int role,
//                               const char *instance_id, const pigeon_keypair *identity,
//                               char *err, size_t err_cap);
//
// extern int csdke2eLookupTrampoline(void *userdata, uint8_t *peer_static, pigeon_pairing_record *out);
//
// // csdke2e_pigeon.c: a client that sends message 1 and goes silent.
// extern pigeon_ngtcp2_transport *csdke2e_connect_silent(const char *host, const char *port,
//                                                        const pigeon_keypair *id,
//                                                        const pigeon_pairing_record *rec);
// extern void csdke2e_silent_close(pigeon_ngtcp2_transport *t);
//
// // csdke2e_pigeon.c: service a session's connection while the Go side
// // waits; whether it is still up.
// extern int csdke2e_session_drive(pigeon_session *s, int ms);
// extern int csdke2e_session_alive(pigeon_session *s);
//
// // Args built on the C stack: a Go-allocated struct would hold Go
// // pointers, which cgo forbids.
// // ca_pem NULL leaves pigeon_register's default: the platform's roots.
// static int csdke2e_register(const char *host, const char *port, const char *instance_id,
//                             const pigeon_keypair *identity, void *lookup_udata,
//                             const pigeon_dgchannel_def *dgs, size_t n, const char *ca_pem,
//                             pigeon_listener **out, char *out_id, size_t out_id_cap) {
//     pigeon_register_args a = {
//         .relay_host = host, .relay_port = port, .instance_id = instance_id,
//         .identity = identity, .tls = { .ca_pem = ca_pem },
//         .lookup = (pigeon_pairing_lookup_fn)csdke2eLookupTrampoline,
//         .lookup_userdata = lookup_udata,
//         .datagrams = dgs, .datagram_count = n,
//     };
//     return pigeon_register(&a, out, out_id, out_id_cap);
// }
//
// // pigeon_connect; lan_wait_ms > 0 turns on the LAN upgrade (🎯T94).
// static int csdke2e_connect_lan(const char *host, const char *port, const pigeon_keypair *identity,
//                                const pigeon_pairing_record *record, const char *route,
//                                const pigeon_dgchannel_def *dgs, size_t n, const char *ca_pem,
//                                int lan_wait_ms, int lan_timeout_ms, pigeon_connection **out) {
//     pigeon_connect_args a = {
//         .relay_host = host, .relay_port = port, .identity = identity,
//         .record = record, .route = route, .datagrams = dgs, .datagram_count = n,
//         .tls = { .ca_pem = ca_pem },
//         .lan_wait_ms = lan_wait_ms, .lan_timeout_ms = lan_timeout_ms,
//     };
//     return pigeon_connect(&a, out);
// }
import "C"

import (
	"crypto/ecdh"
	"crypto/subtle"
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"runtime/cgo"
	"sync"
	"time"
	"unsafe"

	"github.com/marcelocantos/pigeon/crypto"
)

// --- relay certificate trust (🎯T72.2) ---

// trustedRelayPEM is the certificate every C dial here trusts by default:
// the shared test relay certificate (testRelayCert), set by
// trustRelayCert before the first dial.
var trustedRelayPEM string

// trustRelayCert makes pem the certificate the C dials trust, for the
// csdke2e_pigeon.c helpers as well as registerBackend / connectClient.
func trustRelayCert(pem string) {
	trustedRelayPEM = pem
	c := C.CString(pem)
	defer C.free(unsafe.Pointer(c))
	C.csdke2e_set_ca_pem(c)
}

// cStringOrNil is C.CString, or NULL for "". C.free(NULL) is a no-op.
func cStringOrNil(s string) *C.char {
	if s == "" {
		return nil
	}
	return C.CString(s)
}

// Transport roles for dialC.
const (
	roleConnect  = int(C.PIGEON_ROLE_CONNECT)
	roleRegister = int(C.PIGEON_ROLE_REGISTER)
	roleListen   = int(C.PIGEON_ROLE_LISTEN)
)

// dialC dials one raw C transport (REGISTER with a relay-assigned ID, or
// CONNECT to instanceID) trusting caPEM ("" = the platform's roots, the
// default), or with verification off if insecure. It returns nil once
// the dial completed, greeting and ack included, or the transport's
// last_error.
func dialC(host, port string, role int, instanceID, token, caPEM string, insecure bool) error {
	cHost, cPort := C.CString(host), C.CString(port)
	defer C.free(unsafe.Pointer(cHost))
	defer C.free(unsafe.Pointer(cPort))
	cID, cTok, cCA := cStringOrNil(instanceID), cStringOrNil(token), cStringOrNil(caPEM)
	defer C.free(unsafe.Pointer(cID))
	defer C.free(unsafe.Pointer(cTok))
	defer C.free(unsafe.Pointer(cCA))
	ins := C.int(0)
	if insecure {
		ins = 1
	}
	var msg [256]C.char
	if C.csdke2e_dial(cHost, cPort, C.int(role), cID, cTok, cCA, ins, &msg[0], C.size_t(len(msg))) != 0 {
		return errors.New(C.GoString(&msg[0]))
	}
	return nil
}

// dialCProof dials one raw C REGISTER or LISTEN transport on instanceID
// (whose keypair newIdentity recorded), answering the relay's ownership
// challenge with a key proof, and trusting the shared test relay
// certificate. It returns nil once the relay acked.
func dialCProof(host, port string, role int, instanceID string) error {
	v, ok := identityKeys.Load(instanceID)
	if !ok {
		return fmt.Errorf("no keypair recorded for %s", instanceID)
	}
	kp := v.(C.pigeon_keypair)
	defer C.pigeon_secure_zero(unsafe.Pointer(&kp), C.sizeof_pigeon_keypair)
	cHost, cPort, cID := C.CString(host), C.CString(port), C.CString(instanceID)
	defer C.free(unsafe.Pointer(cHost))
	defer C.free(unsafe.Pointer(cPort))
	defer C.free(unsafe.Pointer(cID))
	var msg [256]C.char
	if C.csdke2e_dial_proof(cHost, cPort, C.int(role), cID, &kp, &msg[0], C.size_t(len(msg))) != 0 {
		return errors.New(C.GoString(&msg[0]))
	}
	return nil
}

// --- identities (🎯T73.10, 🎯T73.4) ---

// identityKeys maps an instance ID to its X25519 keypair, which the C
// SDK's pigeon_register (relay ownership proof and handshake static key)
// and pigeon_connect (handshake static key) take. Populated by
// newIdentity; crypto.Identity itself never exposes the key.
var identityKeys sync.Map // string → C.pigeon_keypair

// newBackendIdentity is newIdentity (the name the backend call sites use).
func newBackendIdentity(path string) (crypto.Identity, error) { return newIdentity(path) }

// newIdentity creates (or loads) a file identity at path and records its
// X25519 keypair for the C SDK calls.
func newIdentity(path string) (crypto.Identity, error) {
	id, err := crypto.NewFileIdentity(path)
	if err != nil {
		return nil, err
	}
	raw, err := os.ReadFile(path)
	if err != nil {
		return nil, err
	}
	var blob struct {
		X25519Private []byte `json:"x25519_private"`
	}
	if err := json.Unmarshal(raw, &blob); err != nil {
		return nil, fmt.Errorf("parse identity %s: %w", path, err)
	}
	priv, err := ecdh.X25519().NewPrivateKey(blob.X25519Private)
	if err != nil {
		return nil, fmt.Errorf("identity %s: %w", path, err)
	}
	var kp C.pigeon_keypair
	for i, b := range priv.Bytes() {
		kp.private_key[i] = C.uint8_t(b)
	}
	for i, b := range priv.PublicKey().Bytes() {
		kp.public_key[i] = C.uint8_t(b)
	}
	identityKeys.Store(id.InstanceID(), kp)
	return id, nil
}

// recordToC fills a C record (wiped by the caller).
func recordToC(r *PairingRecord, c *C.pigeon_pairing_record) {
	c.role = C.uint8_t(r.Role)
	for i, b := range r.LocalStaticPublic {
		c.local_static_public[i] = C.uint8_t(b)
	}
	for i, b := range r.PeerStaticPublic {
		c.peer_static_public[i] = C.uint8_t(b)
	}
	for i := 0; i < len(r.PeerInstanceID) && i < len(c.peer_instance_id)-1; i++ {
		c.peer_instance_id[i] = C.char(r.PeerInstanceID[i])
	}
	for i, b := range r.PairingSecret {
		c.pairing_secret[i] = C.uint8_t(b)
	}
	for i := 0; i < len(r.RelayURL) && i < len(c.relay_url)-1; i++ {
		c.relay_url[i] = C.char(r.RelayURL[i])
	}
}

// --- pigeon_register ---

// registerBackend brings up a backend listener against the relay at
// host:port for selfInstanceID (whose keypair newIdentity recorded).
// The resolver is called synchronously from pigeon_listener_accept with
// the connecting client's instance ID, computed from its authenticated
// static key.
func registerBackend(host, port, selfInstanceID string,
	datagrams map[string]uint64,
	resolver func(peerInstanceID string) (*PairingRecord, bool),
) (*listenerHandle, error) {
	return registerBackendAs(host, port, selfInstanceID, selfInstanceID, datagrams, resolver)
}

// registerBackendAs is registerBackend presenting the keypair recorded
// for keyOwnerID while claiming selfInstanceID. Passing a different
// keyOwnerID models a squatter (🎯T73.10); the relay must refuse it.
func registerBackendAs(host, port, selfInstanceID, keyOwnerID string,
	datagrams map[string]uint64,
	resolver func(peerInstanceID string) (*PairingRecord, bool),
) (*listenerHandle, error) {
	return registerBackendTrusting(host, port, selfInstanceID, keyOwnerID, trustedRelayPEM, datagrams, resolver)
}

// registerBackendTrusting is registerBackendAs with pigeon_register's
// tls.ca_pem set to caPEM ("" leaves the default: the platform's roots).
func registerBackendTrusting(host, port, selfInstanceID, keyOwnerID, caPEM string,
	datagrams map[string]uint64,
	resolver func(peerInstanceID string) (*PairingRecord, bool),
) (*listenerHandle, error) {
	cCA := cStringOrNil(caPEM)
	defer C.free(unsafe.Pointer(cCA))
	v, ok := identityKeys.Load(keyOwnerID)
	if !ok {
		return nil, fmt.Errorf("no keypair recorded for %s", keyOwnerID)
	}
	kp := v.(C.pigeon_keypair) // pigeon_register copies it
	cHost := C.CString(host)
	defer C.free(unsafe.Pointer(cHost))
	cPort := C.CString(port)
	defer C.free(unsafe.Pointer(cPort))
	cID := C.CString(selfInstanceID)
	defer C.free(unsafe.Pointer(cID))

	defs, n := dgDefs(datagrams)
	var defsPtr *C.pigeon_dgchannel_def
	if n > 0 {
		defsPtr = (*C.pigeon_dgchannel_def)(unsafe.Pointer(&defs[0]))
	}

	rh := cgo.NewHandle(resolver)
	// Smuggle the handle through an *opaque* heap-allocated box so the
	// lookup trampoline can recover it via a regular C pointer
	// dereference (no unsafe.Pointer ↔ uintptr round-trip in C).
	box := (*resolveBox)(C.malloc(C.size_t(unsafe.Sizeof(resolveBox{}))))
	box.handle = C.uintptr_t(rh)

	var l *C.pigeon_listener
	var assigned [128]C.char
	rv := C.csdke2e_register(cHost, cPort, cID, &kp, unsafe.Pointer(box),
		defsPtr, C.size_t(n), cCA, &l, &assigned[0], C.size_t(len(assigned)))
	C.pigeon_secure_zero(unsafe.Pointer(&kp), C.sizeof_pigeon_keypair)
	if rv != 0 {
		rh.Delete()
		C.free(unsafe.Pointer(box))
		return nil, errors.New("pigeon_register failed")
	}
	return &listenerHandle{
		c:          l,
		handle:     rh,
		box:        box,
		instanceID: C.GoString(&assigned[0]),
	}, nil
}

type resolveBox struct {
	handle C.uintptr_t
}

type listenerHandle struct {
	c          *C.pigeon_listener
	handle     cgo.Handle
	box        *resolveBox
	instanceID string
}

func (l *listenerHandle) Close() {
	if l == nil || l.c == nil {
		return
	}
	C.pigeon_listener_close(l.c)
	l.c = nil
	if l.box != nil {
		C.free(unsafe.Pointer(l.box))
		l.box = nil
	}
	if l.handle != 0 {
		l.handle.Delete()
		l.handle = 0
	}
}

// Accept dials a fresh listen connection, waits for the relay to
// bridge a client onto it, runs the session handshake, and returns the
// resulting session bound to that pipe (T45 remote-Listen L1) once the
// client's confirm record verified. The session is heap-allocated and
// owned by the caller — release it with Close().
func (l *listenerHandle) Accept() (*sessionHandle, error) {
	var s *C.pigeon_session
	if rv := C.pigeon_listener_accept(l.c, &s); rv != 0 {
		return nil, fmt.Errorf("pigeon_listener_accept failed (%d)", int(rv))
	}
	return &sessionHandle{c: s, ownedByCaller: true}, nil
}

// AcceptRC is Accept returning the C status, so a test can tell a
// handshake timeout (PIGEON_ERR_TIMEOUT) from other failures.
func (l *listenerHandle) AcceptRC() (*sessionHandle, int) {
	var s *C.pigeon_session
	if rv := C.pigeon_listener_accept(l.c, &s); rv != 0 {
		return nil, int(rv)
	}
	return &sessionHandle{c: s, ownedByCaller: true}, 0
}

// errTimeout is PIGEON_ERR_TIMEOUT.
const errTimeout = int(C.PIGEON_ERR_TIMEOUT)

// silentClient is a client transport that sent session-handshake
// message 1 and then nothing (🎯T73.12).
type silentClient struct {
	t *C.pigeon_ngtcp2_transport
}

func connectSilent(host, port, clientInstanceID string, rec *PairingRecord) (*silentClient, error) {
	v, ok := identityKeys.Load(clientInstanceID)
	if !ok {
		return nil, fmt.Errorf("no keypair recorded for %s", clientInstanceID)
	}
	kp := v.(C.pigeon_keypair)
	defer C.pigeon_secure_zero(unsafe.Pointer(&kp), C.sizeof_pigeon_keypair)
	cHost := C.CString(host)
	defer C.free(unsafe.Pointer(cHost))
	cPort := C.CString(port)
	defer C.free(unsafe.Pointer(cPort))
	cRec := (*C.pigeon_pairing_record)(C.calloc(1, C.sizeof_pigeon_pairing_record))
	defer func() {
		C.pigeon_pairing_record_wipe(cRec)
		C.free(unsafe.Pointer(cRec))
	}()
	recordToC(rec, cRec)
	t := C.csdke2e_connect_silent(cHost, cPort, &kp, cRec)
	if t == nil {
		return nil, errors.New("csdke2e_connect_silent failed")
	}
	return &silentClient{t: t}, nil
}

func (c *silentClient) Close() {
	if c != nil && c.t != nil {
		C.csdke2e_silent_close(c.t)
		c.t = nil
	}
}

// --- pigeon_connect ---

// connectClient dials connect:<rec.PeerInstanceID> with the C SDK and
// runs the session handshake as clientInstanceID (whose keypair
// newIdentity recorded), with the default route.
func connectClient(host, port, peerInstanceID, clientInstanceID string,
	rec *PairingRecord, datagrams map[string]uint64) (*connectionHandle, error) {
	return connectClientRoute(host, port, peerInstanceID, clientInstanceID, rec, "", datagrams)
}

func connectClientRoute(host, port, peerInstanceID, clientInstanceID string,
	rec *PairingRecord, route string, datagrams map[string]uint64) (*connectionHandle, error) {
	return connectClientTrusting(host, port, peerInstanceID, clientInstanceID, rec, route, trustedRelayPEM, datagrams)
}

// connectClientTrusting is connectClientRoute with pigeon_connect's
// tls.ca_pem set to caPEM ("" leaves the default: the platform's roots).
func connectClientTrusting(host, port, peerInstanceID, clientInstanceID string,
	rec *PairingRecord, route, caPEM string, datagrams map[string]uint64) (*connectionHandle, error) {
	return connectClientLAN(host, port, peerInstanceID, clientInstanceID, rec, route, caPEM, datagrams, 0, 0)
}

// connectClientLAN is connectClientTrusting with pigeon_connect's LAN
// upgrade (🎯T94): wait lanWaitMs for an offer, lanTimeoutMs for the
// direct dial. lanWaitMs 0 leaves the upgrade off.
func connectClientLAN(host, port, peerInstanceID, clientInstanceID string,
	rec *PairingRecord, route, caPEM string, datagrams map[string]uint64,
	lanWaitMs, lanTimeoutMs int) (*connectionHandle, error) {
	cCA := cStringOrNil(caPEM)
	defer C.free(unsafe.Pointer(cCA))
	if rec == nil || rec.PeerInstanceID != peerInstanceID {
		return nil, errors.New("connectClient: record does not name the peer")
	}
	v, ok := identityKeys.Load(clientInstanceID)
	if !ok {
		return nil, fmt.Errorf("no keypair recorded for %s", clientInstanceID)
	}
	kp := v.(C.pigeon_keypair)
	defer C.pigeon_secure_zero(unsafe.Pointer(&kp), C.sizeof_pigeon_keypair)
	cHost := C.CString(host)
	defer C.free(unsafe.Pointer(cHost))
	cPort := C.CString(port)
	defer C.free(unsafe.Pointer(cPort))
	cRoute := C.CString(route)
	defer C.free(unsafe.Pointer(cRoute))

	defs, n := dgDefs(datagrams)
	var defsPtr *C.pigeon_dgchannel_def
	if n > 0 {
		defsPtr = (*C.pigeon_dgchannel_def)(unsafe.Pointer(&defs[0]))
	}

	cRec := (*C.pigeon_pairing_record)(C.calloc(1, C.sizeof_pigeon_pairing_record))
	defer func() {
		C.pigeon_pairing_record_wipe(cRec)
		C.free(unsafe.Pointer(cRec))
	}()
	recordToC(rec, cRec)
	var conn *C.pigeon_connection
	if rv := C.csdke2e_connect_lan(cHost, cPort, &kp, cRec, cRoute, defsPtr, C.size_t(n), cCA,
		C.int(lanWaitMs), C.int(lanTimeoutMs), &conn); rv != 0 {
		return nil, fmt.Errorf("pigeon_connect failed (%d)", int(rv))
	}
	return &connectionHandle{c: conn}, nil
}

type connectionHandle struct {
	c *C.pigeon_connection
}

// closeTransportOnly exercises transport-close while a vtable receive is in
// flight. The session/connection box stays alive until Recv has returned.
func (c *connectionHandle) closeTransportOnly() {
	C.pigeon_ngtcp2_transport_close(C.pigeon_connect_transport(c.c))
}

// usingLAN and lanStatus report the LAN upgrade (🎯T94).
func (c *connectionHandle) usingLAN() bool { return bool(C.pigeon_connect_using_lan(c.c)) }

func (c *connectionHandle) lanStatus() string { return C.GoString(C.pigeon_connect_lan_status(c.c)) }

func (c *connectionHandle) Close() {
	if c == nil || c.c == nil {
		return
	}
	C.pigeon_connect_close(c.c)
	c.c = nil
}

func (c *connectionHandle) Session() *sessionHandle {
	return &sessionHandle{c: C.pigeon_connect_session(c.c)}
}

// --- session / stream / datagram ---

type sessionHandle struct {
	c             *C.pigeon_session
	ownedByCaller bool // listener-returned sessions are heap-allocated & caller-owned
}

// Close tears down a caller-owned (listener-returned) session: closes
// its own listen transport and frees it. No-op for connection-owned
// sessions (pigeon_connect_close handles those).
func (s *sessionHandle) Close() {
	if s == nil || s.c == nil || !s.ownedByCaller {
		return
	}
	C.pigeon_session_free(s.c)
	s.c = nil
}

// openStream opens a new named stream toward the peer. Mirrors
// Go's Session.OpenStream.
func (s *sessionHandle) openStream(name string) (*streamHandle, error) {
	cName := C.CString(name)
	defer C.free(unsafe.Pointer(cName))
	st := &streamHandle{}
	if rv := C.pigeon_session_open_stream(s.c, cName, &st.c); rv != 0 {
		return nil, fmt.Errorf("pigeon_session_open_stream(%q) failed", name)
	}
	return st, nil
}

// acceptPatience bounds how long acceptStream waits for the peer's
// stream. The C accept gives up with PIGEON_ERR after 5 s with no stream
// (ACCEPT_IDLE_MS; callers retry, as the JNI binding does), which a
// loaded machine can exceed between a session's handshake and the
// peer's first stream.
const acceptPatience = 60 * time.Second

// acceptStream blocks until the peer opens a sub-stream with the given
// name on this session's own QUIC pipe (T45: each session owns its
// connection). Streams with other names are buffered for later
// matching calls. Returns an error on transport failure / shutdown.
func (s *sessionHandle) acceptStream(name string) (*streamHandle, error) {
	cName := C.CString(name)
	defer C.free(unsafe.Pointer(cName))
	st := &streamHandle{}
	deadline := time.Now().Add(acceptPatience)
	for {
		rv := C.pigeon_session_accept_incoming_stream(s.c, cName, &st.c)
		if rv == 0 {
			return st, nil
		}
		// Only "no stream yet" on a live connection is worth retrying.
		if rv != C.PIGEON_ERR || C.csdke2e_session_alive(s.c) == 0 || time.Now().After(deadline) {
			return nil, fmt.Errorf("pigeon_session_accept_incoming_stream(%q): rc %d", name, int(rv))
		}
	}
}

// drive services the session's connection for up to ms milliseconds: it
// reads what has arrived (acks of the streams just freed, flow-control
// credit), so the transport can recycle their slots. The C SDK has no I/O
// thread; a caller that opens streams in a tight loop does this between
// them, as an application's event loop would.
func (s *sessionHandle) drive(ms int) { C.csdke2e_session_drive(s.c, C.int(ms)) }

// driveUntil services the session's connection (acks, retransmissions,
// flow-control credit) until stop is closed or the connection ends. The
// C SDK has no I/O thread, so a side that has sent its last bytes and
// waits must keep its connection moving, as an application's event loop
// would; otherwise a packet lost on the way is never resent and the
// peer waits until the relay's idle timeout tears the bridge down.
func (s *sessionHandle) driveUntil(stop <-chan struct{}) {
	const slice = 20 // ms per C call, so stop is noticed promptly
	for {
		select {
		case <-stop:
			return
		default:
		}
		if C.csdke2e_session_drive(s.c, slice) != 0 {
			<-stop
			return
		}
	}
}

// datagram looks up the pre-declared datagram channel by name.
func (s *sessionHandle) datagram(name string) (*datagramHandle, error) {
	cName := C.CString(name)
	defer C.free(unsafe.Pointer(cName))
	d := &datagramHandle{}
	if rv := C.pigeon_session_get_datagram(s.c, cName, &d.c); rv != 0 {
		return nil, fmt.Errorf("pigeon_session_get_datagram(%q) failed", name)
	}
	return d, nil
}

type streamHandle struct {
	c *C.pigeon_stream
}

func (s *streamHandle) Send(msg []byte) error {
	var p *C.uint8_t
	if len(msg) > 0 {
		p = (*C.uint8_t)(unsafe.Pointer(&msg[0]))
	}
	if rv := C.pigeon_stream_send(s.c, p, C.size_t(len(msg))); rv != 0 {
		return errors.New("pigeon_stream_send failed")
	}
	return nil
}

func (s *streamHandle) CloseWrite() error {
	if C.pigeon_stream_close_write(s.c) != 0 {
		return errors.New("pigeon_stream_close_write failed")
	}
	return nil
}

func (s *streamHandle) Reset() error {
	if C.pigeon_stream_reset(s.c) != 0 {
		return errors.New("pigeon_stream_reset failed")
	}
	return nil
}

// RecvRC receives one message, returning the C status (a length, or a
// PIGEON_ERR_* code such as PIGEON_ERR_EOF).
func (s *streamHandle) RecvRC() ([]byte, int) {
	buf := make([]byte, 1<<20)
	n := C.pigeon_stream_recv(s.c, (*C.uint8_t)(unsafe.Pointer(&buf[0])), C.size_t(len(buf)))
	if n < 0 {
		return nil, int(n)
	}
	return buf[:int(n)], int(n)
}

// errEOF is PIGEON_ERR_EOF: the peer's verified close record.
const errEOF = int(C.PIGEON_ERR_EOF)

// maxRecordPlaintext is the largest message one stream record carries.
const maxRecordPlaintext = int(C.PIGEON_MAX_RECORD_PLAINTEXT)

// Free wipes and frees the stream (close or reset it first).
func (s *streamHandle) Free() {
	if s != nil && s.c != nil {
		C.pigeon_stream_free(s.c)
		s.c = nil
	}
}

func (s *streamHandle) Recv() ([]byte, error) {
	// PIGEON_MAX_MSG is 1MB; allocate the buffer in Go so the cgo
	// call can stamp directly into it.
	buf := make([]byte, 1<<20)
	n := C.pigeon_stream_recv(s.c,
		(*C.uint8_t)(unsafe.Pointer(&buf[0])),
		C.size_t(len(buf)))
	if n < 0 {
		return nil, errors.New("pigeon_stream_recv failed")
	}
	return buf[:int(n)], nil
}

type datagramHandle struct {
	c C.pigeon_datagram
}

func (d *datagramHandle) Send(msg []byte) error {
	var p *C.uint8_t
	if len(msg) > 0 {
		p = (*C.uint8_t)(unsafe.Pointer(&msg[0]))
	}
	if rv := C.pigeon_datagram_send(&d.c, p, C.size_t(len(msg))); rv != 0 {
		return errors.New("pigeon_datagram_send failed")
	}
	return nil
}

func (d *datagramHandle) Recv() ([]byte, error) {
	buf := make([]byte, 1<<20)
	var part C.pigeon_datagram_part
	n := C.pigeon_datagram_recv(&d.c,
		(*C.uint8_t)(unsafe.Pointer(&buf[0])),
		C.size_t(len(buf)),
		&part)
	if n < 0 {
		return nil, errors.New("pigeon_datagram_recv failed")
	}
	return buf[:int(n)], nil
}

// dgDefs builds a fixed-size C array of pigeon_dgchannel_def from a Go
// map. Returns the array and the number of populated entries. The
// array is heap-allocated by Go so the pointer is stable for the
// duration of the C call.
func dgDefs(m map[string]uint64) ([16]C.pigeon_dgchannel_def, int) {
	var defs [16]C.pigeon_dgchannel_def
	i := 0
	for name, id := range m {
		if i >= len(defs) {
			break
		}
		for j, b := range []byte(name) {
			if j >= len(defs[i].name)-1 {
				break
			}
			defs[i].name[j] = C.char(b)
		}
		defs[i].channel_id = C.uint64_t(id)
		i++
	}
	return defs, i
}

// --- Lookup trampoline (called from C) ---

//export csdke2eLookupTrampoline
func csdke2eLookupTrampoline(udata unsafe.Pointer, peerStatic *C.uint8_t, out *C.pigeon_pairing_record) C.int {
	box := (*resolveBox)(udata)
	h := cgo.Handle(box.handle)
	fn := h.Value().(func(string) (*PairingRecord, bool))
	peer := C.GoBytes(unsafe.Pointer(peerStatic), 32)
	rec, ok := fn(crypto.InstanceIDFromPublicKey(peer))
	if !ok || rec == nil || subtle.ConstantTimeCompare(rec.PeerStaticPublic, peer) != 1 {
		return -1
	}
	recordToC(rec, out)
	return 0
}
