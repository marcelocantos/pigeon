// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package cwire

// #include "pigeon.h"
// #include <stdlib.h>
// #include <string.h>
//
// typedef struct cwire_go_udata { uintptr_t handle; } cwire_go_udata;
// extern cwire_go_udata *cwire_alloc_go_udata(uintptr_t handle);
// extern void cwire_free_go_udata(cwire_go_udata *u);
// extern void cwire_make_go_transport(void *udata, pigeon_transport *out);
// extern int cwire_pairing_new(int responder, pigeon_pairing_token *token,
//                              const uint8_t *static_public, void *identity_udata,
//                              const uint8_t *challenge,
//                              const pigeon_transport *transport, pigeon_pairing **out);
// extern int cwire_pairing_admit_check(pigeon_pairing_token *token,
//                                      const uint8_t *static_public, void *identity_udata,
//                                      const uint8_t *challenge,
//                                      const uint8_t *message1, size_t message1_len);
//
// static void *cwire_calloc_responder(void) { return calloc(1, sizeof(pigeon_responder_machine)); }
// static void *cwire_calloc_initiator(void) { return calloc(1, sizeof(pigeon_initiator_machine)); }
//
// // Token args built on the C stack (they would otherwise hold Go pointers).
// static int cwire_pairing_token_new(const uint8_t *responder_static, const char *relay_id,
//                                    const char *relay_url, uint64_t expiry,
//                                    pigeon_pairing_token **out) {
//     pigeon_pairing_token_args a = {
//         .responder_static_public = responder_static,
//         .relay_instance_id = relay_id,
//         .relay_url = relay_url,
//         .expiry = expiry,
//     };
//     return pigeon_pairing_token_new(&a, out);
// }
import "C"

import (
	"errors"
	"fmt"
	"runtime/cgo"
	"sync"
	"time"
	"unsafe"

	"github.com/marcelocantos/pigeon/crypto"
)

// Protocol v2 pairing (docs/protocol-v2.md section 8) over the C core:
// tokens, the Noise_IKpsk2 "pair" handshake, the confirmation code,
// verdicts and the stored pairing record. The handshake and every record
// are implemented once, in c/src/pairing.c; this file only moves bytes
// and maps errors.

// staticKeyLen is the size of an X25519 public key.
const staticKeyLen = C.PIGEON_NOISE_KEY_LEN

// Errors from the pairing core. Each wraps the condition of
// docs/protocol-v2.md section 14; none says which check failed.
var (
	ErrPairingRejected  = errors.New("pairing rejected")
	ErrTokenExpired     = errors.New("pairing token expired")
	ErrTokenUsed        = errors.New("pairing token already used")
	ErrTokenMalformed   = errors.New("malformed pairing token")
	ErrPairingHandshake = errors.New("pairing handshake failed")
	ErrPairingState     = errors.New("pairing call out of order")
	ErrPairingAborted   = errors.New("pairing aborted")
	ErrPairingProtocol  = errors.New("pairing protocol error")
)

func pairingError(op string, rv C.int) error {
	var base error
	switch rv {
	case C.PIGEON_ERR_REJECTED:
		base = ErrPairingRejected
	case C.PIGEON_ERR_TOKEN_EXPIRED:
		base = ErrTokenExpired
	case C.PIGEON_ERR_TOKEN_USED:
		base = ErrTokenUsed
	case C.PIGEON_ERR_MALFORMED:
		base = ErrTokenMalformed
	case C.PIGEON_ERR_HANDSHAKE, C.PIGEON_ERR_TIMEOUT:
		base = ErrPairingHandshake
	case C.PIGEON_ERR_STATE:
		base = ErrPairingState
	case C.PIGEON_ERR_ABORTED:
		base = ErrPairingAborted
	case C.PIGEON_ERR_PROTOCOL, C.PIGEON_ERR_AUTH:
		base = ErrPairingProtocol
	default:
		return fmt.Errorf("cwire: %s failed (%d)", op, int(rv))
	}
	return fmt.Errorf("cwire: %s: %w", op, base)
}

// --- Token ---

// PairingToken is the QR token (section 8.2). It owns its psk; Free
// wipes it. A responder's token is consumed by the first pairing whose
// confirm record verifies.
type PairingToken struct {
	mu sync.Mutex
	c  *C.pigeon_pairing_token
}

