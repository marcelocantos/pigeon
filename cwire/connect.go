// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package cwire

// #include <stdlib.h>
// #include <string.h>
// #include "pigeon.h"
// #include "v1_internal.h"
//
// // Defined in cwire_pigeon.c.
// extern void cwire_make_go_transport(void *udata, pigeon_transport *out);
//
// // cwire_go_udata is defined in gotransport.go's preamble; forward-declare
// // here so we can use pointer-to it without redefining the struct.
// struct cwire_go_udata;
// typedef struct cwire_go_udata cwire_go_udata;
// extern cwire_go_udata *cwire_alloc_go_udata(uintptr_t handle);
// extern void cwire_free_go_udata(cwire_go_udata *u);
//
// // cwire_resolve_trampoline is defined in cwire_listener.c (bridges the
// // pigeon_resolve_device_fn callback to cwireGoResolve in listener.go).
// extern int cwire_resolve_trampoline(void *udata, const char *device_id,
//                                     void *out_record);
//
// static int cwire_run_backend_activation(
//     const pigeon_transport *t,
//     pigeon_stream_handle *stream,
//     void *resolve_udata,
//     pigeon_backend_machine *out_machine,
//     char *out_device_id, size_t out_device_id_cap,
//     pigeon_v1_pairing_record *out_record,
//     uint8_t *out_nonce,
//     char *out_route, size_t out_route_cap)
// {
//     return pigeon_run_backend_activation(t, stream,
//                                          cwire_resolve_trampoline,
//                                          resolve_udata,
//                                          out_machine,
//                                          out_device_id, out_device_id_cap,
//                                          out_record,
//                                          out_nonce,
//                                          out_route, out_route_cap);
// }
//
// static int cwire_v1_accept_on_transport(
//     const pigeon_transport *t,
//     pigeon_stream_handle *primary,
//     void *resolve_udata,
//     const pigeon_dgchannel_def *datagrams, size_t datagram_count,
//     char *out_device_id, size_t out_device_id_cap,
//     char *out_route, size_t out_route_cap,
//     pigeon_session **out_session)
// {
//     return pigeon_v1_accept_on_transport(t, primary,
//                                          cwire_resolve_trampoline, resolve_udata,
//                                          datagrams, datagram_count,
//                                          out_device_id, out_device_id_cap,
//                                          out_route, out_route_cap,
//                                          out_session);
// }
import "C"

import (
	"errors"
	"fmt"
	"unsafe"
)

// StreamHandle is an opaque stream pointer returned by GoTransport.OpenStream.
// It wraps the C-side pigeon_stream_handle* as an unsafe.Pointer.
type StreamHandle = unsafe.Pointer

// nonceLen is the per-session activation nonce length. Must equal
// PIGEON_AUTH_NONCE_LEN in c/include/pigeon/activation.h. The nonce is
// folded into the session-key HKDF info so concurrent sessions under one
// PairingRecord derive distinct keys (🎯T44.1).
const nonceLen = 16

// maxRoute is the maximum route sub-address length. Must equal
// PIGEON_AUTH_MAX_ROUTE in c/include/pigeon/activation.h. The route selects
// a service under a multi-service node (🎯T44.2).
const maxRoute = 128

// ConnectArgs bundles inputs for Connect so the signature stays flat and
// extensible without functional options.
type ConnectArgs struct {
	// Ref is the cgo handle for the Go transport. The transport must
	// remain valid for the lifetime of the returned Session.
	Ref *GoTransportRef

	// Primary is the already-opened primary stream handle (obtained via
	// tr.OpenStream()). pigeon_connect_on_transport runs v1 client
	// activation over it; the v2 session then owns its records.
	Primary StreamHandle

	// PeerInstanceID is the relay instance ID of the backend peer.
	PeerInstanceID string

	// DeviceID identifies this client to the backend. Required.
	DeviceID string

	// Record is the PairingRecord the v1 activation keys derive from.
	// Required: there is no key-less session (pairing runs on a pairing
	// pipe, not a session).
	Record *PairingRecordV1

	// Datagrams lists the pre-agreed name→id datagram channels. Both
	// peers must declare an identical list.
	Datagrams []DatagramChannel
}

