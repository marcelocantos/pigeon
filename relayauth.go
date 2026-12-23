// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

// Relay ownership proof (🎯T73.10, audit H5).
//
// An instance ID is base64url-nopad(SHA-256(X25519 static public key)[:16])
// (crypto.InstanceIDFromPublicKey). Registering or listening on such an ID
// requires proof of the matching private key. After a register greeting
// with a non-empty instance ID, or any listen greeting, and after the
// bearer-token check has passed, the primary stream carries one more
// framed round trip:
//
//	relay → peer: R              32-byte ephemeral X25519 public key
//	peer → relay: S || tag       S = 32-byte static public key, tag = 32 bytes
//
//	key = HKDF-SHA256(ikm = X25519(s, R), salt = empty, info = "pigeon/v2/relay-auth")
//	E   = TLS-Exporter("EXPORTER-pigeon/v2/relay-auth", empty context, 32)
//	tag = HMAC-SHA256(key, role || uvarint(len(id)) || id || R || S || E)
//
// role is 0x01 for register and 0x02 for listen. E is the TLS 1.3
// exporter (RFC 8446 section 7.5) of the connection between the peer and
// the relay, which each end computes from its own side of that
// connection (🎯T97.15). A proof made on one connection therefore fails
// on any other: a relay the peer also uses cannot pass another relay's
// challenge to the peer and forward the answer. The relay checks that
// id == InstanceIDFromPublicKey(S), recomputes the tag from its ephemeral
// private key and S, and compares in constant time. An all-zero DH result
// is rejected. Any failure closes the connection. relayAuthTimeout bounds
// the round trip.
//
// A register with an empty instance ID skips the proof: the relay assigns
// a random ID (used for pairing-time instances) and appends a random
// 32-byte listen capability to the register ack (ack = id || capability).
// A listen on a relay-assigned ID answers the same challenge with that
// capability in place of S || tag, which binds it to its registrant.
//
// The existing ack (the instance ID) follows the proof unchanged.

import (
	"crypto/ecdh"
	"crypto/hmac"
	"crypto/rand"
	"crypto/sha256"
	"crypto/subtle"
	"crypto/tls"
	"encoding/binary"
	"errors"
	"fmt"
	"io"
	"time"

	"github.com/marcelocantos/pigeon/crypto"
)

const (
	// relayAuthInfo is the HKDF info label for the relay-auth MAC key.
	relayAuthInfo = "pigeon/v2/relay-auth"

	// relayAuthRoleRegister and relayAuthRoleListen are the role bytes
	// bound into the tag, so a register proof cannot be replayed as a
	// listen proof or vice versa.
	relayAuthRoleRegister byte = 0x01
	relayAuthRoleListen   byte = 0x02

	// x25519KeySize is the size of an X25519 public key.
	x25519KeySize = 32

	// relayAuthProofSize is the size of the key proof S || tag.
	relayAuthProofSize = x25519KeySize + sha256.Size

	// listenCapabilitySize is the size of the random capability the
	// relay returns for a relay-assigned instance ID.
	listenCapabilitySize = 32

	// relayAuthTimeout bounds the challenge/proof round trip.
	relayAuthTimeout = 10 * time.Second

	// relayAuthExporterLabel is the TLS exporter label of the channel
	// binding E (docs/protocol-v2.md section 5.3), exported with an
	// empty context.
	relayAuthExporterLabel = "EXPORTER-pigeon/v2/relay-auth"

	// relayAuthBindingSize is the length of E.
	relayAuthBindingSize = 32
)

// errRelayAuthRejected is returned when a proof or capability does not
// verify. It deliberately carries no detail about which check failed.
var errRelayAuthRejected = errors.New("relay auth: proof rejected")

// relayCredential is what a backend presents when the relay challenges
// a register or listen. identity proves ownership of a key-derived
// instance ID; listenCapability (from the register ack) binds a listen
// to a relay-assigned ID. A register with an empty ID needs neither.
type relayCredential struct {
	identity         crypto.Identity
	listenCapability []byte
}

// relayAuthBinding is the channel binding E of a relay connection: the
// TLS 1.3 exporter with relayAuthExporterLabel and an empty context.
// Both ends get the same value from their own connection state.
func relayAuthBinding(cs *tls.ConnectionState) ([]byte, error) {
	if cs.Version != tls.VersionTLS13 {
		return nil, fmt.Errorf("relay auth: connection is not TLS 1.3 (version %#x)", cs.Version)
	}
	e, err := cs.ExportKeyingMaterial(relayAuthExporterLabel, nil, relayAuthBindingSize)
	if err != nil {
		return nil, fmt.Errorf("relay auth: export channel binding: %w", err)
	}
	return e, nil
}

// relayAuthBinder is a relay session that can export its connection's
// channel binding. quicSession and wtSession implement it; a session
// that does not cannot be challenged, so register and listen fail.
type relayAuthBinder interface {
	relayAuthBinding() ([]byte, error)
}

