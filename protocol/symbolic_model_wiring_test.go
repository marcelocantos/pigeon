// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package protocol_test

import (
	"os"
	"path/filepath"
	"strings"
	"testing"

	"gopkg.in/yaml.v3"
)

// 🎯T73.11 / audit H7: the TLC pairing model has no adversary, so its MitM
// invariants have a false antecedent and cannot fail. They must not be
// listed as checked until protocol/tla.go emits adversary actions.
func TestPairingCeremonyCfgListsNoVacuousMitMInvariants(t *testing.T) {
	root := repoRoot(t)
	b, err := os.ReadFile(filepath.Join(root, "formal", "PairingCeremony.cfg"))
	if err != nil {
		t.Fatal(err)
	}
	inInvariants := false
	for _, line := range strings.Split(string(b), "\n") {
		field := strings.TrimSpace(line)
		switch {
		case field == "INVARIANTS":
			inInvariants = true
		case inInvariants && (field == "" || strings.HasPrefix(field, `\*`)):
			inInvariants = false
		case inInvariants && (field == "MitMDetectedByCodeMismatch" || field == "MitMPreventsPairing"):
			t.Fatalf("PairingCeremony.cfg checks %s, which cannot fail without adversary actions (audit H7)", field)
		}
	}
	if _, err := os.Stat(filepath.Join(root, "formal", "PairingCeremony-invariants.cfg")); err == nil {
		t.Fatal("formal/PairingCeremony-invariants.cfg is orphaned and lists unchecked invariants; delete it")
	}
}

// The symbolic models only protect anything while a gate runs them.
func TestProVerifModelsRunInBullseyeAndCI(t *testing.T) {
	root := repoRoot(t)
	mk, err := os.ReadFile(filepath.Join(root, "Makefile"))
	if err != nil {
		t.Fatal(err)
	}
	makefile := string(mk)
	for _, needle := range []string{
		"bash scripts/formal-proverif.sh > $(BULLSEYE_OUT)/proverif.log",
		"test-c tlc proverif interop",
	} {
		if !strings.Contains(makefile, needle) {
			t.Fatalf("Makefile bullseye target missing %q", needle)
		}
	}

	b, err := os.ReadFile(filepath.Join(root, ".github", "workflows", "ci.yml"))
	if err != nil {
		t.Fatal(err)
	}
	var wf struct {
		Jobs map[string]struct {
			Steps []struct {
				Run string `yaml:"run"`
			} `yaml:"steps"`
		} `yaml:"jobs"`
	}
	if err := yaml.Unmarshal(b, &wf); err != nil {
		t.Fatalf("ci.yml: %v", err)
	}
	for _, step := range wf.Jobs["tlc"].Steps {
		// The step writes the log the security-claims gate reads (🎯T97.9).
		if strings.Contains(step.Run, "bash scripts/formal-proverif.sh") && !strings.Contains(step.Run, "|| true") {
			return
		}
	}
	t.Fatal("ci.yml tlc job does not run scripts/formal-proverif.sh")
}