// Connect runs the client-side v1 activation on top of a Go-implemented
// transport and returns the client's v2 session (whose confirm record it
// has sent). The caller has already opened the primary stream via
// tr.OpenStream() and passes the resulting handle as args.Primary.
func Connect(args *ConnectArgs) (*Session, error) {
	if args == nil {
		return nil, errors.New("cwire: Connect: args is nil")
	}
	if args.Ref == nil || args.Ref.cudata == nil {
		return nil, errors.New("cwire: Connect: nil GoTransportRef")
	}
	if args.Primary == nil {
		return nil, errors.New("cwire: Connect: nil primary stream handle")
	}
	if args.PeerInstanceID == "" {
		return nil, errors.New("cwire: Connect: PeerInstanceID required")
	}
	if args.Record == nil {
		return nil, errors.New("cwire: Connect: Record required (no key-less session)")
	}
	if args.DeviceID == "" {
		return nil, errors.New("cwire: Connect: DeviceID required")
	}
	if len(args.Datagrams) > 16 {
		return nil, errors.New("cwire: Connect: too many datagram channels")
	}

	var t C.pigeon_transport
	C.cwire_make_go_transport(unsafe.Pointer(args.Ref.cudata), &t)

	cPeerIID := C.CString(args.PeerInstanceID)
	defer C.free(unsafe.Pointer(cPeerIID))

	cDeviceID := C.CString(args.DeviceID)
	defer C.free(unsafe.Pointer(cDeviceID))

	// Marshal the Go PairingRecord to a C struct; wiped after use.
	var cRec C.pigeon_v1_pairing_record
	defer C.pigeon_secure_zero(unsafe.Pointer(&cRec), C.sizeof_pigeon_v1_pairing_record)
	{
		r := args.Record
		if len(r.LocalPrivKey) != 32 || len(r.LocalPubKey) != 32 || len(r.PeerPubKey) != 32 {
			return nil, errors.New("cwire: Connect: PairingRecord keys must be 32 bytes")
		}
		iid := r.PeerInstanceID
		if len(iid) >= 64 {
			return nil, errors.New("cwire: Connect: PeerInstanceID too long in PairingRecord")
		}
		for i := range iid {
			cRec.peer_instance_id[i] = C.char(iid[i])
		}
		cRec.peer_instance_id[len(iid)] = 0
		copy((*[32]byte)(unsafe.Pointer(&cRec.local_private_key[0]))[:], r.LocalPrivKey)
		copy((*[32]byte)(unsafe.Pointer(&cRec.local_public_key[0]))[:], r.LocalPubKey)
		copy((*[32]byte)(unsafe.Pointer(&cRec.peer_public_key[0]))[:], r.PeerPubKey)
	}

	defs, err := datagramDefs(args.Datagrams)
	if err != nil {
		return nil, err
	}
	var defsPtr *C.pigeon_dgchannel_def
	if len(args.Datagrams) > 0 {
		defsPtr = &defs[0]
	}

	s := &Session{}
	rv := C.pigeon_connect_on_transport(
		&t,
		(*C.pigeon_stream_handle)(args.Primary),
		cPeerIID,
		cDeviceID,
		&cRec,
		defsPtr, C.size_t(len(args.Datagrams)),
		&s.c,
	)
	if rv != 0 {
		return nil, errors.New("cwire: pigeon_connect_on_transport failed")
	}
	return s, nil
}

// AcceptOnTransportArgs bundles inputs for AcceptOnTransport.
type AcceptOnTransportArgs struct {
	// Ref is the cgo handle for the backend's Go transport.
	Ref *GoTransportRef

	// Primary is the accepted primary stream (the client's first stream).
	Primary StreamHandle

	// ResolveFn looks up a client's PairingRecord by device ID.
	// Return (record, true) to accept, (nil, false) to reject.
	ResolveFn func(deviceID string) (*PairingRecordV1, bool)

	// Datagrams lists the pre-agreed name→id datagram channels.
	Datagrams []DatagramChannel
}

