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

var sessionEnrollmentInvariants = []string{
	"NoTokenReuse",
	"AuthRequiresCompletedPairing",
	"NoNonceReuse",
	"DeviceSecretSecrecy",
	"MitMPrevented",
}

// 🎯T55.1 contract tests: architecture invariants and forward-compatible 🎯T55.2 wiring checks.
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

// When 🎯T55.2 emits SessionEnrollment, the contract requires cfg, CI TLC, and negative oracle.
func TestT55_1SessionEnrollmentWiringWhenModulePresent(t *testing.T) {
	formal := filepath.Join("..", "formal")
	enrollmentTLA := filepath.Join(formal, "SessionEnrollment.tla")
	if _, err := os.Stat(enrollmentTLA); err != nil {
		return
	}
	cfg, err := os.ReadFile(filepath.Join(formal, "SessionEnrollment.cfg"))
	if err != nil {
		t.Fatalf("SessionEnrollment.tla exists but SessionEnrollment.cfg missing: %v", err)
	}
	cfgText := string(cfg)
	for _, inv := range sessionEnrollmentInvariants {
		if !strings.Contains(cfgText, inv) {
			t.Fatalf("SessionEnrollment.cfg must list %q (contract §5)", inv)
		}
	}
	script, err := os.ReadFile(filepath.Join("..", "scripts", "ci-run-tlc.sh"))
	if err != nil {
		t.Fatalf("read ci-run-tlc.sh: %v", err)
	}
	if !strings.Contains(string(script), "SessionEnrollment") {
		t.Fatal("SessionEnrollment.tla present but scripts/ci-run-tlc.sh does not run SessionEnrollment")
	}
	if _, err := os.Stat(filepath.Join(formal, "SessionEnrollmentOracleBroken.tla")); err != nil {
		t.Fatal("SessionEnrollment.tla present but formal/SessionEnrollmentOracleBroken.tla missing (contract §5.2)")
	}
	if _, err := os.Stat(filepath.Join(formal, "SessionEnrollmentOracleBrokenGuard.tla")); err != nil {
		t.Fatal("SessionEnrollment.tla present but formal/SessionEnrollmentOracleBrokenGuard.tla missing (T55.2.step1 guard-drop oracle)")
	}
}

func TestT55_1SessionMachineCfgTransportOnly(t *testing.T) {
	cfg, err := os.ReadFile(filepath.Join("..", "formal", "SessionMachine.cfg"))
	if err != nil {
		t.Fatalf("read SessionMachine.cfg: %v", err)
	}
	text := string(cfg)
	for _, forbidden := range sessionEnrollmentInvariants {
		if strings.Contains(text, forbidden) {
			t.Fatalf("SessionMachine.cfg must stay transport-only; found %q", forbidden)
		}
	}
}

func TestT55_1NoNonceReusePropertyPresentInYAML(t *testing.T) {
	p, err := LoadYAML("session.yaml")
	if err != nil {
		t.Fatalf("LoadYAML: %v", err)
	}
	for _, prop := range p.Properties {
		if prop.Name == "NoNonceReuse" {
			if strings.TrimSpace(prop.Expr) == "" {
				t.Fatal("NoNonceReuse property has empty expr")
			}
			return
		}
	}
	t.Fatal("NoNonceReuse property missing from session.yaml")
}

// Once nonce_fresh guards AuthCheck→SessionActive verify, NoNonceReuse must be checkable (§5.1).
func TestT55_1NonceFreshGuardImpliesCheckableNoNonceReuse(t *testing.T) {
	p, err := LoadYAML("session.yaml")
	if err != nil {
		t.Fatalf("LoadYAML: %v", err)
	}
	if !authCheckVerifyNonceFreshLive(p) {
		return
	}
	expr := noNonceReuseExpr(p)
	if expr == "" {
		t.Fatal("nonce_fresh live but NoNonceReuse property missing")
	}
	if strings.Contains(expr, `\ {received_auth_nonce}`) {
		t.Fatal("nonce_fresh live but NoNonceReuse expr is still tautological (contract §5.1)")
	}
	enrollmentTLA := filepath.Join("..", "formal", "SessionEnrollment.tla")
	if _, err := os.Stat(enrollmentTLA); err != nil {
		return
	}
	if _, err := os.Stat(filepath.Join("..", "formal", "SessionEnrollmentOracleBroken.tla")); err != nil {
		t.Fatal("nonce_fresh live with SessionEnrollment module present but SessionEnrollmentOracleBroken.tla missing")
	}
}

