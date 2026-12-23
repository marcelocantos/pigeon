// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pairing_test

import (
	"bytes"
	"context"
	"crypto/ecdsa"
	"crypto/elliptic"
	"crypto/rand"
	"crypto/tls"
	"crypto/x509"
	"encoding/base64"
	"encoding/binary"
	"errors"
	"fmt"
	"math/big"
	"net"
	"sync"
	"testing"
	"time"

	"github.com/marcelocantos/pigeon"
	"github.com/marcelocantos/pigeon/crypto"
	"github.com/marcelocantos/pigeon/pairing"
)

// pairResult is one side's outcome.
type pairResult struct {
	rec  *crypto.PairingRecord
	code string
	err  error
}

func newTestIdentity(t *testing.T, name string) crypto.Identity {
	t.Helper()
	id, err := crypto.NewFileIdentity(t.TempDir() + "/" + name + ".json")
	if err != nil {
		t.Fatalf("%s identity: %v", name, err)
	}
	return id
}

// acceptOne starts one responder ceremony and returns it with its token.
func acceptOne(t *testing.T, ctx context.Context, relayURL string, id crypto.Identity, ttl time.Duration) (*pairing.Pairer, *pairing.Ceremony) {
	t.Helper()
	pairer, err := pairing.Register(ctx, &pairing.Args{Relay: relayURL, Identity: id, TokenTTL: ttl, TLS: relayTLS(t)})
	if err != nil {
		t.Fatalf("pairing.Register: %v", err)
	}
	t.Cleanup(func() { _ = pairer.Close() })
	cer, err := pairer.Accept(ctx)
	if err != nil {
		t.Fatalf("pairer.Accept: %v", err)
	}
	t.Cleanup(func() { _ = cer.Close() })
	if cer.Token == "" {
		t.Fatal("empty token")
	}
	return pairer, cer
}

// decide waits for the code, then confirms (accept) or rejects.
func decide(ctx context.Context, cer *pairing.Ceremony, accept bool) pairResult {
	code, err := cer.Code(ctx)
	if err != nil {
		return pairResult{err: err}
	}
	if !accept {
		return pairResult{code: code, err: cer.Reject(ctx)}
	}
	rec, err := cer.Confirm(ctx)
	return pairResult{rec: rec, code: code, err: err}
}

// TestCeremonyEndToEnd runs the v2 pairing through an in-process relay
// (docs/protocol-v2.md section 8). Asserts:
//   - Confirm before the code exists is an error;
//   - both codes match;
//   - each record names the peer by the instance ID computed from its
//     authenticated static key, with the right roles and one shared
//     pairing secret;
//   - each record survives Marshal / UnmarshalPairingRecord for its
//     own identity;
//   - the token is single use: a second initiator with it fails.
func TestCeremonyEndToEnd(t *testing.T) {
	t.Parallel()

	relayURL := startTestRelay(t)
	bid := newTestIdentity(t, "responder")
	cid := newTestIdentity(t, "initiator")

	ctx, cancel := context.WithTimeout(context.Background(), 20*time.Second)
	defer cancel()

	_, cer := acceptOne(t, ctx, relayURL, bid, 0)
	if _, err := cer.Confirm(ctx); !errors.Is(err, pairing.ErrNoCode) {
		t.Fatalf("Confirm before the code: got %v, want ErrNoCode", err)
	}
	accCh := make(chan pairResult, 1)
	go func() { accCh <- decide(ctx, cer, true) }()

	icer, err := pairing.Initiate(ctx, &pairing.InitiateArgs{Rendezvous: cer.Token, Identity: cid, TLS: relayTLS(t)})
	if err != nil {
		t.Fatalf("pairing.Initiate: %v", err)
	}
	defer icer.Close()
	ini := decide(ctx, icer, true)
	if ini.err != nil {
		t.Fatalf("initiator: %v", ini.err)
	}
	res := <-accCh
	if res.err != nil {
		t.Fatalf("responder: %v", res.err)
	}

	if res.code != ini.code || len(res.code) != 6 {
		t.Fatalf("confirmation codes: responder=%q initiator=%q", res.code, ini.code)
	}
	if res.rec.PeerInstanceID != cid.InstanceID() || !bytes.Equal(res.rec.PeerStaticPublic, cid.PublicKey()) {
		t.Errorf("responder's record names %q, want %q", res.rec.PeerInstanceID, cid.InstanceID())
	}
	if ini.rec.PeerInstanceID != bid.InstanceID() || !bytes.Equal(ini.rec.PeerStaticPublic, bid.PublicKey()) {
		t.Errorf("initiator's record names %q, want %q", ini.rec.PeerInstanceID, bid.InstanceID())
	}
	if res.rec.Role != crypto.RoleResponder || ini.rec.Role != crypto.RoleInitiator {
		t.Errorf("roles: responder=%d initiator=%d", res.rec.Role, ini.rec.Role)
	}
	if !bytes.Equal(res.rec.PairingSecret, ini.rec.PairingSecret) {
		t.Error("the two records hold different pairing secrets")
	}
	if ini.rec.RelayURL != relayURL {
		t.Errorf("initiator's relay URL %q, want %q", ini.rec.RelayURL, relayURL)
	}
	for name, pair := range map[string]struct {
		rec *crypto.PairingRecord
		id  crypto.Identity
	}{"responder": {res.rec, bid}, "initiator": {ini.rec, cid}} {
		raw, err := pair.rec.Marshal()
		if err != nil {
			t.Fatalf("%s Marshal: %v", name, err)
		}
		if _, err := crypto.UnmarshalPairingRecord(raw, pair.id.PublicKey()); err != nil {
			t.Fatalf("%s UnmarshalPairingRecord: %v", name, err)
		}
	}

	// A second handshake with the used token fails.
	again, err := pairing.Initiate(ctx, &pairing.InitiateArgs{Rendezvous: cer.Token, Identity: newTestIdentity(t, "second"), TLS: relayTLS(t)})
	if err == nil {
		defer again.Close()
		shortCtx, shortCancel := context.WithTimeout(ctx, 12*time.Second)
		defer shortCancel()
		if code, err := again.Code(shortCtx); err == nil {
			t.Fatalf("second initiator with a used token got a code %q", code)
		}
	}
}

