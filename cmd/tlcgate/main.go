// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// tlcgate model-checks TLA+ models with TLC and refuses a pass that is
// vacuous (🎯T97.1).
//
// A TLC run that reports no invariant violated proves nothing if the
// behaviour the invariants talk about never happens. Pigeon's first
// pairing model (681c231, March 2026) passed seven invariants over
// 420,488 states while its server never left Idle. So for each model
// tlcgate runs TLC twice:
//
//  1. the model with its own cfg, which must complete with no error;
//  2. a witness run over the same state space: every witness (see
//     deriveWitnesses) becomes an always-true invariant that prints a
//     marker when a state first satisfies it, and every witness must be
//     reported reached.
//
// A witness that is not reached fails the gate unless the model's cfg
// declares it out of scope with a reason:
//
//	\* tlcgate: out-of-scope <witness> <reason>
//
// and a declared-out-of-scope witness that is reached fails it too, so
// the declarations stay exact.
//
// Usage:
//
//	tlcgate [-jar formal/tla2tools.jar] [-expect-vacuous] Model.tla...
//
// Each Model.tla is checked with the Model.cfg beside it. With
// -expect-vacuous the gate must reject every model for an unreached
// witness while TLC itself passes it; this is how the March model is
// kept as a regression fixture (formal/testdata/march2026).
package main

import (
	"flag"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"regexp"
	"strconv"
	"strings"
	"time"
)

type checkArgs struct {
	jar     string
	model   string // path to Model.tla
	workers string // TLC -workers for both runs

}

type result struct {
	model       string
	states      string // distinct states of the model run
	elapsed     time.Duration
	witnesses   []witness
	reached     map[string]bool
	unreached   []string // not reached and not declared out of scope
	outOfScope  []string // not reached and declared out of scope
	staleScopes []string // declared out of scope but reached
}

var (
	reachedRe  = regexp.MustCompile(`<<"tlcgate-reached", (\d+)>>`)
	distinctRe = regexp.MustCompile(`([\d,]+) distinct states found, 0 states left on queue`)
)

func check(a checkArgs) (*result, error) {
	model, err := filepath.Abs(a.model)
	if err != nil {
		return nil, err
	}
	dir := filepath.Dir(model)
	base := strings.TrimSuffix(filepath.Base(model), ".tla")
	src, err := os.ReadFile(model)
	if err != nil {
		return nil, err
	}
	cfgPath := filepath.Join(dir, base+".cfg")
	cfgSrc, err := os.ReadFile(cfgPath)
	if err != nil {
		return nil, err
	}
	m, err := parseModule(string(src))
	if err != nil {
		return nil, fmt.Errorf("%s: %w", model, err)
	}
	if m.name != base {
		return nil, fmt.Errorf("%s: module is named %s", model, m.name)
	}
	cfg, err := parseConfig(string(cfgSrc))
	if err != nil {
		return nil, fmt.Errorf("%s: %w", cfgPath, err)
	}
	ws, err := deriveWitnesses(m, cfg)
	if err != nil {
		return nil, fmt.Errorf("%s:\n%w", base, err)
	}

	tmp, err := os.MkdirTemp("", "tlcgate-"+base+"-")
	if err != nil {
		return nil, err
	}
	defer os.RemoveAll(tmp)
	jar, err := filepath.Abs(a.jar)
	if err != nil {
		return nil, err
	}

	// 1. The model as configured.
	start := time.Now()
	out, _ := runTLC(dir, jar, "", "-workers", a.workers, "-metadir", filepath.Join(tmp, "model"), "-config", cfgPath, model)
	r := &result{model: base, elapsed: time.Since(start), witnesses: ws, reached: map[string]bool{}}
	if !strings.Contains(out, "Model checking completed. No error has been found.") || strings.Contains(out, "\nError:") {
		return r, fmt.Errorf("TLC did not pass %s:\n%s", base, out)
	}
	if mm := distinctRe.FindStringSubmatch(out); mm != nil {
		r.states = mm[1]
	}

	// 2. The witness run.
	vtla, vcfg := vacuityModule(base, cfg, ws)
	if err := os.WriteFile(filepath.Join(tmp, "TLCGateVacuity.tla"), []byte(vtla), 0o644); err != nil {
		return nil, err
	}
	if err := os.WriteFile(filepath.Join(tmp, "TLCGateVacuity.cfg"), []byte(vcfg), 0o644); err != nil {
		return nil, err
	}
	out, _ = runTLC(tmp, jar, dir, "-workers", a.workers, "-metadir", filepath.Join(tmp, "witness"),
		"-config", "TLCGateVacuity.cfg", "TLCGateVacuity.tla")
	if !strings.Contains(out, "Model checking completed. No error has been found.") || strings.Contains(out, "\nError:") ||
		!distinctRe.MatchString(out) {
		return r, fmt.Errorf("witness run of %s failed:\n%s\n--- wrapper module ---\n%s", base, out, vtla)
	}
	for _, mm := range reachedRe.FindAllStringSubmatch(out, -1) {
		k, _ := strconv.Atoi(mm[1])
		if k >= 1 && k <= len(ws) {
			r.reached[ws[k-1].name] = true
		}
	}
	for _, w := range ws {
		_, scoped := cfg.outOfScope[w.name]
		switch {
		case r.reached[w.name] && scoped:
			r.staleScopes = append(r.staleScopes, w.name)
		case !r.reached[w.name] && scoped:
			r.outOfScope = append(r.outOfScope, w.name+" ("+cfg.outOfScope[w.name]+")")
		case !r.reached[w.name]:
			r.unreached = append(r.unreached, w.name+"  ["+w.kind+": "+oneLine(w.expr)+"]")
		}
	}
	return r, nil
}

