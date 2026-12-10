// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package cwire

// #include <stdlib.h>
// #include <string.h>
// #include "pigeon.h"
//
// struct cwire_go_udata;
// typedef struct cwire_go_udata cwire_go_udata;
// extern cwire_go_udata *cwire_alloc_go_udata(uintptr_t handle);
// extern void cwire_free_go_udata(cwire_go_udata *u);
// extern void cwire_make_go_transport(void *udata, pigeon_transport *out);
// extern int cwire_session_admit_check(const uint8_t *static_public, void *identity_udata,
//                                      void *lookup_udata, const uint8_t *challenge,
//                                      const uint8_t *message1, size_t message1_len);
// extern int cwire_session_connect(const uint8_t *static_public, void *identity_udata,
//                                  const pigeon_pairing_record *record, const char *route,
//                                  const uint8_t *challenge,
//                                  const pigeon_transport *transport, pigeon_stream_handle *primary,
//                                  const pigeon_dgchannel_def *datagrams, size_t datagram_count,
//                                  pigeon_session **out);
// extern int cwire_session_accept(const uint8_t *static_public, void *identity_udata,
//                                 void *lookup_udata,
//                                 const pigeon_transport *transport, pigeon_stream_handle *primary,
//                                 const pigeon_dgchannel_def *datagrams, size_t datagram_count,
//                                 pigeon_session **out);
import "C"

import (
	"errors"
	"fmt"
	"runtime/cgo"
	"unsafe"

	"github.com/marcelocantos/pigeon/crypto"
)

// The protocol v2 session handshake (docs/protocol-v2.md section 10)
// over the C core: Noise_IKpsk2 with purpose "session", the route
// inside message 1's encrypted payload, the responder's record lookup by
// the initiator's authenticated static key, and key confirmation before
// the responder's session exists. Implemented once, in
// c/src/session_handshake.c; this file moves arguments and maps errors.

var (
	// ErrHandshake: the session handshake failed (a bad or tampered
	// message, a wrong key or pairing secret, a missing or bad confirm
	// record, a transport failure or the deadline). Section 14 gives the
	// peer no reason.
	ErrHandshake = errors.New("pigeon: session handshake failed")
	// ErrUnknownPeer: the responder holds no pairing record for the
	// initiator's static key.
	ErrUnknownPeer = errors.New("pigeon: no pairing record for the peer")
)

func handshakeError(op string, rv C.int) error {
	switch rv {
	case C.PIGEON_ERR_UNKNOWN_PEER:
		return fmt.Errorf("cwire: %s: %w", op, ErrUnknownPeer)
	case C.PIGEON_ERR_HANDSHAKE:
		return fmt.Errorf("cwire: %s: %w", op, ErrHandshake)
	case C.PIGEON_ERR_TIMEOUT:
		return fmt.Errorf("cwire: %s: %w (deadline)", op, ErrHandshake)
	default:
		return fmt.Errorf("cwire: %s: %w (%d)", op, ErrHandshake, int(rv))
	}
}

// identityBox holds a cgo handle for an Identity for the duration of a
// handshake, so the C core can call its ECDH (cwireGoStaticDH).
type identityBox struct {
	handle cgo.Handle
	box    *C.cwire_go_udata
	pub    *C.uint8_t
}

func newIdentityBox(id crypto.Identity) (*identityBox, error) {
	if id == nil {
		return nil, errors.New("cwire: identity is required")
	}
	pub := id.PublicKey()
	if len(pub) != staticKeyLen {
		return nil, errors.New("cwire: identity public key must be 32 bytes")
	}
	h := cgo.NewHandle(id)
	return &identityBox{
		handle: h,
		box:    C.cwire_alloc_go_udata(C.uintptr_t(h)),
		pub:    (*C.uint8_t)(C.CBytes(pub)),
	}, nil
}

func (b *identityBox) free() {
	C.cwire_free_go_udata(b.box)
	C.free(unsafe.Pointer(b.pub))
	b.handle.Delete()
}

