// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package main

import (
	"os"
	"os/exec"
	"path/filepath"
	"slices"
	"strings"
	"testing"
)

func TestPremises(t *testing.T) {
	for _, tc := range []struct {
		expr string
		want []string // rendered premises; nil with ok=false means undecidable
		ok   bool
	}{
		{`x \in {1, 2}`, nil, true},
		{`a = 1 => b = 2`, []string{`(a = 1)`}, true},
		{`(a = 1 /\ c = 3) => b = 2`, []string{`((a = 1 /\ c = 3))`}, true},
		{`a \/ b => c`, []string{`(a \/ b)`}, true},
		{`(p => q) /\ (r => s)`, []string{`(p)`, `(r)`}, true},
		{`a => (b => c)`, []string{`(a)`, `(a) /\ (b)`}, true},
		{`\A m \in S : f(m) => g(m)`, []string{`\E m \in S : (f(m))`}, true},
		{`\A j, k \in 1..Len(q) : j /= k => q[j] /= q[k]`, []string{`\E j, k \in 1..Len(q) : (j /= k)`}, true},
		{`[](a => <>b)`, []string{`(a)`}, true},
		{`a ~> b`, []string{`(a)`}, true},
		{`a \/ (b => c)`, nil, false},
		{`~(a => b)`, nil, false},
		{`IF a THEN b => c ELSE d`, nil, false},
		{`LET x == 1 IN x = 1 => y`, nil, false},
		{"\n    /\\ a => b\n    /\\ c", []string{`(a)`}, true},
		{"\n    /\\ a\n    /\\ b => c", []string{`(b)`}, true},
		{"x =>\n      /\\ a\n      /\\ b", []string{`(x)`}, true},
	} {
		ps, ok := premises(tokenize(tc.expr))
		if ok != tc.ok {
			t.Errorf("%q: ok = %v, want %v", tc.expr, ok, tc.ok)
			continue
		}
		var got []string
		for _, p := range ps {
			s, rok := p.render(tc.expr)
			if !rok {
				t.Errorf("%q: premise not renderable", tc.expr)
			}
			got = append(got, strings.TrimSpace(s))
		}
		if !slices.Equal(got, tc.want) {
			t.Errorf("%q: premises %q, want %q", tc.expr, got, tc.want)
		}
	}
}

func TestBulletPremiseKeepsLayout(t *testing.T) {
	expr := "\n    (\n      /\\ a\n      /\\ b\n    ) => c"
	ps, ok := premises(tokenize(expr))
	if !ok || len(ps) != 1 {
		t.Fatalf("premises: ok=%v n=%d", ok, len(ps))
	}
	got, ok := ps[0].render(expr)
	if !ok || !strings.Contains(got, "\n      /\\ a\n      /\\ b") {
		t.Fatalf("bullet premise lost its layout: %q", got)
	}
}

func TestParseConfig(t *testing.T) {
	cfg, err := parseConfig(`SPECIFICATION Spec
\* tlcgate: out-of-scope foo_Bar reached only after a timeout we do not model
CONSTANTS
    x = "INVARIANT inside a string"
    y = {"a"}
CHECK_DEADLOCK FALSE
INVARIANTS
  A
  B \* trailing comment
PROPERTY C
`)
	if err != nil {
		t.Fatal(err)
	}
	if got := cfg.invariants(); !slices.Equal(got, []string{"A", "B"}) {
		t.Errorf("invariants %q", got)
	}
	if got := cfg.properties(); !slices.Equal(got, []string{"C"}) {
		t.Errorf("properties %q", got)
	}
	if r := cfg.outOfScope["foo_Bar"]; !strings.HasPrefix(r, "reached only") {
		t.Errorf("out-of-scope reason %q", r)
	}
	rest := cfg.without("INVARIANTS", "PROPERTY", "CHECK_DEADLOCK")
	if strings.Contains(rest, "CHECK_DEADLOCK") || strings.Contains(rest, "PROPERTY C") || !strings.Contains(rest, `"INVARIANT inside a string"`) {
		t.Errorf("without:\n%s", rest)
	}
	if _, err := parseConfig("SPECIFICATION Spec\n\\* tlcgate: out-of-scope foo short\n"); err == nil {
		t.Error("a directive without a reason was accepted")
	}
	if _, err := parseConfig("SPECIFICATION Spec\n\\* tlcgate: skip foo because\n"); err == nil {
		t.Error("a malformed directive was accepted")
	}
}

// The March 2026 model's witnesses: all 31 states of its three honest
// processes and the premise of each of its six conditional invariants.
func TestMarchWitnesses(t *testing.T) {
	m, cfg := load(t, "../../formal/testdata/march2026/PairingCeremony")
	ws, err := deriveWitnesses(m, cfg)
	if err != nil {
		t.Fatal(err)
	}
	kinds := map[string]int{}
	for _, w := range ws {
		kinds[w.kind]++
	}
	if kinds["state"] != 31 || kinds["premise"] != 6 || kinds["declared"] != 0 {
		t.Fatalf("witness kinds %v, want 31 states and 6 premises", kinds)
	}
}

