// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pairing_test

import (
	"context"
	"strings"
	"testing"
	"time"

	"github.com/marcelocantos/pigeon"
	"github.com/marcelocantos/pigeon/pairing"
)

const relayTokenTestToken = "pairing-relay-test-token"

// A relay that requires a registration token (BearerTokenAuth) admits a
// pairing whose Args.Token is right, end to end, and refuses one whose
// Token is wrong or missing: the responder's register and listen
// greetings both carry Args.Token.
func TestPairingThroughTokenGatedRelay(t *testing.T) {
	t.Parallel()
	relayURL := startTestRelayAuth(t, pigeon.BearerTokenAuth(relayTokenTestToken))

	t.Run("right token pairs", func(t *testing.T) {
		ctx, cancel := context.WithTimeout(context.Background(), 20*time.Second)
		defer cancel()
		bid := newTestIdentity(t, "responder")
		cid := newTestIdentity(t, "initiator")

		pairer, err := pairing.Register(ctx, &pairing.Args{Relay: relayURL, Identity: bid, TLS: relayTLS(t), Token: relayTokenTestToken})
		if err != nil {
			t.Fatalf("pairing.Register: %v", err)
		}
		defer pairer.Close()
		cer, err := pairer.Accept(ctx)
		if err != nil {
			t.Fatalf("Accept with the right token: %v", err)
		}
		defer cer.Close()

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
		if res.rec.PeerInstanceID != cid.InstanceID() {
			t.Errorf("responder's record names %q, want %q", res.rec.PeerInstanceID, cid.InstanceID())
		}
	})

	for name, token := range map[string]string{
		"wrong token refused":   relayTokenTestToken + "-wrong",
		"missing token refused": "",
	} {
		t.Run(name, func(t *testing.T) {
			ctx, cancel := context.WithTimeout(context.Background(), 20*time.Second)
			defer cancel()
			pairer, err := pairing.Register(ctx, &pairing.Args{Relay: relayURL, Identity: newTestIdentity(t, "responder"), TLS: relayTLS(t), Token: token})
			if err != nil {
				t.Fatalf("pairing.Register: %v", err)
			}
			defer pairer.Close()
			cer, err := pairer.Accept(ctx)
			if err == nil {
				_ = cer.Close()
				t.Fatalf("Accept with token %q was admitted by a relay that requires a different one", token)
			}
			if cer != nil {
				t.Errorf("a refused Accept returned a ceremony")
			}
			if !strings.Contains(err.Error(), "unauthorized") {
				t.Errorf("Accept was refused for another reason: %v", err)
			}
		})
	}
}