// NewPairingTokenArgs configures NewPairingToken.
type NewPairingTokenArgs struct {
	ResponderStaticPublic []byte // the responder's Identity.PublicKey()
	RelayInstanceID       string // the relay-assigned instance ID P
	RelayURL              string
	Expiry                time.Time
}

// NewPairingToken mints a token with a fresh psk from the C core's
// CSPRNG.
func NewPairingToken(args *NewPairingTokenArgs) (*PairingToken, error) {
	if args == nil || len(args.ResponderStaticPublic) != staticKeyLen {
		return nil, errors.New("cwire: NewPairingToken: responder static key must be 32 bytes")
	}
	if args.Expiry.Unix() <= 0 {
		return nil, errors.New("cwire: NewPairingToken: expiry is required")
	}
	cid := C.CString(args.RelayInstanceID)
	defer C.free(unsafe.Pointer(cid))
	curl := C.CString(args.RelayURL)
	defer C.free(unsafe.Pointer(curl))
	var t *C.pigeon_pairing_token
	rv := C.cwire_pairing_token_new((*C.uint8_t)(unsafe.Pointer(&args.ResponderStaticPublic[0])),
		cid, curl, C.uint64_t(args.Expiry.Unix()), &t)
	if rv != C.PIGEON_OK {
		return nil, pairingError("pigeon_pairing_token_new", rv)
	}
	return &PairingToken{c: t}, nil
}

// DecodePairingToken decodes the base64url-nopad text of a token. It
// does not check the expiry.
func DecodePairingToken(text string) (*PairingToken, error) {
	if text == "" {
		return nil, fmt.Errorf("cwire: decode token: %w", ErrTokenMalformed)
	}
	ct := C.CString(text)
	defer C.free(unsafe.Pointer(ct))
	var t *C.pigeon_pairing_token
	rv := C.pigeon_pairing_token_decode_text(ct, C.size_t(len(text)), &t)
	if rv != C.PIGEON_OK {
		return nil, pairingError("decode token", rv)
	}
	return &PairingToken{c: t}, nil
}

// DecodePairingTokenBinary decodes a token's binary form.
func DecodePairingTokenBinary(b []byte) (*PairingToken, error) {
	if len(b) == 0 {
		return nil, fmt.Errorf("cwire: decode token: %w", ErrTokenMalformed)
	}
	var t *C.pigeon_pairing_token
	rv := C.pigeon_pairing_token_decode((*C.uint8_t)(unsafe.Pointer(&b[0])), C.size_t(len(b)), &t)
	if rv != C.PIGEON_OK {
		return nil, pairingError("decode token", rv)
	}
	return &PairingToken{c: t}, nil
}

func (t *PairingToken) handle() (*C.pigeon_pairing_token, error) {
	if t == nil || t.c == nil {
		return nil, errors.New("cwire: pairing token freed")
	}
	return t.c, nil
}

// Text returns the base64url-nopad form the QR code carries.
// ErrTokenUsed once the psk has been consumed.
func (t *PairingToken) Text() (string, error) {
	t.mu.Lock()
	defer t.mu.Unlock()
	c, err := t.handle()
	if err != nil {
		return "", err
	}
	buf := (*C.char)(C.malloc(C.PIGEON_PAIRING_TOKEN_TEXT_CAP))
	defer func() {
		C.pigeon_secure_zero(unsafe.Pointer(buf), C.PIGEON_PAIRING_TOKEN_TEXT_CAP)
		C.free(unsafe.Pointer(buf))
	}()
	rv := C.pigeon_pairing_token_encode_text(c, buf, C.PIGEON_PAIRING_TOKEN_TEXT_CAP)
	if rv != C.PIGEON_OK {
		return "", pairingError("encode token", rv)
	}
	return C.GoString(buf), nil
}

// Binary returns the token's binary form.
func (t *PairingToken) Binary() ([]byte, error) {
	t.mu.Lock()
	defer t.mu.Unlock()
	c, err := t.handle()
	if err != nil {
		return nil, err
	}
	buf := make([]byte, C.PIGEON_PAIRING_TOKEN_MAX_LEN)
	var n C.size_t
	rv := C.pigeon_pairing_token_encode(c, (*C.uint8_t)(unsafe.Pointer(&buf[0])), C.size_t(len(buf)), &n)
	if rv != C.PIGEON_OK {
		return nil, pairingError("encode token", rv)
	}
	return buf[:n], nil
}