// recordToC copies a stored record into C memory (wiped and freed by the
// caller with freeRecordC).
func recordToC(r *crypto.PairingRecord) (*C.pigeon_pairing_record, error) {
	if r == nil {
		return nil, errors.New("cwire: pairing record is required")
	}
	if len(r.LocalStaticPublic) != staticKeyLen || len(r.PeerStaticPublic) != staticKeyLen ||
		len(r.PairingSecret) != C.PIGEON_NOISE_PSK_LEN ||
		len(r.PeerInstanceID) != C.PIGEON_INSTANCE_ID_LEN ||
		len(r.RelayURL) > C.PIGEON_PAIRING_RELAY_URL_MAX {
		return nil, crypto.ErrInvalidPairingRecord
	}
	c := (*C.pigeon_pairing_record)(C.calloc(1, C.sizeof_pigeon_pairing_record))
	c.role = C.uint8_t(r.Role)
	copy(unsafe.Slice((*byte)(unsafe.Pointer(&c.local_static_public[0])), staticKeyLen), r.LocalStaticPublic)
	copy(unsafe.Slice((*byte)(unsafe.Pointer(&c.peer_static_public[0])), staticKeyLen), r.PeerStaticPublic)
	copy(unsafe.Slice((*byte)(unsafe.Pointer(&c.peer_instance_id[0])), C.PIGEON_INSTANCE_ID_LEN), r.PeerInstanceID)
	copy(unsafe.Slice((*byte)(unsafe.Pointer(&c.pairing_secret[0])), C.PIGEON_NOISE_PSK_LEN), r.PairingSecret)
	copy(unsafe.Slice((*byte)(unsafe.Pointer(&c.relay_url[0])), C.PIGEON_PAIRING_RELAY_URL_MAX), r.RelayURL)
	return c, nil
}

func freeRecordC(c *C.pigeon_pairing_record) {
	C.pigeon_pairing_record_wipe(c)
	C.free(unsafe.Pointer(c))
}

// ConnectArgs configures Connect (the initiator: the client).
type ConnectArgs struct {
	// Ref and Primary: the transport and its bridged primary stream (the
	// stream that carried connect:<id> and the relay's admission
	// challenge).
	Ref     *GoTransportRef
	Primary StreamHandle
	// Identity is this client's static key; the C core calls its ECDH.
	Identity crypto.Identity
	// Record is the stored record (role initiator) for the backend.
	Record *crypto.PairingRecord
	// Route selects a service (0..128 bytes of UTF-8, no 0x00); it
	// travels only inside message 1's encrypted payload.
	Route string
	// Challenge is the relay's admission challenge R (AdmitChallengeLen
	// bytes), which message 1's payload carries first (section 5.5).
	// Required; a transport with no relay supplies its own.
	Challenge []byte
	// Datagrams declares the session's datagram channels.
	Datagrams []DatagramChannel
}

// AdmitChallengeLen is the size of the relay's admission challenge R
// (PIGEON_ADMIT_CHALLENGE_LEN, docs/protocol-v2.md section 5.5).
const AdmitChallengeLen = C.PIGEON_ADMIT_CHALLENGE_LEN

// StreamHandle is an opaque stream pointer minted by a GoTransport.
type StreamHandle = unsafe.Pointer

// MaxRoute is the longest route (PIGEON_SESSION_ROUTE_MAX).
const MaxRoute = C.PIGEON_SESSION_ROUTE_MAX

// Connect runs the session handshake as the initiator and returns the
// client's session once message 2 has decrypted and the confirm record
// is sent. On success the session owns args.Ref and closes it in
// Session.Close; on failure the caller still owns it.
func Connect(args *ConnectArgs) (*Session, error) {
	if args == nil || args.Ref == nil || args.Ref.cudata == nil || args.Primary == nil {
		return nil, errors.New("cwire: Connect: Ref and Primary are required")
	}
	if args.Record == nil || args.Record.Role != crypto.RoleInitiator {
		return nil, errors.New("cwire: Connect: an initiator pairing record is required")
	}
	if len(args.Route) > MaxRoute {
		return nil, errors.New("cwire: Connect: route longer than 128 bytes")
	}
	if len(args.Challenge) != AdmitChallengeLen {
		return nil, errors.New("cwire: Connect: the relay's 32-byte admission challenge is required")
	}
	defs, err := datagramDefs(args.Datagrams)
	if err != nil {
		return nil, err
	}
	var defsPtr *C.pigeon_dgchannel_def
	if len(args.Datagrams) > 0 {
		defsPtr = &defs[0]
	}
	id, err := newIdentityBox(args.Identity)
	if err != nil {
		return nil, err
	}
	defer id.free()
	rec, err := recordToC(args.Record)
	if err != nil {
		return nil, err
	}
	defer freeRecordC(rec)
	route := C.CString(args.Route)
	defer C.free(unsafe.Pointer(route))
	if C.strlen(route) != C.size_t(len(args.Route)) {
		return nil, errors.New("cwire: Connect: route contains a 0x00 byte")
	}

	challenge := (*C.uint8_t)(C.CBytes(args.Challenge))
	defer C.free(unsafe.Pointer(challenge))

	var t C.pigeon_transport
	C.cwire_make_go_transport(unsafe.Pointer(args.Ref.cudata), &t)
	var c *C.pigeon_session
	rv := C.cwire_session_connect(id.pub, unsafe.Pointer(id.box), rec, route, challenge, &t,
		(*C.pigeon_stream_handle)(args.Primary), defsPtr, C.size_t(len(args.Datagrams)), &c)
	if rv != C.PIGEON_OK {
		return nil, handshakeError("session connect", rv)
	}
	s := newSession(c)
	s.ref = args.Ref
	s.transport = args.Ref.transport()
	s.primary = args.Primary
	return s, nil
}