// AcceptOnTransport is the backend mirror of Connect: it runs the v1
// activation (pigeon_v1_accept_on_transport, the same code path as
// pigeon_listener_accept) and returns the backend's v2 session, which
// exists only after the client's confirm record verified. Also returns
// the device ID and route the client presented. 🎯T73.4 replaces the
// v1 activation with the session handshake.
func AcceptOnTransport(args *AcceptOnTransportArgs) (*Session, string, string, error) {
	if args == nil || args.Ref == nil || args.Ref.cudata == nil {
		return nil, "", "", errors.New("cwire: AcceptOnTransport: nil GoTransportRef")
	}
	if args.Primary == nil || args.ResolveFn == nil {
		return nil, "", "", errors.New("cwire: AcceptOnTransport: Primary and ResolveFn required")
	}
	defs, err := datagramDefs(args.Datagrams)
	if err != nil {
		return nil, "", "", err
	}
	var defsPtr *C.pigeon_dgchannel_def
	if len(args.Datagrams) > 0 {
		defsPtr = &defs[0]
	}
	var ct C.pigeon_transport
	C.cwire_make_go_transport(unsafe.Pointer(args.Ref.cudata), &ct)

	resolveH := newResolveHandle(PairingResolver(args.ResolveFn))
	defer resolveH.delete()

	var outDeviceID [129]C.char
	var outRoute [maxRoute + 1]C.char
	s := &Session{}
	rv := C.cwire_v1_accept_on_transport(&ct, (*C.pigeon_stream_handle)(args.Primary),
		resolveH.ptr(), defsPtr, C.size_t(len(args.Datagrams)),
		&outDeviceID[0], C.size_t(len(outDeviceID)),
		&outRoute[0], C.size_t(len(outRoute)),
		&s.c)
	deviceID := C.GoString(&outDeviceID[0])
	switch rv {
	case 0:
		return s, deviceID, C.GoString(&outRoute[0]), nil
	case 1:
		return nil, deviceID, "", fmt.Errorf("cwire: AcceptOnTransport: device %q rejected", deviceID)
	default:
		return nil, deviceID, "", errors.New("cwire: AcceptOnTransport: activation or key confirmation failed")
	}
}

// BackendActivationResult carries the outputs of RunBackendActivation.
type BackendActivationResult struct {
	// DeviceID is the client device ID decoded from the auth_request.
	// Populated even when Accepted is false (device looked up but
	// rejected), but empty on wire-decode failure.
	DeviceID string

	// Accepted is true when the client was looked up and accepted.
	// When false, the backend has already sent the reject reply.
	Accepted bool

	// Record is the resolved PairingRecord for the accepted client.
	// Nil when Accepted is false.
	Record *PairingRecordV1

	// Nonce is the per-session nonce decoded from the client's
	// auth_request (nonceLen bytes). Pass it to DeriveSessionChannel so
	// the backend derives the same per-session keys as the client.
	// Populated only when Accepted is true.
	Nonce []byte

	// Route is the sub-address the client selected in auth_request
	// (🎯T44.2); "" for the default service. Lets a multi-service node
	// dispatch the accepted Session to the right service.
	Route string
}

// RunBackendActivationArgs bundles inputs for RunBackendActivation.
type RunBackendActivationArgs struct {
	// Ref is the cgo handle for the backend's Go transport.
	Ref *GoTransportRef

	// Stream is the opaque handle for the primary (already accepted) stream.
	Stream StreamHandle

	// ResolveFn looks up a client's PairingRecord by device ID.
	// Return (record, true) to accept, (nil, false) to reject.
	ResolveFn func(deviceID string) (*PairingRecordV1, bool)

	// SkipPrimaryHeader, when true, reads and discards one leading
	// message on the primary stream before running the activation
	// handshake.
	//
	// Under T45 activation mode no longer writes a primary stream header
	// (the client's auth_request is the first message on the bridged
	// pipe), so this should normally be left false. It is retained for
	// callers that interpose a leading framing message of their own.
	SkipPrimaryHeader bool
}