// Expiry is the token's expiry.
func (t *PairingToken) Expiry() time.Time {
	t.mu.Lock()
	defer t.mu.Unlock()
	if t.c == nil {
		return time.Time{}
	}
	return time.Unix(int64(C.pigeon_pairing_token_expiry(t.c)), 0)
}

// Expired reports whether the token has expired at now.
func (t *PairingToken) Expired(now time.Time) bool {
	t.mu.Lock()
	defer t.mu.Unlock()
	return t.c == nil || bool(C.pigeon_pairing_token_expired(t.c, C.uint64_t(now.Unix())))
}

// Used reports whether the psk has been consumed.
func (t *PairingToken) Used() bool {
	t.mu.Lock()
	defer t.mu.Unlock()
	return t.c == nil || bool(C.pigeon_pairing_token_used(t.c))
}

// RelayInstanceID is the relay-assigned instance ID P.
func (t *PairingToken) RelayInstanceID() string {
	t.mu.Lock()
	defer t.mu.Unlock()
	if t.c == nil {
		return ""
	}
	return C.GoString(C.pigeon_pairing_token_relay_instance_id(t.c))
}

// RelayURL is the relay URL.
func (t *PairingToken) RelayURL() string {
	t.mu.Lock()
	defer t.mu.Unlock()
	if t.c == nil {
		return ""
	}
	return C.GoString(C.pigeon_pairing_token_relay_url(t.c))
}

// ResponderStatic is the responder's static public key.
func (t *PairingToken) ResponderStatic() []byte {
	t.mu.Lock()
	defer t.mu.Unlock()
	if t.c == nil {
		return nil
	}
	out := make([]byte, staticKeyLen)
	C.pigeon_pairing_token_responder_static(t.c, (*C.uint8_t)(unsafe.Pointer(&out[0])))
	return out
}

// Free wipes the psk and releases the token. Every ceremony using it
// must have been freed first. Safe to call more than once.
func (t *PairingToken) Free() {
	if t == nil {
		return
	}
	t.mu.Lock()
	defer t.mu.Unlock()
	if t.c != nil {
		C.pigeon_pairing_token_free(t.c)
		t.c = nil
	}
}

// --- Frame pipes ---

// FramePipe is the bridged primary stream of a pairing connection
// (pigeon.PairingPipe, or an in-memory pipe in tests): length-prefixed
// frames. ReadFrame must refuse a frame over MaxPairingFrame without
// allocating it, and return io.EOF for a clean end of the peer's
// direction.
type FramePipe interface {
	ReadFrame() ([]byte, error)
	WriteFrame([]byte) error
	CloseWrite() error
}

// framePipeTransport serves one FramePipe as the single stream of a
// GoTransport. The stream handle is a C allocation so it can live in C
// memory (the ceremony keeps it).
type framePipeTransport struct {
	pipe   FramePipe
	mu     sync.Mutex
	handle unsafe.Pointer
	served bool
}

func newFramePipeTransport(pipe FramePipe) *framePipeTransport {
	return &framePipeTransport{pipe: pipe, handle: C.malloc(1)}
}

func (t *framePipeTransport) stream() (unsafe.Pointer, error) {
	t.mu.Lock()
	defer t.mu.Unlock()
	if t.served || t.handle == nil {
		return nil, errors.New("cwire: pairing pipe has one stream")
	}
	t.served = true
	return t.handle, nil
}

func (t *framePipeTransport) OpenStream() (unsafe.Pointer, error)   { return t.stream() }
func (t *framePipeTransport) AcceptStream() (unsafe.Pointer, error) { return t.stream() }

func (t *framePipeTransport) SendOnStream(_ unsafe.Pointer, msg []byte) error {
	return t.pipe.WriteFrame(msg)
}

func (t *framePipeTransport) RecvOnStream(_ unsafe.Pointer) ([]byte, error) {
	return t.pipe.ReadFrame()
}

func (t *framePipeTransport) CloseStream(_ unsafe.Pointer) error { return t.pipe.CloseWrite() }