func (s *quicSession) relayAuthBinding() ([]byte, error) {
	cs := s.conn.ConnectionState().TLS
	return relayAuthBinding(&cs)
}

func (s *wtSession) relayAuthBinding() ([]byte, error) {
	cs := s.session.SessionState().ConnectionState.TLS
	return relayAuthBinding(&cs)
}

// sessionRelayAuthBinding returns sess's channel binding.
func sessionRelayAuthBinding(sess relaySession) ([]byte, error) {
	b, ok := sess.(relayAuthBinder)
	if !ok {
		return nil, errors.New("relay auth: connection has no TLS channel binding")
	}
	return b.relayAuthBinding()
}

// relayAuthTag computes
// HMAC-SHA256(key, role || uvarint(len(id)) || id || R || S || E).
func relayAuthTag(key []byte, role byte, instanceID string, challenge, staticPub, binding []byte) []byte {
	mac := hmac.New(sha256.New, key)
	mac.Write([]byte{role})
	mac.Write(binary.AppendUvarint(nil, uint64(len(instanceID))))
	mac.Write([]byte(instanceID))
	mac.Write(challenge)
	mac.Write(staticPub)
	mac.Write(binding)
	return mac.Sum(nil)
}

// relayAuthProof builds the peer's reply S || tag for challenge R on the
// connection whose channel binding is binding. The private key never
// leaves id: the DH and HKDF run inside Identity.DeriveSharedSecret,
// whose HKDF (empty salt, 32-byte output) is exactly the relay-auth key
// derivation.
func relayAuthProof(id crypto.Identity, role byte, instanceID string, challenge, binding []byte) ([]byte, error) {
	if len(binding) != relayAuthBindingSize {
		return nil, fmt.Errorf("relay auth: channel binding is %d bytes, want %d", len(binding), relayAuthBindingSize)
	}
	key, err := id.DeriveSharedSecret(challenge, []byte(relayAuthInfo))
	if err != nil {
		return nil, fmt.Errorf("relay auth: derive key: %w", err)
	}
	defer clear(key)
	staticPub := id.PublicKey()
	if len(staticPub) != x25519KeySize {
		return nil, fmt.Errorf("relay auth: identity public key is %d bytes, want %d", len(staticPub), x25519KeySize)
	}
	proof := make([]byte, 0, relayAuthProofSize)
	proof = append(proof, staticPub...)
	proof = append(proof, relayAuthTag(key, role, instanceID, challenge, staticPub, binding)...)
	return proof, nil
}

// verifyRelayAuthProof checks a peer's S || tag against the relay's
// ephemeral key for the given role and instance ID, on the connection
// whose channel binding is binding.
func verifyRelayAuthProof(eph *ecdh.PrivateKey, role byte, instanceID string, proof, binding []byte) error {
	if len(proof) != relayAuthProofSize || len(binding) != relayAuthBindingSize {
		return errRelayAuthRejected
	}
	staticPub, tag := proof[:x25519KeySize], proof[x25519KeySize:]
	if crypto.InstanceIDFromPublicKey(staticPub) != instanceID {
		return errRelayAuthRejected
	}
	pub, err := ecdh.X25519().NewPublicKey(staticPub)
	if err != nil {
		return errRelayAuthRejected
	}
	// crypto/ecdh's X25519 ECDH fails on an all-zero shared secret
	// (low-order S), which is the all-zero DH rejection the protocol
	// requires.
	key, err := crypto.DeriveSessionKey(eph, pub, []byte(relayAuthInfo))
	if err != nil {
		return errRelayAuthRejected
	}
	defer clear(key)
	want := relayAuthTag(key, role, instanceID, eph.PublicKey().Bytes(), staticPub, binding)
	if !hmac.Equal(tag, want) {
		return errRelayAuthRejected
	}
	return nil
}

// challengeRelayPeer sends a fresh ephemeral public key on the primary
// stream and returns the ephemeral private key with the peer's reply.
// If the round trip outlasts relayAuthTimeout the session is closed,
// which unblocks the pending read. The peer is not yet authenticated, so
// the round trip holds one of the hub's handshaking slots.
func challengeRelayPeer(h *hub, sess relaySession) (*ecdh.PrivateKey, []byte, error) {
	if !h.handshaking.take(h.lim().MaxHandshaking) {
		return nil, nil, fmt.Errorf("relay auth: %w", errRelayBusy)
	}
	defer h.handshaking.release()
	eph, err := ecdh.X25519().GenerateKey(rand.Reader)
	if err != nil {
		return nil, nil, fmt.Errorf("relay auth: generate challenge: %w", err)
	}
	timer := time.AfterFunc(relayAuthTimeout, func() { _ = sess.Close() })
	var reply []byte
	err = sess.WriteMessage(eph.PublicKey().Bytes())
	if err == nil {
		reply, err = sess.ReadMessage()
	}
	if !timer.Stop() {
		return nil, nil, errors.New("relay auth: deadline exceeded")
	}
	if err != nil {
		return nil, nil, fmt.Errorf("relay auth: exchange: %w", err)
	}
	return eph, reply, nil
}

