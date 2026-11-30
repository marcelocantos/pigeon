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

// The 🎯T55 invariants that remain in session.yaml's Handshake phase.
// NoTokenReuse, DeviceSecretSecrecy and MitMPrevented went with the v1
// enrollment sketch (🎯T74); TestSessionYAMLHasNoV1Enrollment keeps them
// out.
var sessionEnrollmentInvariants = []string{
	"AuthRequiresCompletedPairing",
	"SessionRequiresKeyConfirmation",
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

// Protocol v2 (🎯T73.4): reconnect has no auth nonces. The backend's
// session exists only after the confirm record verifies under this
// handshake's keys, so replay protection is key confirmation, not a
// nonce set.
func TestSessionRequiresKeyConfirmationPropertyPresentInYAML(t *testing.T) {
	p, err := LoadYAML("session.yaml")
	if err != nil {
		t.Fatalf("LoadYAML: %v", err)
	}
	expr := propertyExpr(p, "SessionRequiresKeyConfirmation")
	if strings.TrimSpace(expr) == "" {
		t.Fatal("SessionRequiresKeyConfirmation property missing from session.yaml")
	}
	// Non-vacuous: it must tie SessionActive to this handshake's fresh
	// responder ephemeral.
	for _, needle := range []string{"backend_SessionActive", "backend_session_eph", "confirmed_session_key"} {
		if !strings.Contains(expr, needle) {
			t.Fatalf("SessionRequiresKeyConfirmation does not mention %s: %s", needle, expr)
		}
	}
}

// The backend reaches SessionActive only from AwaitConfirm, on the
// confirm record, under the confirm_valid guard (section 7), and the
// model's messages are exactly the v2 handshake's and the transport
// phase's: the v1 activation exchange and the v1 enrollment messages are
// gone, and a new message is a deliberate change to this list.
func TestSessionActiveRequiresConfirmGuard(t *testing.T) {
	p, err := LoadYAML("session.yaml")
	if err != nil {
		t.Fatalf("LoadYAML: %v", err)
	}
	want := map[string]bool{
		// The v2 session handshake (docs/protocol-v2.md section 10).
		"session_message1": true, "session_message2": true, "session_confirm": true,
		// Transport: candidates and path health.
		"candidates": true, "pair_check": true, "pair_check_ack": true, "path_ping": true, "path_pong": true,
	}
	for _, m := range p.Messages {
		if !want[string(m.Type)] {
			t.Fatalf("session.yaml declares message %q, which is not in the v2 model", m.Type)
		}
	}
	if len(p.Messages) != len(want) {
		t.Fatalf("session.yaml declares %d messages, want %d", len(p.Messages), len(want))
	}
	found := false
	for _, a := range p.Actors {
		if a.Name != "backend" {
			continue
		}
		for _, tr := range a.FlattenedTransitions() {
			if tr.To != "SessionActive" {
				continue
			}
			if tr.From != "AwaitConfirm" || tr.On.Kind != TriggerRecv || tr.On.Msg != "session_confirm" ||
				tr.Guard != "confirm_valid" {
				t.Fatalf("backend reaches SessionActive by %+v, want AwaitConfirm on session_confirm [confirm_valid]", tr)
			}
			found = true
		}
	}
	if !found {
		t.Fatal("backend has no transition to SessionActive")
	}
}

// 🎯T74: the v1 enrollment sketch (token, ECDH and code exchange, its
// MitM adversary and the invariants about it) was never model-checked —
// protogen does not export the phase — so it read as a security claim
// nothing backed. v2 pairing is protocol/pairing.yaml; its security is
// ProVerif's (formal/proverif). Keep the sketch from coming back.
func TestSessionYAMLHasNoV1Enrollment(t *testing.T) {
	p, err := LoadYAML("session.yaml")
	if err != nil {
		t.Fatalf("LoadYAML: %v", err)
	}
	if len(p.AdvActions) != 0 || p.AdvGuard != "" {
		t.Fatalf("session.yaml declares %d adversary actions (guard %q); no TLC module runs them", len(p.AdvActions), p.AdvGuard)
	}
	for _, ph := range p.Phases {
		if ph.Adversary {
			t.Fatalf("session.yaml phase %s enables the adversary; no TLC module runs it", ph.Name)
		}
	}
	for _, prop := range p.Properties {
		switch prop.Name {
		case "NoTokenReuse", "DeviceSecretSecrecy", "MitMPrevented", "MitMDetectedByCodeMismatch":
			t.Fatalf("session.yaml declares v1 enrollment property %s", prop.Name)
		}
	}
	for _, op := range p.Operators {
		switch op.Name {
		case "KeyRank", "DeriveKey", "DeriveCode":
			t.Fatalf("session.yaml declares v1 ECDH operator %s", op.Name)
		}
	}
	for _, v := range p.Vars {
		if strings.HasPrefix(v.Name, "adv") || strings.Contains(v.Name, "token") ||
			strings.Contains(v.Name, "ecdh") || strings.Contains(v.Name, "code") {
			t.Fatalf("session.yaml declares v1 enrollment variable %s", v.Name)
		}
	}
}

func propertyExpr(p *Protocol, name string) string {
	for _, prop := range p.Properties {
		if prop.Name == name {
			return prop.Expr
		}
	}
	return ""
}
