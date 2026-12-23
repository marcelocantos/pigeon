// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"bytes"
	"context"
	"crypto/ecdh"
	"crypto/ecdsa"
	"crypto/elliptic"
	"crypto/rand"
	"crypto/sha256"
	"crypto/tls"
	"crypto/x509"
	"encoding/hex"
	"errors"
	"io"
	"math/big"
	"net"
	"path/filepath"
	"sync"
	"testing"
	"time"

	"github.com/marcelocantos/pigeon/crypto"
	"golang.org/x/crypto/hkdf"
)

// Oracles for 🎯T73.10 (audit H5): registering or listening on an
// instance ID requires proof of the private key the ID derives from.

const (
	authTestToken       = "relay-auth-test-token"
	authTestDialTimeout = 5 * time.Second
	// authTestReregisterWait bounds how long the owner retries after its
	// control connection closes: the relay frees the slot asynchronously
	// once it observes the close.
	authTestReregisterWait = 5 * time.Second
)

// authTestRelay is one relay front end (raw QUIC or WebTransport). Both
// share one hub, so an instance registered on one is visible to the other.
type authTestRelay struct {
	name         string
	url          string
	webTransport bool
	hub          *hub
}

var (
	authTestCertOnce sync.Once
	authTestCertVal  tls.Certificate
)

// authTestCert is the package's one self-signed test relay certificate
// (127.0.0.1); authTestClientTLS trusts it.
func authTestCert(t *testing.T) tls.Certificate {
	t.Helper()
	return sharedAuthTestCert()
}

func sharedAuthTestCert() tls.Certificate {
	authTestCertOnce.Do(func() {
		key, err := ecdsa.GenerateKey(elliptic.P256(), rand.Reader)
		if err != nil {
			panic(err)
		}
		notBefore := time.Now().Add(-time.Hour)
		tmpl := &x509.Certificate{
			SerialNumber: big.NewInt(1),
			IPAddresses:  []net.IP{net.IPv4(127, 0, 0, 1)},
			NotBefore:    notBefore,
			NotAfter:     notBefore.Add(24 * time.Hour),
			KeyUsage:     x509.KeyUsageDigitalSignature,
			ExtKeyUsage:  []x509.ExtKeyUsage{x509.ExtKeyUsageServerAuth},
		}
		der, err := x509.CreateCertificate(rand.Reader, tmpl, tmpl, &key.PublicKey, key)
		if err != nil {
			panic(err)
		}
		authTestCertVal = tls.Certificate{Certificate: [][]byte{der}, PrivateKey: key}
	})
	return authTestCertVal
}

// authTestClientTLS trusts authTestCert and nothing else, so clients of
// the test relays verify them (🎯T72.2).
func authTestClientTLS() *tls.Config {
	leaf, err := x509.ParseCertificate(sharedAuthTestCert().Certificate[0])
	if err != nil {
		panic(err)
	}
	roots := x509.NewCertPool()
	roots.AddCert(leaf)
	return &tls.Config{RootCAs: roots}
}

func listenUDP(t *testing.T) *net.UDPConn {
	t.Helper()
	conn, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1)})
	if err != nil {
		t.Fatalf("listen udp: %v", err)
	}
	return conn
}

// startAuthTestRelays starts a QUIC and a WebTransport relay sharing one
// hub, both gated by auth.
func startAuthTestRelays(t *testing.T, auth Auth) []authTestRelay {
	t.Helper()
	return startLimitedTestRelays(t, auth, RelayLimits{})
}

// startLimitedTestRelays is startAuthTestRelays with RelayLimits.
func startLimitedTestRelays(t *testing.T, auth Auth, limits RelayLimits) []authTestRelay {
	t.Helper()
	tlsCfg := &tls.Config{Certificates: []tls.Certificate{authTestCert(t)}}

	wtConn := listenUDP(t)
	wtSrv, err := NewWebTransportServer(wtConn.LocalAddr().String(), tlsCfg, auth)
	if err != nil {
		t.Fatalf("new wt server: %v", err)
	}
	wtSrv.SetLimits(limits)
	go func() { _ = wtSrv.Serve(wtConn) }()

	qConn := listenUDP(t)
	qSrv := NewQUICServer(qConn.LocalAddr().String(), tlsCfg, auth, wtSrv.Hub())
	go func() { _ = qSrv.ServeWithTLS(qConn, tlsCfg) }()

	t.Cleanup(func() {
		_ = qSrv.Close()
		_ = wtSrv.Close()
	})

	relays := []authTestRelay{
		{name: "quic", url: "https://" + qConn.LocalAddr().String(), hub: wtSrv.Hub()},
		{name: "webtransport", url: "https://" + wtConn.LocalAddr().String(), webTransport: true, hub: wtSrv.Hub()},
	}
	ctx, cancel := context.WithTimeout(context.Background(), authTestDialTimeout)
	defer cancel()
	clientTLS := authTestClientTLS()
	if err := ProbeRelayQUIC(ctx, relays[0].url, clientTLS); err != nil {
		t.Fatalf("probe quic relay: %v", err)
	}
	if err := ProbeRelayWebTransport(ctx, relays[1].url, clientTLS); err != nil {
		t.Fatalf("probe wt relay: %v", err)
	}
	return relays
}

