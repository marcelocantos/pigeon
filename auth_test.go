// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"bytes"
	"context"
	"crypto/ecdsa"
	"crypto/elliptic"
	"crypto/rand"
	"crypto/tls"
	"crypto/x509"
	"crypto/x509/pkix"
	"errors"
	"log/slog"
	"math/big"
	"net/http"
	"net/http/httptest"
	"strings"
	"sync"
	"testing"
	"time"
)

func TestBearerTokenAuthAcceptsMatchingToken(t *testing.T) {
	a := BearerTokenAuth("s3cret")
	if a.VerifyRegister == nil {
		t.Fatal("VerifyRegister must be set for non-empty token")
	}
	if err := a.VerifyRegister(context.Background(), &RegisterRequest{Token: "s3cret"}); err != nil {
		t.Fatalf("matching token rejected: %v", err)
	}
}

func TestBearerTokenAuthRejectsMismatch(t *testing.T) {
	a := BearerTokenAuth("s3cret")
	err := a.VerifyRegister(context.Background(), &RegisterRequest{Token: "wrong"})
	if !errors.Is(err, ErrUnauthorized) {
		t.Fatalf("expected ErrUnauthorized, got %v", err)
	}
	err = a.VerifyRegister(context.Background(), &RegisterRequest{Token: ""})
	if !errors.Is(err, ErrUnauthorized) {
		t.Fatalf("expected ErrUnauthorized for empty presented token, got %v", err)
	}
}

func TestBearerTokenAuthEmptyTokenIsOpen(t *testing.T) {
	a := BearerTokenAuth("")
	if a.VerifyRegister != nil || a.VerifyConnect != nil {
		t.Fatal("empty token must yield the zero Auth (open relay)")
	}
}

func TestMutualTLSAuthRejectsWithoutPeerCert(t *testing.T) {
	a := MutualTLSAuth(x509.NewCertPool())
	if err := a.VerifyRegister(context.Background(), &RegisterRequest{}); err == nil {
		t.Fatal("expected rejection when no peer cert presented")
	}
}

// pkiFor makes a CA and what it signs: a client certificate, a server
// certificate and a client certificate behind an intermediate.
type testPKI struct {
	pool         *x509.CertPool
	client       *x509.Certificate
	server       *x509.Certificate
	leaf         *x509.Certificate // client-auth, signed by inter
	inter        *x509.Certificate
	otherCAChain *x509.Certificate // client-auth, signed by a CA not in pool
}

func newTestPKI(t *testing.T) testPKI {
	t.Helper()
	sign := func(tmpl, parent *x509.Certificate, pub any, parentKey *ecdsa.PrivateKey) *x509.Certificate {
		der, err := x509.CreateCertificate(rand.Reader, tmpl, parent, pub, parentKey)
		if err != nil {
			t.Fatal(err)
		}
		c, err := x509.ParseCertificate(der)
		if err != nil {
			t.Fatal(err)
		}
		return c
	}
	key := func() *ecdsa.PrivateKey {
		k, err := ecdsa.GenerateKey(elliptic.P256(), rand.Reader)
		if err != nil {
			t.Fatal(err)
		}
		return k
	}
	serial := int64(1)
	tmpl := func(cn string, ca bool, usage []x509.ExtKeyUsage) *x509.Certificate {
		serial++
		return &x509.Certificate{
			SerialNumber: big.NewInt(serial), Subject: pkix.Name{CommonName: cn},
			NotBefore: time.Now().Add(-time.Hour), NotAfter: time.Now().Add(time.Hour),
			IsCA: ca, BasicConstraintsValid: true,
			KeyUsage:    x509.KeyUsageDigitalSignature | x509.KeyUsageCertSign,
			ExtKeyUsage: usage,
		}
	}
	caKey := key()
	// A self-signed root: the template is its own parent.
	rootTmpl := tmpl("ca", true, nil)
	rootDER, err := x509.CreateCertificate(rand.Reader, rootTmpl, rootTmpl, &caKey.PublicKey, caKey)
	if err != nil {
		t.Fatal(err)
	}
	ca, _ := x509.ParseCertificate(rootDER)
	pool := x509.NewCertPool()
	pool.AddCert(ca)

	clientKey, serverKey, interKey, leafKey := key(), key(), key(), key()
	client := sign(tmpl("client", false, []x509.ExtKeyUsage{x509.ExtKeyUsageClientAuth}), ca, &clientKey.PublicKey, caKey)
	server := sign(tmpl("server", false, []x509.ExtKeyUsage{x509.ExtKeyUsageServerAuth}), ca, &serverKey.PublicKey, caKey)
	inter := sign(tmpl("inter", true, nil), ca, &interKey.PublicKey, caKey)
	leaf := sign(tmpl("leaf", false, []x509.ExtKeyUsage{x509.ExtKeyUsageClientAuth}), inter, &leafKey.PublicKey, interKey)

	strangerKey, strangerClientKey := key(), key()
	strangerTmpl := tmpl("stranger", true, nil)
	strangerDER, err := x509.CreateCertificate(rand.Reader, strangerTmpl, strangerTmpl, &strangerKey.PublicKey, strangerKey)
	if err != nil {
		t.Fatal(err)
	}
	stranger, _ := x509.ParseCertificate(strangerDER)
	other := sign(tmpl("client", false, []x509.ExtKeyUsage{x509.ExtKeyUsageClientAuth}), stranger, &strangerClientKey.PublicKey, strangerKey)
	return testPKI{pool: pool, client: client, server: server, leaf: leaf, inter: inter, otherCAChain: other}
}