// ResetStream: a pairing pipe has no reset of its own; the ceremony's
// caller aborts the connection.
func (t *framePipeTransport) ResetStream(_ unsafe.Pointer) error { return t.pipe.CloseWrite() }

// Abort aborts the pipe's connection when the pipe can (pigeon.PairingPipe
// closes it with application error 0x1); the core calls it on every
// pairing abort (docs/protocol-v2.md section 14).
func (t *framePipeTransport) Abort(_ uint64) {
	if a, ok := t.pipe.(interface{ Abort() error }); ok {
		_ = a.Abort()
	}
}

func (t *framePipeTransport) SendDatagram(_ []byte) error {
	return errors.New("cwire: no datagrams on a pairing pipe")
}

func (t *framePipeTransport) RecvDatagram() ([]byte, error) {
	return nil, errors.New("cwire: no datagrams on a pairing pipe")
}

func (t *framePipeTransport) free() {
	t.mu.Lock()
	defer t.mu.Unlock()
	if t.handle != nil {
		C.free(t.handle)
		t.handle = nil
	}
}

// --- Ceremony ---

// PairingArgs configures NewPairingInitiator and NewPairingResponder.
type PairingArgs struct {
	// Pipe is the bridged primary stream.
	Pipe FramePipe
	// Token: the decoded token on the initiator; the minted one on the
	// responder (its psk is consumed by a successful confirm). It must
	// outlive the Pairing.
	Token *PairingToken
	// Identity is this side's long-term static key. The C core calls its
	// ECDH during the handshake; the private key never crosses into C.
	Identity crypto.Identity
	// Challenge (initiator only, required) is the relay's admission
	// challenge R (AdmitChallengeLen bytes), message 1's payload
	// (docs/protocol-v2.md section 5.5).
	Challenge []byte
}

// Pairing is one pairing ceremony on one connection. Calls must not
// overlap; Free after the last one has returned.
type Pairing struct {
	c        *C.pigeon_pairing
	ref      *GoTransportRef
	tr       *framePipeTransport
	identity cgo.Handle
	idBox    *C.cwire_go_udata
}

func newPairing(responder bool, args *PairingArgs) (*Pairing, error) {
	if args == nil || args.Pipe == nil || args.Token == nil || args.Identity == nil {
		return nil, errors.New("cwire: pairing: Pipe, Token and Identity are required")
	}
	pub := args.Identity.PublicKey()
	if len(pub) != staticKeyLen {
		return nil, errors.New("cwire: pairing: identity public key must be 32 bytes")
	}
	if !responder && len(args.Challenge) != AdmitChallengeLen {
		return nil, errors.New("cwire: pairing: the initiator needs the relay's 32-byte admission challenge")
	}
	token, err := args.Token.handle()
	if err != nil {
		return nil, err
	}
	var challenge *C.uint8_t
	if !responder {
		challenge = (*C.uint8_t)(C.CBytes(args.Challenge))
		defer C.free(unsafe.Pointer(challenge))
	}
	p := &Pairing{tr: newFramePipeTransport(args.Pipe)}
	p.ref = NewGoTransportRef(p.tr)
	p.identity = cgo.NewHandle(args.Identity)
	p.idBox = C.cwire_alloc_go_udata(C.uintptr_t(p.identity))

	var t C.pigeon_transport
	C.cwire_make_go_transport(unsafe.Pointer(p.ref.cudata), &t)
	role := C.int(0)
	if responder {
		role = 1
	}
	rv := C.cwire_pairing_new(role, token, (*C.uint8_t)(unsafe.Pointer(&pub[0])),
		unsafe.Pointer(p.idBox), challenge, &t, &p.c)
	if rv != C.PIGEON_OK {
		p.Free()
		return nil, pairingError("pairing new", rv)
	}
	return p, nil
}

// NewPairingInitiator starts the initiator side. It fails with
// ErrTokenExpired before any I/O when the token has expired.
func NewPairingInitiator(args *PairingArgs) (*Pairing, error) {
	return newPairing(false, args)
}

// NewPairingResponder starts one responder handshake attempt.
func NewPairingResponder(args *PairingArgs) (*Pairing, error) {
	return newPairing(true, args)
}