func TestUndeclaredUndecidablePremiseIsRefused(t *testing.T) {
	m, err := parseModule("---- MODULE M ----\nVARIABLES x_state\nx_A == \"A\"\nInv == x_state = x_A \\/ (x_state = x_A => TRUE)\n====\n")
	if err != nil {
		t.Fatal(err)
	}
	cfg, err := parseConfig("INIT Init\nNEXT Next\nINVARIANT Inv\n")
	if err != nil {
		t.Fatal(err)
	}
	if _, err := deriveWitnesses(m, cfg); err == nil || !strings.Contains(err.Error(), "define Premise_Inv") {
		t.Fatalf("err = %v, want a demand for Premise_Inv", err)
	}
	m.defs["Premise_Inv"] = "x_state = x_A"
	m.defOrder = append(m.defOrder, "Premise_Inv")
	if _, err := deriveWitnesses(m, cfg); err != nil {
		t.Fatal(err)
	}
}

func load(t *testing.T, base string) (*module, *tlcConfig) {
	t.Helper()
	src, err := os.ReadFile(base + ".tla")
	if err != nil {
		t.Fatal(err)
	}
	cfgSrc, err := os.ReadFile(base + ".cfg")
	if err != nil {
		t.Fatal(err)
	}
	m, err := parseModule(string(src))
	if err != nil {
		t.Fatal(err)
	}
	cfg, err := parseConfig(string(cfgSrc))
	if err != nil {
		t.Fatal(err)
	}
	return m, cfg
}

// tlcJar returns the pinned tla2tools.jar, skipping when it or java is
// absent. scripts/ci-run-tlc.sh runs the same checks where both are
// guaranteed (the bullseye tlc step and the CI tlc job), and fails there.
func tlcJar(t *testing.T) string {
	t.Helper()
	jar, err := filepath.Abs("../../formal/tla2tools.jar")
	if err != nil {
		t.Fatal(err)
	}
	if _, err := os.Stat(jar); err != nil {
		t.Skip("formal/tla2tools.jar absent (scripts/formal-fetch-tla2tools.sh); scripts/ci-run-tlc.sh runs this check")
	}
	if _, err := exec.LookPath("java"); err != nil {
		t.Skip("no java; scripts/ci-run-tlc.sh runs this check")
	}
	return jar
}

// The gate's reason to exist: TLC passes the March 2026 pairing model,
// and the gate rejects it because its server never leaves Idle.
func TestGateRejectsMarchModel(t *testing.T) {
	if testing.Short() {
		t.Skip("about 30s of TLC; scripts/ci-run-tlc.sh runs tlcgate -expect-vacuous on this model in the bullseye tlc step and the CI tlc job")
	}
	jar := tlcJar(t)
	r, err := check(checkArgs{jar: jar, model: "../../formal/testdata/march2026/PairingCeremony.tla", workers: "auto"})
	if err != nil {
		t.Fatal(err)
	}
	var unreached []string
	for _, u := range r.unreached {
		unreached = append(unreached, strings.Fields(u)[0])
	}
	for _, want := range []string{"jevond_GenerateToken", "jevond_Paired", "jevond_SessionActive", "ios_Paired", "cli_Done", "premise:WrongCodeDoesNotPair"} {
		if !slices.Contains(unreached, want) {
			t.Errorf("%s not reported unreachable; unreachable: %q", want, unreached)
		}
	}
	if !r.reached["jevond_Idle"] || !r.reached["ios_Idle"] {
		t.Errorf("initial states not reported reached: %v", r.reached)
	}
}

const tinyModel = `---- MODULE Tiny ----
EXTENDS Naturals
VARIABLES x_state, n
x_A == "x_A"
x_B == "x_B"
x_C == "x_C"
Init == x_state = x_A /\ n = 0
Next == \/ x_state = x_A /\ x_state' = x_B /\ n' = n + 1
        \/ x_state = x_B /\ x_state' = x_A /\ UNCHANGED n
Small == n < 3
Bounded == n <= 3
NeverC == x_state = x_C => n = 99
====
`

// A model with an unreachable state fails; declaring it out of scope
// with a reason passes; declaring a reachable state out of scope fails.
func TestGateOutOfScopeDirectives(t *testing.T) {
	jar := tlcJar(t)
	for _, tc := range []struct {
		directive  string
		unreached  int
		staleScope int
	}{
		{"", 2, 0}, // x_C and NeverC's premise
		{"\\* tlcgate: out-of-scope x_C kept as a constant for the next phase\n\\* tlcgate: out-of-scope premise:NeverC follows x_C, which is out of scope\n", 0, 0},
		{"\\* tlcgate: out-of-scope x_C kept as a constant for the next phase\n\\* tlcgate: out-of-scope premise:NeverC follows x_C, which is out of scope\n\\* tlcgate: out-of-scope x_B claimed unreachable, but it is not\n", 0, 1},
	} {
		dir := t.TempDir()
		if err := os.WriteFile(filepath.Join(dir, "Tiny.tla"), []byte(tinyModel), 0o644); err != nil {
			t.Fatal(err)
		}
		cfg := "INIT Init\nNEXT Next\nCONSTRAINT Small\n" + tc.directive + "INVARIANTS Bounded NeverC\n"
		if err := os.WriteFile(filepath.Join(dir, "Tiny.cfg"), []byte(cfg), 0o644); err != nil {
			t.Fatal(err)
		}
		r, err := check(checkArgs{jar: jar, model: filepath.Join(dir, "Tiny.tla"), workers: "1"})
		if err != nil {
			t.Fatal(err)
		}
		if len(r.unreached) != tc.unreached || len(r.staleScopes) != tc.staleScope {
			t.Errorf("directives %q: unreached %q, stale %q", tc.directive, r.unreached, r.staleScopes)
		}
	}
}
