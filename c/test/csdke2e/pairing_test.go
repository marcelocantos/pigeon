// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build csdke2e

package csdke2e

// C <-> Go cross-implementation pairing (🎯T73.5): one side is a C
// application pairing over the native ngtcp2 stack, the other the Go
// pairing package over quic-go, through an in-process relay, in both
// role assignments.

import (
	"bytes"
	"context"
	"crypto/ecdh"
	"crypto/rand"
	"testing"
	"time"

	"github.com/marcelocantos/pigeon/crypto"
	"github.com/marcelocantos/pigeon/pairing"
)

// checkPair asserts the two records describe one pairing.
func checkPair(t *testing.T, initiator, responder *crypto.PairingRecord, iniPub, resPub []byte) {
	t.Helper()
	if initiator.Role != crypto.RoleInitiator || responder.Role != crypto.RoleResponder {
		t.Errorf("roles: initiator=%d responder=%d", initiator.Role, responder.Role)
	}
	if !bytes.Equal(initiator.PeerStaticPublic, resPub) || initiator.PeerInstanceID != crypto.InstanceIDFromPublicKey(resPub) {
		t.Errorf("initiator's record names %s", initiator.PeerInstanceID)
	}
	if !bytes.Equal(responder.PeerStaticPublic, iniPub) || responder.PeerInstanceID != crypto.InstanceIDFromPublicKey(iniPub) {
		t.Errorf("responder's record names %s", responder.PeerInstanceID)
	}
	if !bytes.Equal(initiator.PairingSecret, responder.PairingSecret) {
		t.Error("pairing secrets differ")
	}
}

func TestPairingCResponderGoInitiator(t *testing.T) {
	relay := startRelay(t)
	defer relay.stop()
	ctx, cancel := context.WithTimeout(context.Background(), 30*time.Second)
	defer cancel()

	priv, err := ecdh.X25519().GenerateKey(rand.Reader)
	if err != nil {
		t.Fatal(err)
	}
	r, err := newCResponder(relay.host, relay.port, relay.url, priv, time.Now().Add(time.Minute))
	if err != nil {
		t.Fatal(err)
	}
	defer r.free()
	type cResult struct {
		out *cPairOutcome
		err error
	}
	cDone := make(chan cResult, 1)
	go func() {
		out, err := r.run(true)
		cDone <- cResult{out, err}
	}()

	cid, err := crypto.NewFileIdentity(t.TempDir() + "/initiator.json")
	if err != nil {
		t.Fatal(err)
	}
	cer, err := pairing.Initiate(ctx, &pairing.InitiateArgs{Rendezvous: r.token(), Identity: cid, TLS: clientTLS(t)})
	if err != nil {
		t.Fatalf("Go initiator: %v", err)
	}
	defer cer.Close()
	code, err := cer.Code(ctx)
	if err != nil {
		t.Fatalf("Go initiator code: %v", err)
	}
	goRec, err := cer.Confirm(ctx)
	if err != nil {
		t.Fatalf("Go initiator confirm: %v", err)
	}
	c := <-cDone
	if c.err != nil {
		t.Fatalf("C responder: %v", c.err)
	}
	if c.out.code != code {
		t.Fatalf("codes: C=%q Go=%q", c.out.code, code)
	}
	resPub := priv.PublicKey().Bytes()
	cRec, err := crypto.UnmarshalPairingRecord(c.out.record, resPub)
	if err != nil {
		t.Fatalf("Go decode of the C record: %v", err)
	}
	checkPair(t, goRec, cRec, cid.PublicKey(), resPub)
}

func TestPairingGoResponderCInitiator(t *testing.T) {
	relay := startRelay(t)
	defer relay.stop()
	ctx, cancel := context.WithTimeout(context.Background(), 30*time.Second)
	defer cancel()

	bid, err := crypto.NewFileIdentity(t.TempDir() + "/responder.json")
	if err != nil {
		t.Fatal(err)
	}
	pairer, err := pairing.Register(ctx, &pairing.Args{Relay: relay.url, Identity: bid, TLS: clientTLS(t)})
	if err != nil {
		t.Fatal(err)
	}
	defer pairer.Close()
	cer, err := pairer.Accept(ctx)
	if err != nil {
		t.Fatalf("Go responder: %v", err)
	}
	defer cer.Close()
	type goResult struct {
		rec  *crypto.PairingRecord
		code string
		err  error
	}
	goCh := make(chan goResult, 1)
	go func() {
		code, err := cer.Code(ctx)
		if err != nil {
			goCh <- goResult{err: err}
			return
		}
		rec, err := cer.Confirm(ctx)
		goCh <- goResult{rec: rec, code: code, err: err}
	}()

	priv, err := ecdh.X25519().GenerateKey(rand.Reader)
	if err != nil {
		t.Fatal(err)
	}
	out, err := cInitiate(relay.host, relay.port, cer.Token, priv, true)
	if err != nil {
		t.Fatalf("C initiator: %v", err)
	}
	g := <-goCh
	if g.err != nil {
		t.Fatalf("Go responder: %v", g.err)
	}
	if out.code != g.code {
		t.Fatalf("codes: C=%q Go=%q", out.code, g.code)
	}
	iniPub := priv.PublicKey().Bytes()
	cRec, err := crypto.UnmarshalPairingRecord(out.record, iniPub)
	if err != nil {
		t.Fatalf("Go decode of the C record: %v", err)
	}
	checkPair(t, cRec, g.rec, iniPub, bid.PublicKey())
}
