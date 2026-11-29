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
	if s := string(b); !strings.Contains(s, "bash scripts/ci-run-tlc.sh > /tmp/bullseye/tlc.log") {
		t.Fatal("Makefile bullseye tlc step does not run scripts/ci-run-tlc.sh")
	}
	script, err := os.ReadFile(filepath.Join(root, "scripts", "ci-run-tlc.sh"))
	if err != nil {
		t.Fatal(err)
	}
	for _, needle := range []string{"for mod in PairingCeremony SessionMachine PathSwitch", "check_mutant PathSwitch "} {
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