// registerOnHub admits a register greeting whose bearer token has
// already been checked. A non-empty requestedID must be proven with
// the matching private key. An empty one is assigned a random ID and
// a listen capability. On success it returns the registered instance
// and the ack to write back (the ID, followed by the capability for a
// relay-assigned ID). The caller owns unregistering the instance.
func registerOnHub(h *hub, sess relaySession, requestedID string) (*instance, []byte, error) {
	id := requestedID
	var capability []byte
	if requestedID != "" {
		if !validInstanceID(requestedID) {
			return nil, nil, fmt.Errorf("register: invalid instance ID (%d bytes)", len(requestedID))
		}
		binding, err := sessionRelayAuthBinding(sess)
		if err != nil {
			return nil, nil, err
		}
		eph, reply, err := challengeRelayPeer(h, sess)
		if err != nil {
			return nil, nil, err
		}
		if err := verifyRelayAuthProof(eph, relayAuthRoleRegister, requestedID, reply, binding); err != nil {
			return nil, nil, err
		}
	} else {
		id = generateID()
		capability = make([]byte, listenCapabilitySize)
		if _, err := rand.Read(capability); err != nil {
			return nil, nil, fmt.Errorf("relay auth: generate capability: %w", err)
		}
	}
	inst := newInstance(id, sess)
	inst.listenCapability = capability
	if err := h.register(inst); err != nil {
		return nil, nil, err
	}
	ack := append([]byte(id), capability...)
	return inst, ack, nil
}

// listenOnHub admits a listen greeting whose bearer token has already
// been checked. The listener must answer the relay's challenge with a
// key proof for the instance ID, or, for a relay-assigned ID, with the
// capability returned to the registrant.
func listenOnHub(h *hub, sess relaySession, instanceID string) (*instance, error) {
	if !validInstanceID(instanceID) {
		return nil, fmt.Errorf("listen: invalid instance ID (%d bytes)", len(instanceID))
	}
	inst := h.get(instanceID)
	if inst == nil {
		return nil, fmt.Errorf("instance %q not found", instanceID)
	}
	binding, err := sessionRelayAuthBinding(sess)
	if err != nil {
		return nil, err
	}
	eph, reply, err := challengeRelayPeer(h, sess)
	if err != nil {
		return nil, err
	}
	if inst.listenCapability != nil {
		if subtle.ConstantTimeCompare(reply, inst.listenCapability) != 1 {
			return nil, errRelayAuthRejected
		}
		return inst, nil
	}
	if err := verifyRelayAuthProof(eph, relayAuthRoleListen, instanceID, reply, binding); err != nil {
		return nil, err
	}
	return inst, nil
}

// answerRelayChallenge is the backend side of the proof: read the
// relay's challenge from the primary stream and reply with the
// capability (listen on a relay-assigned ID) or a key proof over the
// connection's channel binding.
func answerRelayChallenge(rw io.ReadWriter, role byte, instanceID string, cred relayCredential, binding []byte) error {
	challenge, err := readMessage(rw)
	if err != nil {
		return fmt.Errorf("relay auth: read challenge: %w", err)
	}
	if len(challenge) != x25519KeySize {
		return fmt.Errorf("relay auth: challenge is %d bytes, want %d", len(challenge), x25519KeySize)
	}
	var reply []byte
	switch {
	case role == relayAuthRoleListen && cred.listenCapability != nil:
		reply = cred.listenCapability
	case cred.identity != nil:
		reply, err = relayAuthProof(cred.identity, role, instanceID, challenge, binding)
		if err != nil {
			return err
		}
	default:
		return errors.New("relay auth: no identity or listen capability to answer the relay's challenge")
	}
	if err := writeMessage(rw, reply); err != nil {
		return fmt.Errorf("relay auth: write proof: %w", err)
	}
	return nil
}

// splitRegisterAck parses the register ack. For a requested ID the ack
// is that ID alone, and anything else is refused: a relay that names
// another ID would have this backend believe it holds an identity it
// did not ask for. For a relay-assigned ID (requestedID empty) it is
// the ID followed by the listen capability.
func splitRegisterAck(ack []byte, requestedID string) (string, []byte, error) {
	if requestedID != "" {
		if subtle.ConstantTimeCompare(ack, []byte(requestedID)) != 1 {
			return "", nil, errors.New("register ack names a different instance ID than the one requested")
		}
		return requestedID, nil, nil
	}
	if len(ack) <= listenCapabilitySize {
		return "", nil, fmt.Errorf("register ack is %d bytes, too short for an ID and a %d-byte listen capability", len(ack), listenCapabilitySize)
	}
	split := len(ack) - listenCapabilitySize
	return string(ack[:split]), append([]byte(nil), ack[split:]...), nil
}