// RunBackendActivation drives the backend's per-client activation handshake:
// reads auth_request from the primary stream, resolves the device ID via
// ResolveFn, and writes the auth_ok reply. It wraps pigeon_run_backend_activation.
//
// Returns BackendActivationResult. The tri-valued C return (0 / 1 / -1) maps
// to: 0 → Accepted=true; 1 → Accepted=false, DeviceID populated; -1 → error.
func RunBackendActivation(args *RunBackendActivationArgs) (*BackendActivationResult, error) {
	if args == nil {
		return nil, errors.New("cwire: RunBackendActivation: args is nil")
	}
	if args.Ref == nil || args.Ref.cudata == nil {
		return nil, errors.New("cwire: RunBackendActivation: nil GoTransportRef")
	}
	if args.Stream == nil {
		return nil, errors.New("cwire: RunBackendActivation: nil stream handle")
	}
	if args.ResolveFn == nil {
		return nil, errors.New("cwire: RunBackendActivation: ResolveFn required")
	}

	t := args.Ref.handle.Value().(GoTransport)

	if args.SkipPrimaryHeader {
		// Drain the empty-name primary stream header that
		// pigeon_connect_on_transport writes before the auth_request.
		// pigeon_run_backend_activation expects to read auth_request
		// as the first message; the production listener strips the header
		// externally (pigeon_listener_step → read_backend_header).
		if _, err := t.RecvOnStream(args.Stream); err != nil {
			return nil, fmt.Errorf("cwire: RunBackendActivation: read primary header: %w", err)
		}
	}

	var ct C.pigeon_transport
	C.cwire_make_go_transport(unsafe.Pointer(args.Ref.cudata), &ct)

	resolveH := newResolveHandle(PairingResolver(args.ResolveFn))
	defer resolveH.delete()

	var machine C.pigeon_backend_machine
	C.pigeon_backend_machine_init(&machine)

	var outDeviceID [129]C.char
	var outRec C.pigeon_v1_pairing_record
	var outNonce [nonceLen]C.uint8_t
	var outRoute [maxRoute + 1]C.char

	rv := C.cwire_run_backend_activation(
		&ct,
		(*C.pigeon_stream_handle)(args.Stream),
		resolveH.ptr(),
		&machine,
		&outDeviceID[0], C.size_t(len(outDeviceID)),
		&outRec,
		&outNonce[0],
		&outRoute[0], C.size_t(len(outRoute)),
	)

	deviceID := C.GoString(&outDeviceID[0])

	switch rv {
	case 0:
		return &BackendActivationResult{
			DeviceID: deviceID,
			Accepted: true,
			Record:   recordFromC(&outRec),
			Nonce:    C.GoBytes(unsafe.Pointer(&outNonce[0]), C.int(nonceLen)),
			Route:    C.GoString(&outRoute[0]),
		}, nil
	case 1:
		return &BackendActivationResult{
			DeviceID: deviceID,
			Accepted: false,
		}, nil
	default:
		return nil, errors.New("cwire: pigeon_run_backend_activation failed")
	}
}

// Keypair holds an X25519 private/public key pair.
type Keypair struct {
	PrivKey []byte // 32 bytes
	PubKey  []byte // 32 bytes
}

// GenerateKeypair generates a fresh X25519 key pair via libsodium.
func GenerateKeypair() (*Keypair, error) {
	var kp C.pigeon_keypair
	if C.pigeon_generate_keypair(&kp) != 0 {
		return nil, errors.New("cwire: GenerateKeypair failed")
	}
	out := &Keypair{
		PrivKey: make([]byte, 32),
		PubKey:  make([]byte, 32),
	}
	copy(out.PrivKey, (*[32]byte)(unsafe.Pointer(&kp.private_key[0]))[:])
	copy(out.PubKey, (*[32]byte)(unsafe.Pointer(&kp.public_key[0]))[:])
	return out, nil
}

// AEAD sub-channel labels (🎯T53). Session ECDH keys are never used
// raw for Encrypt: each named stream and the datagram path diversify
// via HKDF-Expand so they have independent (key, nonce-space) pairs.
// A lost datagram or a concurrent second stream therefore cannot
// advance / desynchronise a shared ModeStrict recv_seq.
const (
	aeadStreamInfoPrefix = "pigeon/v1/stream:"
	aeadDatagramInfo     = "pigeon/v1/datagram"
)

// SessionMaterial holds the directional ECDH-derived session keys
// (post-activation). Use StreamChannel / DatagramChannel to obtain
// the AEAD channels applications actually encrypt with.
type SessionMaterial struct {
	SendKey []byte // 32 bytes
	RecvKey []byte // 32 bytes
}

// ExpandKey HKDF-SHA256-expands a 32-byte IKM under info into a fresh
// 32-byte key. Matches C pigeon_diversify_key.
func ExpandKey(ikm []byte, info string) ([]byte, error) {
	if len(ikm) != 32 {
		return nil, errors.New("cwire: ExpandKey: ikm must be 32 bytes")
	}
	infoB := []byte(info)
	var out [32]C.uint8_t
	if C.pigeon_diversify_key(
		(*C.uint8_t)(unsafe.Pointer(&ikm[0])),
		(*C.uint8_t)(unsafe.Pointer(&infoB[0])), C.size_t(len(infoB)),
		&out[0],
	) != 0 {
		return nil, errors.New("cwire: ExpandKey: pigeon_diversify_key failed")
	}
	return C.GoBytes(unsafe.Pointer(&out[0]), 32), nil
}