func oneLine(s string) string { return strings.Join(strings.Fields(s), " ") }

// runTLC runs TLC in dir and returns its combined output. libDir, when
// set, is added to TLC's module search path.
func runTLC(dir, jar, libDir string, args ...string) (string, error) {
	jargs := []string{"-XX:+UseParallelGC"}
	if libDir != "" {
		jargs = append(jargs, "-DTLA-Library="+libDir)
	}
	jargs = append(jargs, "-cp", jar, "tlc2.TLC")
	cmd := exec.Command("java", append(jargs, args...)...)
	cmd.Dir = dir
	out, err := cmd.CombinedOutput()
	return string(out), err
}

func main() {
	jar := flag.String("jar", "formal/tla2tools.jar", "path to tla2tools.jar")
	expectVacuous := flag.Bool("expect-vacuous", false, "require each model to be rejected for an unreached witness although TLC passes it")
	workers := flag.String("workers", "auto", "TLC -workers for the model run")
	flag.Parse()
	if flag.NArg() == 0 {
		fmt.Fprintln(os.Stderr, "usage: tlcgate [-jar tla2tools.jar] [-expect-vacuous] Model.tla...")
		os.Exit(2)
	}
	failed := false
	for _, model := range flag.Args() {
		r, err := check(checkArgs{jar: *jar, model: model, workers: *workers})
		if err != nil {
			fmt.Fprintf(os.Stderr, "tlcgate: %v\n", err)
			failed = true
			continue
		}
		report(r)
		bad := len(r.unreached) > 0 || len(r.staleScopes) > 0
		switch {
		case *expectVacuous && len(r.unreached) > 0:
			fmt.Printf("tlcgate: %s: rejected as vacuous, as it must be: TLC passed it, but %d of %d witnesses are unreachable\n",
				r.model, len(r.unreached), len(r.witnesses))
		case *expectVacuous:
			fmt.Fprintf(os.Stderr, "tlcgate: %s: expected the gate to reject this model as vacuous, but every witness was reached\n", r.model)
			failed = true
		case bad:
			fmt.Fprintf(os.Stderr, "tlcgate: %s: FAILED: %d witnesses unreachable, %d out-of-scope directives stale\n", r.model, len(r.unreached), len(r.staleScopes))
			failed = true
		default:
			fmt.Printf("tlcgate: %s: passed, not vacuous\n", r.model)
		}
	}
	if failed {
		os.Exit(1)
	}
}

func report(r *result) {
	fmt.Printf("tlcgate: %s: TLC passed (%s distinct states, %s); witnesses reached %d of %d\n",
		r.model, r.states, r.elapsed.Round(time.Second), len(r.reached), len(r.witnesses))
	for _, w := range r.unreached {
		fmt.Printf("    unreachable: %s\n", w)
	}
	for _, w := range r.outOfScope {
		fmt.Printf("    out of scope: %s\n", w)
	}
	for _, w := range r.staleScopes {
		fmt.Printf("    reachable but declared out of scope (remove the directive): %s\n", w)
	}
}