func newAuthTestIdentity(t *testing.T, name string) crypto.Identity {
	t.Helper()
	id, err := crypto.NewFileIdentity(filepath.Join(t.TempDir(), name+".json"))
	if err != nil {
		t.Fatalf("identity %s: %v", name, err)
	}
	return id
}

func authTestConfig(r authTestRelay, token, instanceID string) Config {
	return Config{
		Token:        token,
		InstanceID:   instanceID,
		TLS:          authTestClientTLS(),
		WebTransport: r.webTransport,
	}
}

func tryRegister(t *testing.T, r authTestRelay, token, instanceID string, identity crypto.Identity) (*transport, error) {
	t.Helper()
	ctx, cancel := context.WithTimeout(context.Background(), authTestDialTimeout)
	defer cancel()
	return dialRegister(ctx, r.url, authTestConfig(r, token, instanceID), identity)
}

func tryListen(t *testing.T, r authTestRelay, token, instanceID string, cred relayCredential) (*transport, error) {
	t.Helper()
	ctx, cancel := context.WithTimeout(context.Background(), authTestDialTimeout)
	defer cancel()
	return dialListen(ctx, r.url, instanceID, authTestConfig(r, token, instanceID), cred)
}

// TestRelayAuthRegisterWithoutKeyRefused: registering a victim's ID
// without its private key is refused, whether or not the squatter holds
// a valid bearer token, and on both transports.
func TestRelayAuthRegisterWithoutKeyRefused(t *testing.T) {
	victim := newAuthTestIdentity(t, "victim")
	squatter := newAuthTestIdentity(t, "squatter")

	for _, gated := range []bool{false, true} {
		auth := Auth{}
		token := ""
		if gated {
			auth = BearerTokenAuth(authTestToken)
			token = authTestToken
		}
		for _, r := range startAuthTestRelays(t, auth) {
			if tr, err := tryRegister(t, r, token, victim.InstanceID(), squatter); err == nil {
				_ = tr.Close()
				t.Fatalf("%s gated=%v: squatter registered the victim's ID", r.name, gated)
			}
			if tr, err := tryRegister(t, r, token, victim.InstanceID(), nil); err == nil {
				_ = tr.Close()
				t.Fatalf("%s gated=%v: register without any identity succeeded", r.name, gated)
			}
			if gated {
				if tr, err := tryRegister(t, r, "wrong", victim.InstanceID(), victim); err == nil {
					_ = tr.Close()
					t.Fatalf("%s: register with a bad token succeeded", r.name)
				}
			}
			tr, err := tryRegister(t, r, token, victim.InstanceID(), victim)
			if err != nil {
				t.Fatalf("%s gated=%v: owner register: %v", r.name, gated, err)
			}
			if tr.instanceID != victim.InstanceID() {
				t.Fatalf("%s: assigned %q, want %q", r.name, tr.instanceID, victim.InstanceID())
			}
			_ = tr.Close()
		}
	}
}