// TestRejectVerdictStoresNothing: a reject on either side means neither
// side stores a record (section 8.6).
func TestRejectVerdictStoresNothing(t *testing.T) {
	t.Parallel()
	relayURL := startTestRelay(t)
	for _, rejecter := range []string{"initiator", "responder"} {
		t.Run(rejecter, func(t *testing.T) {
			bid := newTestIdentity(t, "responder")
			cid := newTestIdentity(t, "initiator")
			ctx, cancel := context.WithTimeout(context.Background(), 20*time.Second)
			defer cancel()
			_, cer := acceptOne(t, ctx, relayURL, bid, 0)
			accCh := make(chan pairResult, 1)
			go func() { accCh <- decide(ctx, cer, rejecter != "responder") }()
			icer, err := pairing.Initiate(ctx, &pairing.InitiateArgs{Rendezvous: cer.Token, Identity: cid, TLS: relayTLS(t)})
			if err != nil {
				t.Fatalf("pairing.Initiate: %v", err)
			}
			defer icer.Close()
			ini := decide(ctx, icer, rejecter != "initiator")
			res := <-accCh
			for name, r := range map[string]pairResult{"initiator": ini, "responder": res} {
				if r.rec != nil {
					t.Errorf("%s stored a record after a reject", name)
				}
				if name != rejecter && !errors.Is(r.err, pairing.ErrRejected) {
					t.Errorf("%s: got %v, want ErrRejected", name, r.err)
				}
				if name == rejecter && r.err != nil {
					t.Errorf("%s Reject: %v", name, r.err)
				}
			}
		})
	}
}

// expireTokenText rewrites the expiry field of a token text, as an
// initiator with a wrong clock (or an attacker) might hold it.
func expireTokenText(t *testing.T, text string, expiry time.Time) string {
	t.Helper()
	raw, err := base64.RawURLEncoding.DecodeString(text)
	if err != nil {
		t.Fatal(err)
	}
	const expiryOffset = 65 // section 8.2
	binary.LittleEndian.PutUint64(raw[expiryOffset:], uint64(expiry.Unix()))
	return base64.RawURLEncoding.EncodeToString(raw)
}

// TestExpiredTokenFailsOnBothSides: the initiator refuses an expired
// token before any network I/O; the responder enforces its own expiry
// whatever the initiator's copy of the token says (section 8.3).
func TestExpiredTokenFailsOnBothSides(t *testing.T) {
	t.Parallel()
	relayURL := startTestRelay(t)
	bid := newTestIdentity(t, "responder")
	cid := newTestIdentity(t, "initiator")
	ctx, cancel := context.WithTimeout(context.Background(), 30*time.Second)
	defer cancel()

	// The initiator: an expired token never reaches the relay. The relay
	// URL is unroutable, so any dial would fail differently.
	_, cer := acceptOne(t, ctx, relayURL, bid, time.Minute)
	past := expireTokenText(t, cer.Token, time.Now().Add(-time.Minute))
	if _, err := pairing.Initiate(ctx, &pairing.InitiateArgs{Rendezvous: past, Identity: cid, TLS: relayTLS(t)}); !errors.Is(err, pairing.ErrTokenExpired) {
		t.Fatalf("initiator with an expired token: got %v, want ErrTokenExpired", err)
	}

	// The responder: its token expires after one second; the initiator's
	// copy claims an hour.
	const shortTTL = time.Second
	_, short := acceptOne(t, ctx, relayURL, bid, shortTTL)
	later := expireTokenText(t, short.Token, time.Now().Add(time.Hour))
	time.Sleep(2 * shortTTL)
	if _, err := short.Code(ctx); !errors.Is(err, pairing.ErrTokenExpired) {
		t.Fatalf("responder after expiry: got %v, want ErrTokenExpired", err)
	}
	icer, err := pairing.Initiate(ctx, &pairing.InitiateArgs{Rendezvous: later, Identity: cid, TLS: relayTLS(t)})
	if err == nil {
		defer icer.Close()
		if code, err := icer.Code(ctx); err == nil {
			t.Fatalf("initiator paired against an expired responder (code %q)", code)
		}
	}
}