// AcceptArgs configures Accept (the responder: the backend).
type AcceptArgs struct {
	Ref     *GoTransportRef
	Primary StreamHandle
	// Identity is this backend's static key; the prologue binds
	// InstanceID(Identity.PublicKey()).
	Identity crypto.Identity
	// Lookup returns the stored record for the initiator whose
	// authenticated static key is peerStatic, or (nil, false). The core
	// uses the record only if its role is responder, its peer key equals
	// peerStatic and its local key is Identity's.
	Lookup func(peerStatic []byte) (*crypto.PairingRecord, bool)
	// Datagrams declares the session's datagram channels.
	Datagrams []DatagramChannel
}

// Accept runs the session handshake as the responder and returns the
// backend's session only after the initiator's confirm record verified
// (section 7). ErrUnknownPeer when Lookup has no record. On success the
// session owns args.Ref; on failure the caller still owns it.
func Accept(args *AcceptArgs) (*Session, error) {
	if args == nil || args.Ref == nil || args.Ref.cudata == nil || args.Primary == nil || args.Lookup == nil {
		return nil, errors.New("cwire: Accept: Ref, Primary and Lookup are required")
	}
	defs, err := datagramDefs(args.Datagrams)
	if err != nil {
		return nil, err
	}
	var defsPtr *C.pigeon_dgchannel_def
	if len(args.Datagrams) > 0 {
		defsPtr = &defs[0]
	}
	id, err := newIdentityBox(args.Identity)
	if err != nil {
		return nil, err
	}
	defer id.free()
	lh := cgo.NewHandle(args.Lookup)
	lbox := C.cwire_alloc_go_udata(C.uintptr_t(lh))
	defer func() {
		C.cwire_free_go_udata(lbox)
		lh.Delete()
	}()

	var t C.pigeon_transport
	C.cwire_make_go_transport(unsafe.Pointer(args.Ref.cudata), &t)
	var c *C.pigeon_session
	rv := C.cwire_session_accept(id.pub, unsafe.Pointer(id.box), unsafe.Pointer(lbox), &t,
		(*C.pigeon_stream_handle)(args.Primary), defsPtr, C.size_t(len(args.Datagrams)), &c)
	if rv != C.PIGEON_OK {
		return nil, handshakeError("session accept", rv)
	}
	s := newSession(c)
	s.ref = args.Ref
	s.transport = args.Ref.transport()
	s.primary = args.Primary
	return s, nil
}

// SessionAdmitArgs configures SessionAdmitCheck.
type SessionAdmitArgs struct {
	// Identity is the backend's static key.
	Identity crypto.Identity
	// Lookup is the backend's record lookup, as in AcceptArgs.
	Lookup func(peerStatic []byte) (*crypto.PairingRecord, bool)
}

// SessionAdmitCheck is the backend's admission check for a session
// instance (docs/protocol-v2.md section 5.5): message1 has a session
// length, decrypts under Identity's key (two DH operations), carries
// challenge first and a valid route after it, and Lookup has a
// responder-role record for the initiator's static key. It keeps no
// state and sends nothing. nil admits; ErrUnknownPeer or ErrHandshake
// refuses.
func SessionAdmitCheck(args *SessionAdmitArgs, challenge, message1 []byte) error {
	if args == nil || args.Lookup == nil {
		return errors.New("cwire: SessionAdmitCheck: Identity and Lookup are required")
	}
	if len(challenge) != AdmitChallengeLen || len(message1) == 0 {
		return handshakeError("session admit", C.PIGEON_ERR_HANDSHAKE)
	}
	id, err := newIdentityBox(args.Identity)
	if err != nil {
		return err
	}
	defer id.free()
	lh := cgo.NewHandle(args.Lookup)
	lbox := C.cwire_alloc_go_udata(C.uintptr_t(lh))
	defer func() {
		C.cwire_free_go_udata(lbox)
		lh.Delete()
	}()
	cc := (*C.uint8_t)(C.CBytes(challenge))
	defer C.free(unsafe.Pointer(cc))
	cm := (*C.uint8_t)(C.CBytes(message1))
	defer C.free(unsafe.Pointer(cm))
	rv := C.cwire_session_admit_check(id.pub, unsafe.Pointer(id.box), unsafe.Pointer(lbox), cc, cm,
		C.size_t(len(message1)))
	if rv != C.PIGEON_OK {
		return handshakeError("session admit", rv)
	}
	return nil
}