// Handshake runs this side's handshake: messages 1 and 2 and the confirm
// record. Afterwards the code exists (and, on the responder, the token's
// psk is consumed).
func (p *Pairing) Handshake() error {
	if p == nil || p.c == nil {
		return ErrPairingState
	}
	if rv := C.pigeon_pairing_handshake(p.c); rv != C.PIGEON_OK {
		return pairingError("pairing handshake", rv)
	}
	return nil
}

// Code returns the 6-digit confirmation code; ErrPairingState before the
// handshake has completed.
func (p *Pairing) Code() (string, error) {
	if p == nil || p.c == nil {
		return "", ErrPairingState
	}
	var buf [C.PIGEON_PAIRING_CODE_LEN + 1]C.char
	if rv := C.pigeon_pairing_code(p.c, &buf[0]); rv != C.PIGEON_OK {
		return "", pairingError("pairing code", rv)
	}
	return C.GoString(&buf[0]), nil
}

// PeerStatic returns the peer's authenticated static public key.
func (p *Pairing) PeerStatic() ([]byte, error) {
	if p == nil || p.c == nil {
		return nil, ErrPairingState
	}
	out := make([]byte, staticKeyLen)
	if rv := C.pigeon_pairing_peer_static(p.c, (*C.uint8_t)(unsafe.Pointer(&out[0]))); rv != C.PIGEON_OK {
		return nil, pairingError("pairing peer static", rv)
	}
	return out, nil
}

// Finish sends this side's verdict and, when it accepts, reads the
// peer's, then closes the primary stream. It returns the pairing record
// when both sides accepted, and ErrPairingRejected (nothing stored) when
// either rejected. The record is produced by the C core's encoder and
// checked by crypto.UnmarshalPairingRecord against localStaticPublic.
func (p *Pairing) Finish(accept bool, localStaticPublic []byte) (*crypto.PairingRecord, error) {
	if p == nil || p.c == nil {
		return nil, ErrPairingState
	}
	rec := (*C.pigeon_pairing_record)(C.calloc(1, C.sizeof_pigeon_pairing_record))
	defer func() {
		C.pigeon_pairing_record_wipe(rec)
		C.free(unsafe.Pointer(rec))
	}()
	if rv := C.pigeon_pairing_finish(p.c, C.bool(accept), rec); rv != C.PIGEON_OK {
		return nil, pairingError("pairing finish", rv)
	}
	enc := (*C.uint8_t)(C.malloc(C.PIGEON_PAIRING_RECORD_MAX_LEN))
	defer func() {
		C.pigeon_secure_zero(unsafe.Pointer(enc), C.PIGEON_PAIRING_RECORD_MAX_LEN)
		C.free(unsafe.Pointer(enc))
	}()
	var n C.size_t
	if rv := C.pigeon_pairing_record_encode(rec, enc, C.PIGEON_PAIRING_RECORD_MAX_LEN, &n); rv != C.PIGEON_OK {
		return nil, pairingError("pairing record encode", rv)
	}
	data := C.GoBytes(unsafe.Pointer(enc), C.int(n))
	defer clear(data)
	return crypto.UnmarshalPairingRecord(data, localStaticPublic)
}

// Aborted reports whether the ceremony has aborted.
func (p *Pairing) Aborted() bool {
	return p == nil || p.c == nil || bool(C.pigeon_pairing_aborted(p.c))
}

// Free wipes the ceremony's keys and releases it and its bridges. Safe
// to call more than once.
func (p *Pairing) Free() {
	if p == nil {
		return
	}
	if p.c != nil {
		C.pigeon_pairing_free(p.c)
		p.c = nil
	}
	if p.ref != nil {
		p.ref.Close()
		p.ref = nil
	}
	if p.tr != nil {
		p.tr.free()
		p.tr = nil
	}
	if p.idBox != nil {
		C.cwire_free_go_udata(p.idBox)
		p.idBox = nil
	}
	if p.identity != 0 {
		p.identity.Delete()
		p.identity = 0
	}
}

// --- Generated ceremony machines (🎯T60.4 conformance) ---

// ResponderState mirrors pigeon_responder_state. String values match the
// YAML names so they round-trip across Go / C / TLA+.
type ResponderState int