func peerState(chain ...*x509.Certificate) *tls.ConnectionState {
	return &tls.ConnectionState{PeerCertificates: chain}
}

// A relay operator who requires client certificates accepts one that is for
// client authentication, however many intermediates stand between it and
// the CA, and refuses a server certificate from the same CA (P1).
func TestMutualTLSAuthChecksClientUsageAndTakesIntermediates(t *testing.T) {
	p := newTestPKI(t)
	a := MutualTLSAuth(p.pool)
	verify := func(chain ...*x509.Certificate) error {
		return a.VerifyRegister(context.Background(), &RegisterRequest{TLS: peerState(chain...)})
	}
	if err := verify(p.client); err != nil {
		t.Errorf("a client certificate from the CA: %v", err)
	}
	if err := verify(p.leaf, p.inter); err != nil {
		t.Errorf("a client certificate behind an intermediate it sent: %v", err)
	}
	if err := verify(p.leaf); !errors.Is(err, ErrUnauthorized) {
		t.Errorf("an intermediate that was not sent: %v, want refusal", err)
	}
	if err := verify(p.server); !errors.Is(err, ErrUnauthorized) {
		t.Errorf("a server certificate from the same CA: %v, want refusal", err)
	}
	if err := verify(p.otherCAChain); !errors.Is(err, ErrUnauthorized) {
		t.Errorf("a client certificate from another CA: %v, want refusal", err)
	}
	if err := verify(p.client, p.server); err != nil {
		t.Errorf("extra certificates after a good one are not the verdict: %v", err)
	}
}

// The relay credential is read from the Authorization header, which wins
// over the query form; the query form still works (for clients that have
// nothing else) and says once that it is deprecated, never with the token.
func TestBearerTokenPrefersTheHeaderAndWarnsOfTheQuery(t *testing.T) {
	var logged bytes.Buffer
	was := slog.Default()
	slog.SetDefault(slog.New(slog.NewTextHandler(&logged, nil)))
	defer slog.SetDefault(was)
	queryTokenWarning = sync.Once{}

	req := func(target, auth string) *http.Request {
		r := httptest.NewRequest(http.MethodGet, target, nil)
		if auth != "" {
			r.Header.Set("Authorization", auth)
		}
		return r
	}
	if got := bearerToken(req("/wt", "Bearer from-header")); got != "from-header" {
		t.Errorf("header: %q", got)
	}
	if got := bearerToken(req("/wt?token=from-query", "Bearer from-header")); got != "from-header" {
		t.Errorf("header over query: %q", got)
	}
	if logged.Len() != 0 {
		t.Errorf("the header form is not deprecated: %q", logged.String())
	}
	if got := bearerToken(req("/wt?token=from-query", "")); got != "from-query" {
		t.Errorf("query: %q", got)
	}
	bearerToken(req("/wt?token=again", ""))
	out := logged.String()
	if strings.Count(out, "deprecated") != 1 {
		t.Errorf("one warning, said once: %q", out)
	}
	if strings.Contains(out, "from-query") || strings.Contains(out, "again") {
		t.Errorf("the token is in the log: %q", out)
	}
	if got := bearerToken(req("/wt", "")); got != "" {
		t.Errorf("none: %q", got)
	}
}