// TestRelayAuthListenWithoutKeyRefused: parking a listen on a live
// instance without its private key is refused; the owner's listen works.
func TestRelayAuthListenWithoutKeyRefused(t *testing.T) {
	owner := newAuthTestIdentity(t, "owner")
	attacker := newAuthTestIdentity(t, "attacker")

	for _, gated := range []bool{false, true} {
		auth := Auth{}
		token := ""
		if gated {
			auth = BearerTokenAuth(authTestToken)
			token = authTestToken
		}
		relays := startAuthTestRelays(t, auth)
		control, err := tryRegister(t, relays[0], token, owner.InstanceID(), owner)
		if err != nil {
			t.Fatalf("gated=%v: owner register: %v", gated, err)
		}
		for _, r := range relays {
			if tr, err := tryListen(t, r, token, owner.InstanceID(), relayCredential{identity: attacker}); err == nil {
				_ = tr.Close()
				t.Fatalf("%s gated=%v: attacker parked a listen with its own key", r.name, gated)
			}
			forged := relayCredential{listenCapability: make([]byte, listenCapabilitySize)}
			if tr, err := tryListen(t, r, token, owner.InstanceID(), forged); err == nil {
				_ = tr.Close()
				t.Fatalf("%s gated=%v: a capability was accepted for a key-derived ID", r.name, gated)
			}
			tr, err := tryListen(t, r, token, owner.InstanceID(), relayCredential{identity: owner})
			if err != nil {
				t.Fatalf("%s gated=%v: owner listen: %v", r.name, gated, err)
			}
			_ = tr.Close()
		}
		_ = control.Close()
	}
}

// TestRelayAuthOwnerReregistersAfterSquat: failed squatting attempts
// neither block the owner nor survive its reconnect.
func TestRelayAuthOwnerReregistersAfterSquat(t *testing.T) {
	owner := newAuthTestIdentity(t, "owner")
	squatter := newAuthTestIdentity(t, "squatter")

	for _, r := range startAuthTestRelays(t, Auth{}) {
		if tr, err := tryRegister(t, r, "", owner.InstanceID(), squatter); err == nil {
			_ = tr.Close()
			t.Fatalf("%s: squatter registered while the owner was offline", r.name)
		}
		first, err := tryRegister(t, r, "", owner.InstanceID(), owner)
		if err != nil {
			t.Fatalf("%s: owner register after squat attempt: %v", r.name, err)
		}
		_ = first.Close()

		// Owner is offline again; another squat attempt fails, and the
		// owner then reclaims its ID once the relay frees the slot.
		if tr, err := tryRegister(t, r, "", owner.InstanceID(), squatter); err == nil {
			_ = tr.Close()
			t.Fatalf("%s: squatter took the ID after the owner disconnected", r.name)
		}
		deadline := time.Now().Add(authTestReregisterWait)
		for {
			second, err := tryRegister(t, r, "", owner.InstanceID(), owner)
			if err == nil {
				_ = second.Close()
				break
			}
			if time.Now().After(deadline) {
				t.Fatalf("%s: owner could not re-register: %v", r.name, err)
			}
			time.Sleep(50 * time.Millisecond)
		}
	}
}

// TestRelayAuthAssignedIDNeedsCapability: an empty-ID register still
// works (pairing-time instances), and a listen on the assigned ID is
// admitted only with the capability from the register ack.
func TestRelayAuthAssignedIDNeedsCapability(t *testing.T) {
	stranger := newAuthTestIdentity(t, "stranger")

	for _, r := range startAuthTestRelays(t, Auth{}) {
		control, err := tryRegister(t, r, "", "", nil)
		if err != nil {
			t.Fatalf("%s: empty-ID register: %v", r.name, err)
		}
		id := control.instanceID
		if id == "" {
			t.Fatalf("%s: relay assigned an empty ID", r.name)
		}
		if len(control.listenCapability) != listenCapabilitySize {
			t.Fatalf("%s: listen capability is %d bytes, want %d", r.name, len(control.listenCapability), listenCapabilitySize)
		}

		if tr, err := tryListen(t, r, "", id, relayCredential{identity: stranger}); err == nil {
			_ = tr.Close()
			t.Fatalf("%s: listen on an assigned ID with a key proof succeeded", r.name)
		}
		wrong := bytes.Clone(control.listenCapability)
		wrong[0] ^= 0xff
		if tr, err := tryListen(t, r, "", id, relayCredential{listenCapability: wrong}); err == nil {
			_ = tr.Close()
			t.Fatalf("%s: listen with a wrong capability succeeded", r.name)
		}
		tr, err := tryListen(t, r, "", id, relayCredential{listenCapability: control.listenCapability})
		if err != nil {
			t.Fatalf("%s: listen with the capability: %v", r.name, err)
		}
		_ = tr.Close()
		_ = control.Close()
	}
}

