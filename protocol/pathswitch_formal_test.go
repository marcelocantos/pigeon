// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package protocol_test

import (
	"os"
	"path/filepath"
	"regexp"
	"strings"
	"testing"

	"github.com/marcelocantos/pigeon/protocol"
)

// ENT-006 / 🎯T60.6: PathSwitch TLC is in bullseye; checked cfg invariants are
// non-tautological; negative oracle fixtures exist. Go executor dispatch remains out of scope.
// 🎯T97.1: the cfg checks every property the YAML declares.

var pathSwitchCfgSemanticInvariants = []string{
	"BackoffBounded",
	"BackoffResetsOnSuccess",
	"MonitorOffOnFallback",
}

func TestT60_6MakefileBullseyeRunsPathSwitchTLC(t *testing.T) {
	root := repoRoot(t)
	b, err := os.ReadFile(filepath.Join(root, "Makefile"))
	if err != nil {
		t.Fatal(err)
	}
	// The bullseye tlc step runs scripts/ci-run-tlc.sh, which checks each
	// model and its mutant (🎯T72.7).
	if s := string(b); !strings.Contains(s, "bash scripts/ci-run-tlc.sh > $(BULLSEYE_OUT)/tlc.log") {
		t.Fatal("Makefile bullseye tlc step does not run scripts/ci-run-tlc.sh")
	}
	script, err := os.ReadFile(filepath.Join(root, "scripts", "ci-run-tlc.sh"))
	if err != nil {
		t.Fatal(err)
	}
	for _, needle := range []string{"models=(PairingCeremony SessionMachine PathSwitch", "check_mutant PathSwitch "} {
		if !strings.Contains(string(script), needle) {
			t.Fatalf("scripts/ci-run-tlc.sh missing %q", needle)
		}
	}
}

func TestT60_6PathSwitchCfgListsSemanticInvariants(t *testing.T) {
	root := repoRoot(t)
	b, err := os.ReadFile(filepath.Join(root, "formal", "PathSwitch.cfg"))
	if err != nil {
		t.Fatal(err)
	}
	text := string(b)
	for _, inv := range pathSwitchCfgSemanticInvariants {
		if !strings.Contains(text, inv) {
			t.Fatalf("PathSwitch.cfg must list %q (non-tautological bullseye subset)", inv)
		}
	}
}

var pathSwitchTautologyOnly = regexp.MustCompile(`^[a-z_]+ \\in \{`)

// 🎯T97.1: PathSwitch.cfg checks exactly the properties pathswitch.yaml
// declares, so a property cannot sit in the YAML looking checked.
func TestPathSwitchCfgChecksEveryYAMLProperty(t *testing.T) {
	root := repoRoot(t)
	p, err := protocol.LoadYAML(filepath.Join(root, "protocol", "pathswitch.yaml"))
	if err != nil {
		t.Fatalf("LoadYAML pathswitch.yaml: %v", err)
	}
	b, err := os.ReadFile(filepath.Join(root, "formal", "PathSwitch.cfg"))
	if err != nil {
		t.Fatal(err)
	}
	// INVARIANTS is the cfg's last section: every name after it, outside
	// comments, is a checked invariant.
	_, after, ok := strings.Cut(string(b), "\nINVARIANTS")
	if !ok {
		t.Fatal("formal/PathSwitch.cfg has no INVARIANTS section")
	}
	listed := map[string]bool{}
	for _, line := range strings.Split(after, "\n") {
		line, _, _ = strings.Cut(line, `\*`)
		for _, name := range strings.Fields(line) {
			listed[name] = true
		}
	}
	for _, prop := range p.Properties {
		if prop.Kind != protocol.Invariant {
			t.Fatalf("%s is a %v property; PathSwitch.cfg checks invariants only", prop.Name, prop.Kind)
		}
		if !listed[prop.Name] {
			t.Errorf("pathswitch.yaml declares %s but formal/PathSwitch.cfg does not check it", prop.Name)
		}
		delete(listed, prop.Name)
	}
	for name := range listed {
		t.Errorf("formal/PathSwitch.cfg checks %s, which pathswitch.yaml does not declare", name)
	}
}

func TestT60_6PathSwitchCfgInvariantsNonTautological(t *testing.T) {
	root := repoRoot(t)
	p, err := protocol.LoadYAML(filepath.Join(root, "protocol", "pathswitch.yaml"))
	if err != nil {
		t.Fatalf("LoadYAML pathswitch.yaml: %v", err)
	}
	byName := make(map[string]string, len(p.Properties))
	for _, prop := range p.Properties {
		byName[prop.Name] = strings.TrimSpace(prop.Expr)
	}
	for _, inv := range pathSwitchCfgSemanticInvariants {
		expr, ok := byName[inv]
		if !ok {
			t.Fatalf("pathswitch.yaml missing property %q", inv)
		}
		if expr == "" {
			t.Fatalf("%q has empty expr", inv)
		}
		if pathSwitchTautologyOnly.MatchString(expr) {
			t.Fatalf("%q expr %q is only a domain membership check (T55 tautology risk)", inv, expr)
		}
	}
}

func TestT60_6PathSwitchBrokenOracleFixturePresent(t *testing.T) {
	root := repoRoot(t)
	formal := filepath.Join(root, "formal")
	mod := filepath.Join(formal, "PathSwitchOracleBroken.tla")
	mb, err := os.ReadFile(mod)
	if err != nil {
		t.Fatal(err)
	}
	s := string(mb)
	if !strings.Contains(s, "backoff_level' = 1") || !strings.Contains(s, "backend_LANOffered_to_LANActive") {
		t.Fatal("PathSwitchOracleBroken.tla missing intentional backoff mutation on LAN activate")
	}
	cfg, err := os.ReadFile(filepath.Join(formal, "testdata", "PathSwitchBroken.cfg"))
	if err != nil {
		t.Fatal(err)
	}
	if !strings.Contains(string(cfg), "BackoffResetsOnSuccess") {
		t.Fatal("PathSwitchBroken.cfg must check BackoffResetsOnSuccess")
	}
}