const (
	ResponderIdle ResponderState = iota
	ResponderRegisteringRelay
	ResponderWaitingForMessage1
	ResponderAwaitingConfirm
	ResponderAwaitingUserVerdict
	ResponderAwaitingPeerVerdict
	ResponderRejected
	ResponderPaired
	ResponderAborted
)

var responderStateNames = [...]string{
	"Idle", "RegisteringRelay", "WaitingForMessage1", "AwaitingConfirm",
	"AwaitingUserVerdict", "AwaitingPeerVerdict", "Rejected", "Paired", "Aborted",
}

func (s ResponderState) String() string {
	if s < 0 || int(s) >= len(responderStateNames) {
		return "Unknown"
	}
	return responderStateNames[s]
}

// InitiatorState mirrors pigeon_initiator_state.
type InitiatorState int

const (
	InitiatorIdle InitiatorState = iota
	InitiatorConnectingRelay
	InitiatorAborted
	InitiatorAwaitingMessage2
	InitiatorAwaitingUserVerdict
	InitiatorAwaitingPeerVerdict
	InitiatorRejected
	InitiatorPaired
)

var initiatorStateNames = [...]string{
	"Idle", "ConnectingRelay", "Aborted", "AwaitingMessage2",
	"AwaitingUserVerdict", "AwaitingPeerVerdict", "Rejected", "Paired",
}

func (s InitiatorState) String() string {
	if s < 0 || int(s) >= len(initiatorStateNames) {
		return "Unknown"
	}
	return initiatorStateNames[s]
}

// ResponderMachine wraps the generated pigeon_responder_machine.
type ResponderMachine struct {
	c *C.pigeon_responder_machine
}

// NewResponderMachine allocates an initialised machine; Free releases it.
func NewResponderMachine() *ResponderMachine {
	m := &ResponderMachine{c: (*C.pigeon_responder_machine)(C.cwire_calloc_responder())}
	C.pigeon_responder_machine_init(m.c)
	return m
}

// State returns the current state.
func (m *ResponderMachine) State() ResponderState { return ResponderState(m.c.state) }

// Free releases the machine.
func (m *ResponderMachine) Free() {
	if m.c != nil {
		C.free(unsafe.Pointer(m.c))
		m.c = nil
	}
}

// InitiatorMachine wraps the generated pigeon_initiator_machine.
type InitiatorMachine struct {
	c *C.pigeon_initiator_machine
}

// NewInitiatorMachine allocates an initialised machine; Free releases it.
func NewInitiatorMachine() *InitiatorMachine {
	m := &InitiatorMachine{c: (*C.pigeon_initiator_machine)(C.cwire_calloc_initiator())}
	C.pigeon_initiator_machine_init(m.c)
	return m
}

// State returns the current state.
func (m *InitiatorMachine) State() InitiatorState { return InitiatorState(m.c.state) }

// Free releases the machine.
func (m *InitiatorMachine) Free() {
	if m.c != nil {
		C.free(unsafe.Pointer(m.c))
		m.c = nil
	}
}

// PairingAdmitCheck is the responder's admission check for a pairing
// instance (docs/protocol-v2.md section 5.5): the ceremony is open (the
// token unexpired and unused), and message1 is 128 bytes, decrypts
// under the token's prologue and identity's key, and carries exactly
// challenge as its payload. It keeps no state and sends nothing. nil
// admits.
func PairingAdmitCheck(token *PairingToken, identity crypto.Identity, challenge, message1 []byte) error {
	if token == nil || identity == nil || len(challenge) != AdmitChallengeLen || len(message1) == 0 {
		return ErrPairingHandshake
	}
	id, err := newIdentityBox(identity)
	if err != nil {
		return err
	}
	defer id.free()
	token.mu.Lock()
	defer token.mu.Unlock()
	if token.c == nil {
		return ErrTokenUsed
	}
	cc := (*C.uint8_t)(C.CBytes(challenge))
	defer C.free(unsafe.Pointer(cc))
	cm := (*C.uint8_t)(C.CBytes(message1))
	defer C.free(unsafe.Pointer(cm))
	rv := C.cwire_pairing_admit_check(token.c, id.pub, unsafe.Pointer(id.box), cc, cm, C.size_t(len(message1)))
	if rv != C.PIGEON_OK {
		return pairingError("pairing admit", rv)
	}
	return nil
}
