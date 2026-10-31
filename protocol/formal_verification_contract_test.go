// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package protocol

import (
	"os"
	"path/filepath"
	"strings"
	"testing"
)

const contractDoc = "../docs/formal-verification-architecture-contract.md"

// 🎯T55.1 contract tests: architecture and gaps only — not 🎯T55.2 implementation.
func TestT55_1ContractDocumentPresent(t *testing.T) {
	b, err := os.ReadFile(contractDoc)
	if err != nil {
		t.Fatalf("read contract: %v", err)
	}
	text := string(b)
	for _, needle := range []string{
		"Contract v2",
		"SessionEnrollment.tla",
		"EnrollmentComplete",
		"ValidPairingRecord",
		"Session.tla",
		"Session_Pairing.tla",
		"transport-only budget",
		"T55.2",
	} {
		if !strings.Contains(text, needle) {
			t.Fatalf("contract missing %q", needle)
		}
	}
}

func TestT55_1ForbiddenComposedTLAFilesAbsent(t *testing.T) {
	formal := filepath.Join("..", "formal")
	for _, name := range []string{"Session.tla", "Session_Pairing.tla"} {
		if _, err := os.Stat(filepath.Join(formal, name)); err == nil {
			t.Fatalf("forbidden composed artifact exists: formal/%s", name)
		}
	}
}

func TestT55_1SessionEnrollmentNotYetGenerated(t *testing.T) {
	path := filepath.Join("..", "formal", "SessionEnrollment.tla")
	if _, err := os.Stat(path); err == nil {
		t.Fatal("SessionEnrollment.tla exists before 🎯T55.2 — update contract status")
	}
}

func TestT55_1SessionMachineCfgTransportOnly(t *testing.T) {
	cfg, err := os.ReadFile(filepath.Join("..", "formal", "SessionMachine.cfg"))
	if err != nil {
		t.Fatalf("read SessionMachine.cfg: %v", err)
	}
	text := string(cfg)
	for _, forbidden := range []string{
		"NoTokenReuse",
		"NoNonceReuse",
		"AuthRequiresCompletedPairing",
		"DeviceSecretSecrecy",
		"MitMPrevented",
	} {
		if strings.Contains(text, forbidden) {
			t.Fatalf("SessionMachine.cfg must stay transport-only; found %q", forbidden)
		}
	}
}

func TestT55_1NoNonceReuseStillTautologicalInYAML(t *testing.T) {
	p, err := LoadYAML("session.yaml")
	if err != nil {
		t.Fatalf("LoadYAML: %v", err)
	}
	var expr string
	for _, prop := range p.Properties {
		if prop.Name == "NoNonceReuse" {
			expr = prop.Expr
			break
		}
	}
	if expr == "" {
		t.Fatal("NoNonceReuse property missing from session.yaml")
	}
	if strings.Contains(expr, `\ {received_auth_nonce}`) {
		t.Log("known 🎯T55.2 gap: NoNonceReuse expr is still tautological in session.yaml")
	}
}

func TestT55_1NonceFreshNotOnAuthCheckVerify(t *testing.T) {
	p, err := LoadYAML("session.yaml")
	if err != nil {
		t.Fatalf("LoadYAML: %v", err)
	}
	found := false
	for _, a := range p.Actors {
		if a.Name != "backend" {
			continue
		}
		for _, tr := range a.FlattenedTransitions() {
			if tr.From != "AuthCheck" || tr.To != "SessionActive" {
				continue
			}
			if tr.On.Kind != TriggerInternal || tr.On.Desc != "verify" {
				continue
			}
			found = true
			if tr.Guard == "nonce_fresh" {
				t.Fatal("nonce_fresh unexpectedly live — update contract §5.1 status")
			}
		}
	}
	if !found {
		t.Fatal("expected backend AuthCheck -> SessionActive on verify transition")
	}
	t.Log("known 🎯T55.2 gap: nonce_fresh guard not wired on AuthCheck verify (device_known only today)")
}
