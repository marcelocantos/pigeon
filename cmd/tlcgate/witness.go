// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package main

import (
	"fmt"
	"regexp"
	"sort"
	"strings"
)

// A witness is a state predicate that some reachable state must satisfy
// for the model's run to mean anything.
type witness struct {
	name string // shown in reports and named by out-of-scope directives
	expr string // TLA+ expression over the model's variables
	kind string // "state", "premise" or "declared"
}

var stringLiteral = regexp.MustCompile(`^"[^"]*"$`)

// deriveWitnesses lists a model's witnesses:
//
//   - every state of every honest actor: for each variable X_state, each
//     definition X_S == "..." gives the witness X_state = X_S (the
//     convention protocol/tla.go generates and the hand-written models
//     follow);
//   - the premise of every implication in every checked invariant and
//     property, read off its syntax, or declared as Premise_<Name>
//     (or Premise_<Name>_<suffix>) when the syntax does not show it;
//   - every Reach_* and Premise_* definition the model declares.
func deriveWitnesses(m *module, cfg *tlcConfig) ([]witness, error) {
	var ws []witness
	var errs []string

	// Actor states.
	var stateVars []string
	for _, v := range m.vars {
		if strings.HasSuffix(v, "_state") {
			stateVars = append(stateVars, v)
		}
	}
	for _, name := range m.defOrder {
		if !stringLiteral.MatchString(strings.TrimSpace(m.defs[name])) {
			continue
		}
		best := ""
		for _, v := range stateVars {
			prefix := strings.TrimSuffix(v, "_state") + "_"
			if strings.HasPrefix(name, prefix) && len(v) > len(best) {
				best = v
			}
		}
		if best != "" {
			ws = append(ws, witness{name: name, expr: best + " = " + name, kind: "state"})
		}
	}

	// Premises of checked conditionals.
	declared := func(inv string) []string {
		var out []string
		for _, name := range m.defOrder {
			if name == "Premise_"+inv || strings.HasPrefix(name, "Premise_"+inv+"_") {
				out = append(out, name)
			}
		}
		return out
	}
	checked := append(cfg.invariants(), cfg.properties()...)
	for _, inv := range checked {
		body, ok := m.defs[inv]
		if !ok {
			errs = append(errs, fmt.Sprintf("%s is checked but not defined at top level of module %s", inv, m.name))
			continue
		}
		ps, ok := premises(tokenize(body))
		if !ok {
			if len(declared(inv)) == 0 {
				errs = append(errs, fmt.Sprintf("%s holds an implication whose premise the gate cannot read off its syntax; define Premise_%s", inv, inv))
			}
			continue
		}
		for k, p := range ps {
			expr, ok := p.render(body)
			if !ok {
				if len(declared(inv)) == 0 {
					errs = append(errs, fmt.Sprintf("%s: premise %d cannot be restated; define Premise_%s", inv, k+1, inv))
				}
				continue
			}
			name := "premise:" + inv
			if len(ps) > 1 {
				name = fmt.Sprintf("%s#%d", name, k+1)
			}
			ws = append(ws, witness{name: name, expr: expr, kind: "premise"})
		}
	}

	// Declared witnesses.
	for _, name := range m.defOrder {
		if strings.HasPrefix(name, "Reach_") || strings.HasPrefix(name, "Premise_") {
			ws = append(ws, witness{name: name, expr: name, kind: "declared"})
		}
	}

	if len(ws) == 0 {
		errs = append(errs, fmt.Sprintf("module %s yields no witnesses: give honest actors X_state variables with X_S == \"...\" states, or declare Reach_* operators", m.name))
	}
	seen := map[string]bool{}
	for _, w := range ws {
		if seen[w.name] {
			errs = append(errs, "duplicate witness "+w.name)
		}
		seen[w.name] = true
	}
	var unknown []string
	for name := range cfg.outOfScope {
		if !seen[name] {
			unknown = append(unknown, name)
		}
	}
	sort.Strings(unknown)
	for _, name := range unknown {
		errs = append(errs, fmt.Sprintf("out-of-scope directive names %s, which is not a witness of %s", name, m.name))
	}
	if len(errs) > 0 {
		return nil, fmt.Errorf("%s", strings.Join(errs, "\n"))
	}
	return ws, nil
}

// vacuityModule writes the wrapper module and cfg TLC runs. The cfg is
// the model's own, with each witness k added as an invariant that always
// holds but prints a marker the first time a state satisfies the witness
// (a TLC register remembers the hit, per worker, so each reachable
// witness is reported a bounded number of times). TLC checks every
// invariant on every distinct state, so a witness that holds in any
// reachable state is reported, and the model's own invariants are checked
// over the same states in the same run.
func vacuityModule(model string, cfg *tlcConfig, ws []witness) (tla, cfgText string) {
	var b strings.Builder
	b.WriteString("---- MODULE TLCGateVacuity ----\n")
	fmt.Fprintf(&b, "EXTENDS %s, TLC\n\n", model)
	b.WriteString("TLCGate_Hit(k, p) == IF p /\\ TLCGet(k) = 0 THEN TLCSet(k, 1) /\\ PrintT(<<\"tlcgate-reached\", k>>) ELSE TRUE\n")
	fmt.Fprintf(&b, "ASSUME \\A k \\in 1..%d : TLCSet(k, 0)\n\n", len(ws))
	for i, w := range ws {
		fmt.Fprintf(&b, "\\* %s\n", w.name)
		fmt.Fprintf(&b, "TLCGate_W%d == %s\n", i+1, w.expr)
		fmt.Fprintf(&b, "TLCGate_V%d == TLCGate_Hit(%d, TLCGate_W%d)\n\n", i+1, i+1, i+1)
	}
	b.WriteString("====\n")

	var c strings.Builder
	c.WriteString(cfg.without("INVARIANT", "INVARIANTS"))
	c.WriteString("INVARIANTS\n")
	for _, inv := range cfg.invariants() {
		fmt.Fprintf(&c, "  %s\n", inv)
	}
	for i := range ws {
		fmt.Fprintf(&c, "  TLCGate_V%d\n", i+1)
	}
	return b.String(), c.String()
}