func startTestRelay(t *testing.T) string {
	t.Helper()
	return startTestRelayAuth(t, pigeon.Auth{})
}

// startTestRelayAuth is startTestRelay with the relay gated by auth.
func startTestRelayAuth(t *testing.T, auth pigeon.Auth) string {
	t.Helper()
	cert := selfSignedCert(t)
	tlsCfg := &tls.Config{Certificates: []tls.Certificate{cert}}

	wtSrv, err := pigeon.NewWebTransportServer("127.0.0.1:0", tlsCfg, auth)
	if err != nil {
		t.Fatalf("wt server: %v", err)
	}
	udpAddr, _ := net.ResolveUDPAddr("udp", "127.0.0.1:0")
	udpConn, err := net.ListenUDP("udp", udpAddr)
	if err != nil {
		t.Fatalf("listen udp: %v", err)
	}
	port := udpConn.LocalAddr().(*net.UDPAddr).Port
	qSrv := pigeon.NewQUICServer(fmt.Sprintf("127.0.0.1:%d", port), tlsCfg, auth, wtSrv.Hub())
	go qSrv.ServeWithTLS(udpConn, tlsCfg)
	t.Cleanup(func() {
		_ = qSrv.Close()
		_ = wtSrv.Close()
	})
	time.Sleep(150 * time.Millisecond)
	return fmt.Sprintf("https://127.0.0.1:%d", port)
}

var (
	relayCertOnce sync.Once
	relayCert     tls.Certificate
)

// selfSignedCert is the package's one self-signed test relay
// certificate; relayTLS trusts it.
func selfSignedCert(t *testing.T) tls.Certificate {
	t.Helper()
	relayCertOnce.Do(func() {
		key, err := ecdsa.GenerateKey(elliptic.P256(), rand.Reader)
		if err != nil {
			panic(err)
		}
		serial, _ := rand.Int(rand.Reader, new(big.Int).Lsh(big.NewInt(1), 128))
		notBefore := time.Now().Add(-time.Hour)
		tmpl := &x509.Certificate{
			SerialNumber: serial,
			DNSNames:     []string{"localhost"},
			IPAddresses:  []net.IP{net.IPv4(127, 0, 0, 1), net.IPv6loopback},
			NotBefore:    notBefore,
			NotAfter:     notBefore.Add(24 * time.Hour),
			KeyUsage:     x509.KeyUsageDigitalSignature,
			ExtKeyUsage:  []x509.ExtKeyUsage{x509.ExtKeyUsageServerAuth},
		}
		der, err := x509.CreateCertificate(rand.Reader, tmpl, tmpl, &key.PublicKey, key)
		if err != nil {
			panic(err)
		}
		relayCert = tls.Certificate{Certificate: [][]byte{der}, PrivateKey: key}
	})
	return relayCert
}

// relayTLS trusts the test relay's certificate (and nothing else), so the
// tests run with verification on (🎯T72.2).
func relayTLS(t *testing.T) *tls.Config {
	t.Helper()
	leaf, err := x509.ParseCertificate(selfSignedCert(t).Certificate[0])
	if err != nil {
		t.Fatal(err)
	}
	roots := x509.NewCertPool()
	roots.AddCert(leaf)
	return &tls.Config{RootCAs: roots}
}

// 🎯T72.2: with a nil TLS config, a Pairer's Accept and pairing.Initiate
// verify the relay's certificate against the system roots, so the
// self-signed test relay is refused.
func TestPairingDefaultTLSRefusesUntrustedRelay(t *testing.T) {
	relayURL := startTestRelay(t)
	ctx, cancel := context.WithTimeout(context.Background(), 15*time.Second)
	defer cancel()
	// Register only records the arguments; Accept dials the relay.
	p, err := pairing.Register(ctx, &pairing.Args{Relay: relayURL, Identity: newTestIdentity(t, "b")})
	if err != nil {
		t.Fatal(err)
	}
	defer p.Close()
	if cer, err := p.Accept(ctx); err == nil {
		_ = cer.Close()
		t.Fatal("pairing Accept with nil TLS succeeded against an untrusted relay")
	}
	_, cer := acceptOne(t, ctx, relayURL, newTestIdentity(t, "responder"), 0)
	if icer, err := pairing.Initiate(ctx, &pairing.InitiateArgs{Rendezvous: cer.Token, Identity: newTestIdentity(t, "c")}); err == nil {
		_ = icer.Close()
		t.Fatal("pairing.Initiate with nil TLS succeeded against an untrusted relay")
	}
}