// TestRelayAuthProofBinding exercises the proof primitives: it verifies
// for its own role, ID and connection only, and rejects tampering and
// low-order keys.
func TestRelayAuthProofBinding(t *testing.T) {
	owner := newAuthTestIdentity(t, "owner")
	other := newAuthTestIdentity(t, "other")
	eph, err := ecdh.X25519().GenerateKey(rand.Reader)
	if err != nil {
		t.Fatal(err)
	}
	binding := make([]byte, relayAuthBindingSize)
	otherBinding := make([]byte, relayAuthBindingSize)
	_, _ = rand.Read(binding)
	_, _ = rand.Read(otherBinding)
	challenge := eph.PublicKey().Bytes()
	proof, err := relayAuthProof(owner, relayAuthRoleRegister, owner.InstanceID(), challenge, binding)
	if err != nil {
		t.Fatal(err)
	}
	if err := verifyRelayAuthProof(eph, relayAuthRoleRegister, owner.InstanceID(), proof, binding); err != nil {
		t.Fatalf("valid proof rejected: %v", err)
	}
	if err := verifyRelayAuthProof(eph, relayAuthRoleRegister, owner.InstanceID(), proof, otherBinding); err == nil {
		t.Fatal("proof accepted on another connection (channel binding)")
	}
	if err := verifyRelayAuthProof(eph, relayAuthRoleRegister, owner.InstanceID(), proof, nil); err == nil {
		t.Fatal("proof accepted with no channel binding")
	}
	if _, err := relayAuthProof(owner, relayAuthRoleRegister, owner.InstanceID(), challenge, nil); err == nil {
		t.Fatal("proof made with no channel binding")
	}
	if err := verifyRelayAuthProof(eph, relayAuthRoleListen, owner.InstanceID(), proof, binding); err == nil {
		t.Fatal("register proof accepted as a listen proof")
	}
	if err := verifyRelayAuthProof(eph, relayAuthRoleRegister, other.InstanceID(), proof, binding); err == nil {
		t.Fatal("proof accepted for another instance ID")
	}
	tampered := bytes.Clone(proof)
	tampered[len(tampered)-1] ^= 0x01
	if err := verifyRelayAuthProof(eph, relayAuthRoleRegister, owner.InstanceID(), tampered, binding); err == nil {
		t.Fatal("tampered tag accepted")
	}
	freshEph, err := ecdh.X25519().GenerateKey(rand.Reader)
	if err != nil {
		t.Fatal(err)
	}
	if err := verifyRelayAuthProof(freshEph, relayAuthRoleRegister, owner.InstanceID(), proof, binding); err == nil {
		t.Fatal("proof replayed against a fresh challenge")
	}

	// An all-zero S is a low-order point: X25519 with it is all zero.
	// Claim the ID derived from it and send the tag an attacker would
	// compute from the all-zero DH result.
	zeroPub := make([]byte, x25519KeySize)
	zeroID := crypto.InstanceIDFromPublicKey(zeroPub)
	zeroKey := make([]byte, sha256.Size)
	if _, err := io.ReadFull(hkdf.New(sha256.New, make([]byte, x25519KeySize), nil, []byte(relayAuthInfo)), zeroKey); err != nil {
		t.Fatal(err)
	}
	lowOrder := append(bytes.Clone(zeroPub), relayAuthTag(zeroKey, relayAuthRoleRegister, zeroID, challenge, zeroPub, binding)...)
	if err := verifyRelayAuthProof(eph, relayAuthRoleRegister, zeroID, lowOrder, binding); err == nil {
		t.Fatal("low-order public key accepted")
	}
}

// Frozen cross-language vector for the relay-auth proof. The C port
// asserts the same bytes (Swift and Kotlin call the C core). Static
// private key s = 0x01..0x20, relay ephemeral private key r = 0x40..0x5f,
// channel binding E = 0x80..0x9f.
const (
	relayAuthVectorID            = "qqj_9wO1CyKX9PbhNQj3JA"
	relayAuthVectorChallenge     = "79a631eede1bf9c98f12032cdeadd0e7a079398fc786b88cc846ec89af85a51a"
	relayAuthVectorRegisterProof = "07a37cbc142093c8b755dc1b10e86cb426374ad16aa853ed0bdfc0b2b86d1c7cabf949429f768aacea29e7481303eb3b4f7a5bc8f236ae3fff68062cad7b844c"
	relayAuthVectorListenProof   = "07a37cbc142093c8b755dc1b10e86cb426374ad16aa853ed0bdfc0b2b86d1c7c760cafa7d8674d7802fde7c982e100fb69b912a45bf6f12e0dce88fdae50f052"
)

// vectorIdentity is a crypto.Identity over a fixed X25519 key.
type vectorIdentity struct{ key *ecdh.PrivateKey }