func authCheckVerifyNonceFreshLive(p *Protocol) bool {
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
			switch tr.Guard {
			case "nonce_fresh":
				return true
			case "device_known":
				return false
			default:
				return guardExprEnforcesNonceFreshness(p, tr.Guard)
			}
		}
	}
	return false
}

func guardExprEnforcesNonceFreshness(p *Protocol, id GuardID) bool {
	if id == "" {
		return false
	}
	for _, g := range p.Guards {
		if g.ID != id {
			continue
		}
		expr := g.Expr
		if strings.Contains(expr, "nonce_fresh") {
			return true
		}
		if strings.Contains(expr, "auth_nonces_used") && strings.Contains(expr, "received_auth_nonce") {
			return !strings.Contains(expr, `\ {received_auth_nonce}`)
		}
		return false
	}
	return false
}

func noNonceReuseExpr(p *Protocol) string {
	for _, prop := range p.Properties {
		if prop.Name == "NoNonceReuse" {
			return prop.Expr
		}
	}
	return ""
}

// 🎯T55.2.step1: replay-capable bounded enrollment model and guard-drop negative oracle.

func TestT55_2Step2RuntimeDoesNotLeakFormalSlice(t *testing.T) {
	for _, path := range []string{
		filepath.Join("..", "protocol", "session_gen.go"),
		filepath.Join("..", "c", "src", "session_gen.c"),
		filepath.Join("..", "Sources", "PigeonCore", "SessionMachine.swift"),
		filepath.Join("..", "web", "src", "SessionMachine.ts"),
	} {
		b, err := os.ReadFile(path)
		if err != nil {
			t.Fatalf("read %s: %v", path, err)
		}
		s := string(b)
		for _, forbidden := range []string{
			"reauth_probe",
			"ReauthProbe",
			"REAUTH_PROBE",
			"nonce_a",
			"nonce_b",
			"pending_auth_nonce",
			"pendingAuthNonce",
		} {
			if strings.Contains(s, forbidden) {
				t.Fatalf("%s must not contain formal-only runtime leak %q (T55.2.step2)", path, forbidden)
			}
		}
	}
}

func TestT55_2Step1ReplayCapableFormalModel(t *testing.T) {
	formal := filepath.Join("..", "formal")
	enrollmentTLA := filepath.Join(formal, "SessionEnrollment.tla")
	b, err := os.ReadFile(enrollmentTLA)
	if err != nil {
		t.Fatalf("read SessionEnrollment.tla: %v", err)
	}
	text := string(b)
	for _, needle := range []string{
		"backend_SessionActive_to_Paired_reauth_probe",
		"backend_Paired_to_AuthCheck_on_auth_request_incoming_auth_nonce_fresh",
		"client_SessionActive_to_Reconnect_reauth_probe",
		"nonce_a",
		"nonce_b",
		"Adv_session_replay",
		"backend_state = backend_Paired",
		"EnrollmentAssumesValidPairingRecord",
		"AuthCheckImpliesFreshNonce",
	} {
		if !strings.Contains(text, needle) {
			t.Fatalf("SessionEnrollment.tla missing replay slice marker %q", needle)
		}
	}
	cfg, err := os.ReadFile(filepath.Join(formal, "SessionEnrollment.cfg"))
	if err != nil {
		t.Fatalf("read SessionEnrollment.cfg: %v", err)
	}
	cfgText := string(cfg)
	for _, inv := range []string{
		"EnrollmentCompletes",
		"AuthCheckImpliesFreshNonce",
		"NoDuplicateAuthAccept",
		"EnrollmentAssumesValidPairingRecord",
	} {
		if !strings.Contains(cfgText, inv) {
			t.Fatalf("SessionEnrollment.cfg must check %q (T55.2.step1)", inv)
		}
	}
	guardTLA, err := os.ReadFile(filepath.Join(formal, "SessionEnrollmentOracleBrokenGuard.tla"))
	if err != nil {
		t.Fatalf("read guard oracle: %v", err)
	}
	guardText := string(guardTLA)
	verifyIdx := strings.Index(guardText, "backend_AuthCheck_to_SessionActive")
	if verifyIdx < 0 {
		t.Fatal("guard-drop oracle missing verify transition")
	}
	verifyChunk := guardText[verifyIdx : verifyIdx+600]
	if strings.Contains(verifyChunk, "received_auth_nonce \\notin auth_nonces_used") {
		t.Fatal("guard-drop oracle must remove verify freshness guard on AuthCheck→SessionActive")
	}
	if !strings.Contains(verifyChunk, "received_device_id \\in paired_devices") {
		t.Fatal("guard-drop oracle should keep device-known half of verify guard")
	}
}