// StreamChannel returns a ModeStrict AEAD channel for a named stream
// (empty name = primary / anonymous stream). Independent counters per
// name: concurrent streams cannot wedge each other.
func (m *SessionMaterial) StreamChannel(name string) (*Channel, error) {
	if m == nil {
		return nil, errors.New("cwire: StreamChannel: nil material")
	}
	info := aeadStreamInfoPrefix + name
	sk, err := ExpandKey(m.SendKey, info)
	if err != nil {
		return nil, err
	}
	rk, err := ExpandKey(m.RecvKey, info)
	if err != nil {
		return nil, err
	}
	return newChannel(sk, rk, "stream")
}

// DatagramChannel returns a ModeDatagrams AEAD channel for all
// connection-level datagrams (gap-tolerant recv_seq).
func (m *SessionMaterial) DatagramChannel() (*Channel, error) {
	if m == nil {
		return nil, errors.New("cwire: DatagramChannel: nil material")
	}
	sk, err := ExpandKey(m.SendKey, aeadDatagramInfo)
	if err != nil {
		return nil, err
	}
	rk, err := ExpandKey(m.RecvKey, aeadDatagramInfo)
	if err != nil {
		return nil, err
	}
	return newChannel(sk, rk, "datagram")
}

// DeriveSessionMaterial derives directional session keys from a
// PairingRecord and the per-session activation nonce (🎯T44.1):
//   - Client (isBackend=false): send="client->backend", recv="backend->client"
//   - Backend (isBackend=true):  send="backend->client", recv="client->backend"
//
// HKDF info is direction-label || nonce. Callers then open sub-channels
// via StreamChannel / DatagramChannel (🎯T53).
func DeriveSessionMaterial(rec *PairingRecordV1, isBackend bool, nonce []byte) (*SessionMaterial, error) {
	if rec == nil {
		return nil, errors.New("cwire: DeriveSessionMaterial: nil record")
	}
	if len(rec.LocalPrivKey) != 32 || len(rec.PeerPubKey) != 32 {
		return nil, errors.New("cwire: DeriveSessionMaterial: keys must be 32 bytes")
	}
	if len(nonce) != nonceLen {
		return nil, fmt.Errorf("cwire: DeriveSessionMaterial: nonce must be %d bytes", nonceLen)
	}

	var cRec C.pigeon_v1_pairing_record
	copy((*[32]byte)(unsafe.Pointer(&cRec.local_private_key[0]))[:], rec.LocalPrivKey)
	copy((*[32]byte)(unsafe.Pointer(&cRec.peer_public_key[0]))[:], rec.PeerPubKey)

	const clientToBackend = "client->backend"
	const backendToClient = "backend->client"

	var sendLabel, recvLabel string
	if isBackend {
		sendLabel, recvLabel = backendToClient, clientToBackend
	} else {
		sendLabel, recvLabel = clientToBackend, backendToClient
	}
	sendInfo := append([]byte(sendLabel), nonce...)
	recvInfo := append([]byte(recvLabel), nonce...)

	var sendKey [32]C.uint8_t
	var recvKey [32]C.uint8_t

	if C.pigeon_derive_session_key(
		&cRec.local_private_key[0],
		&cRec.peer_public_key[0],
		(*C.uint8_t)(unsafe.Pointer(&sendInfo[0])), C.size_t(len(sendInfo)),
		&sendKey[0]) != 0 {
		return nil, errors.New("cwire: DeriveSessionMaterial: derive send key failed")
	}
	if C.pigeon_derive_session_key(
		&cRec.local_private_key[0],
		&cRec.peer_public_key[0],
		(*C.uint8_t)(unsafe.Pointer(&recvInfo[0])), C.size_t(len(recvInfo)),
		&recvKey[0]) != 0 {
		return nil, errors.New("cwire: DeriveSessionMaterial: derive recv key failed")
	}

	return &SessionMaterial{
		SendKey: C.GoBytes(unsafe.Pointer(&sendKey[0]), 32),
		RecvKey: C.GoBytes(unsafe.Pointer(&recvKey[0]), 32),
	}, nil
}

// DeriveSessionChannel returns a v1 ModeStrict Channel holding the raw
// ECDH session keys (direction||nonce). Prefer DeriveSessionMaterial +
// StreamChannel/DatagramChannel; no session can be built from a Channel.
func DeriveSessionChannel(rec *PairingRecordV1, isBackend bool, nonce []byte) (*Channel, error) {
	m, err := DeriveSessionMaterial(rec, isBackend, nonce)
	if err != nil {
		return nil, err
	}
	return newChannel(m.SendKey, m.RecvKey, "stream")
}

// cwireGoResolve / resolveHandle / newResolveHandle live in listener.go —
// both slices share the same pigeon_resolve_device_fn bridge, owned by the
// Listener side.