func (v vectorIdentity) PublicKey() []byte { return v.key.PublicKey().Bytes() }
func (v vectorIdentity) InstanceID() string {
	return crypto.InstanceIDFromPublicKey(v.PublicKey())
}
func (v vectorIdentity) DeriveSharedSecret(peerPub, info []byte) ([]byte, error) {
	pub, err := ecdh.X25519().NewPublicKey(peerPub)
	if err != nil {
		return nil, err
	}
	return crypto.DeriveSessionKey(v.key, pub, info)
}
func (v vectorIdentity) ECDH(peerPub []byte) ([]byte, error) {
	pub, err := ecdh.X25519().NewPublicKey(peerPub)
	if err != nil {
		return nil, err
	}
	return v.key.ECDH(pub)
}
func (v vectorIdentity) Sign([]byte) ([]byte, error) { return nil, errors.New("unused") }

func TestRelayAuthVector(t *testing.T) {
	static := make([]byte, x25519KeySize)
	ephemeral := make([]byte, x25519KeySize)
	for i := range static {
		static[i] = byte(0x01 + i)
		ephemeral[i] = byte(0x40 + i)
	}
	sk, err := ecdh.X25519().NewPrivateKey(static)
	if err != nil {
		t.Fatal(err)
	}
	rk, err := ecdh.X25519().NewPrivateKey(ephemeral)
	if err != nil {
		t.Fatal(err)
	}
	id := vectorIdentity{key: sk}
	if id.InstanceID() != relayAuthVectorID {
		t.Fatalf("instance ID = %s, want %s", id.InstanceID(), relayAuthVectorID)
	}
	challenge := rk.PublicKey().Bytes()
	binding := make([]byte, relayAuthBindingSize)
	for i := range binding {
		binding[i] = byte(0x80 + i)
	}
	if got := hex.EncodeToString(challenge); got != relayAuthVectorChallenge {
		t.Fatalf("challenge = %s", got)
	}
	for _, tc := range []struct {
		role byte
		want string
	}{
		{relayAuthRoleRegister, relayAuthVectorRegisterProof},
		{relayAuthRoleListen, relayAuthVectorListenProof},
	} {
		proof, err := relayAuthProof(id, tc.role, relayAuthVectorID, challenge, binding)
		if err != nil {
			t.Fatal(err)
		}
		if got := hex.EncodeToString(proof); got != tc.want {
			t.Fatalf("role %d proof = %s, want %s", tc.role, got, tc.want)
		}
		if err := verifyRelayAuthProof(rk, tc.role, relayAuthVectorID, proof, binding); err != nil {
			t.Fatalf("role %d: vector does not verify: %v", tc.role, err)
		}
	}
}

// The register ack for a requested ID is that ID and nothing else; a relay
// that names another is refused, and the backend adopts nothing (P2).
func TestRegisterAckMustEqualTheRequestedID(t *testing.T) {
	const id = "0123456789abcdef0123456789abcdef"
	got, capability, err := splitRegisterAck([]byte(id), id)
	if err != nil || got != id || capability != nil {
		t.Fatalf("the requested ID: %q %v %v", got, capability, err)
	}
	for name, ack := range map[string]string{
		"another ID": "ffffffffffffffffffffffffffffffff",
		"a prefix":   id[:len(id)-1],
		"a suffix":   id + "0",
		"empty":      "",
	} {
		if got, _, err := splitRegisterAck([]byte(ack), id); err == nil || got != "" {
			t.Errorf("%s: adopted %q (%v)", name, got, err)
		}
	}
	// A relay-assigned ID is still taken from the ack, with its capability.
	assigned := append([]byte(id), make([]byte, listenCapabilitySize)...)
	if got, capability, err := splitRegisterAck(assigned, ""); err != nil || got != id || len(capability) != listenCapabilitySize {
		t.Errorf("an assigned ID: %q %d %v", got, len(capability), err)
	}
}

// The listen ack echoes the ID that was asked for (P2, the same class).
func TestListenAckMustEqualTheRequestedID(t *testing.T) {
	const id = "0123456789abcdef0123456789abcdef"
	for ack, ok := range map[string]bool{id: true, "ffffffffffffffffffffffffffffffff": false, id[:31]: false, id + "0": false, "": false} {
		if err := checkListenAck([]byte(ack), id); (err == nil) != ok {
			t.Errorf("ack %q: %v, accepted = %v", ack, err, ok)
		}
	}
}
