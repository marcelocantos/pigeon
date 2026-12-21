// Copyright 2026 The sqlpipe Authors
// SPDX-License-Identifier: Apache-2.0

package machgen

import (
	"fmt"
	"io"
	"os"
	"os/exec"
	"path/filepath"
	"regexp"
	"sort"
	"strconv"
	"strings"
	"sync"
	"time"
)

// Seeded faults in a description. sqlpipe and pigeon each keep a list of
// hand-picked text substitutions in a shell script, and a model that must
// reject each one. Here the list is worked out from the description: every
// guard dropped and negated, every transition removed, every update and
// send dropped, every move to another state undone. Each faulty variant
// goes through the validator and then TLC, and the report says which
// check refused it. One that nothing refuses is a fault the properties
// would let through, which is a gap in the properties (or a transition
// that does nothing), and the report names it.
//
// Commands are not mutated: the description does not say what a command
// does, so no model can miss one. That is the executor's tests' job.

type mutation struct {
	Machine string
	What    string
	Apply   func()
}

// mutations lists every faulty variant of p, in a fixed order. Applying
// one changes p.
func mutations(p *Protocol) []mutation {
	var out []mutation
	for _, m := range p.machines() {
		m := m
		for i := range m.Transitions {
			i := i
			t := &m.Transitions[i]
			if t.Unreachable || t.auto {
				// No run takes it, so no model can tell a fault in it.
				continue
			}
			if t.auto {
				continue
			}
			if t.Guard != "" {
				out = append(out, mutation{m.Name, fmt.Sprintf("%s: guard dropped (%s)", t.Name, t.Guard), func() { t.Guard = "" }})
				out = append(out, mutation{m.Name, fmt.Sprintf("%s: guard negated (%s)", t.Name, t.Guard), func() { t.Guard = "!(" + t.Guard + ")" }})
			}
			out = append(out, mutation{m.Name, fmt.Sprintf("%s: transition removed", t.Name), func() {
				m.Transitions = append(m.Transitions[:i:i], m.Transitions[i+1:]...)
			}})
			leaf := 0
			eachLeaf(&t.Branch, func(br *Branch) {
				where := t.Name
				if leaf > 0 {
					where = fmt.Sprintf("%s leaf %d", t.Name, leaf+1)
				}
				leaf++
				for _, key := range br.Updates.Keys {
					key := key
					out = append(out, mutation{m.Name, fmt.Sprintf("%s: update of %s dropped", where, key), func() {
						var keys []string
						for _, k := range br.Updates.Keys {
							if k != key {
								keys = append(keys, k)
							}
						}
						br.Updates.Keys = keys
						delete(br.Updates.Values, key)
					}})
				}
				for j := range br.Sends {
					j := j
					out = append(out, mutation{m.Name, fmt.Sprintf("%s: send of %s dropped", where, br.Sends[j].Msg), func() {
						br.Sends = append(br.Sends[:j:j], br.Sends[j+1:]...)
					}})
				}
				if br.To != "same" {
					out = append(out, mutation{m.Name, fmt.Sprintf("%s: stays instead of going to %s", where, br.To), func() { br.To = "same" }})
				}
			})
		}
	}
	return out
}

type tlcResult struct {
	OK     bool
	Why    string // what TLC refused, when not OK
	States string
	Taken  map[int]bool // the transitions a run took, numbered as emitSystem numbers them
}

var (
	reInvariant = regexp.MustCompile(`Invariant (\S+) is violated`)
	reStepProp  = regexp.MustCompile(`step property (\S+) fails`)
	reTaken     = regexp.MustCompile(`<<\s*"machgen taken",\s*(\d+)\s*>>`)
	reStates    = regexp.MustCompile(`(\d+) distinct states found`)
)

// runTLC checks one module in dir with one worker.
func runTLC(jar, dir, module string) tlcResult {
	abs, err := filepath.Abs(jar)
	if err != nil {
		return tlcResult{Why: "TLC failed: " + err.Error()}
	}
	jar = abs
	meta, err := os.MkdirTemp("", "machgen-tlc")
	if err != nil {
		return tlcResult{Why: "TLC failed: " + err.Error()}
	}
	defer os.RemoveAll(meta)
	cmd := exec.Command("java", "-XX:+UseParallelGC", "-XX:ActiveProcessorCount=1", "-cp", jar, "tlc2.TLC",
		"-workers", "1", "-metadir", meta, "-config", module+".cfg", module+".tla")
	cmd.Dir = dir
	out, runErr := cmd.CombinedOutput()
	log := string(out)
	res := tlcResult{Taken: map[int]bool{}}
	for _, hit := range reTaken.FindAllStringSubmatch(log, -1) {
		n, _ := strconv.Atoi(hit[1])
		res.Taken[n] = true
	}
	if s := reStates.FindAllStringSubmatch(log, -1); len(s) > 0 {
		res.States = s[len(s)-1][1]
	}
	switch {
	case runErr == nil && strings.Contains(log, "Model checking completed. No error has been found"):
		res.OK = true
	case strings.Contains(log, "Invariant Within_"):
		res.Why = "it never comes to rest (a counter passes what it settles within)"
	case reInvariant.MatchString(log):
		res.Why = strings.TrimPrefix(reInvariant.FindStringSubmatch(log)[1], "Inv_")
	case reStepProp.MatchString(log):
		res.Why = reStepProp.FindStringSubmatch(log)[1]
	case strings.Contains(log, "Temporal properties were violated"):
		res.Why = "it does not settle"
	case strings.Contains(log, "a message is sent at a version it does not exist at"):
		res.Why = "a message sent at a version it does not exist at"
	default:
		res.Why = fmt.Sprintf("TLC failed: %v: %s", runErr, firstError(log))
	}
	return res
}

func firstError(log string) string {
	for _, line := range strings.Split(log, "\n") {
		if strings.HasPrefix(line, "Error:") || strings.Contains(line, "error") {
			return strings.TrimSpace(line)
		}
	}
	lines := strings.Split(strings.TrimSpace(log), "\n")
	return lines[len(lines)-1]
}

// modelFiles is the TLA+ a protocol generates, keyed by file name.
func modelFiles(p *Protocol) (map[string]string, error) {
	files := map[string]string{}
	for _, m := range p.machines() {
		tla, err := emitTLA(m)
		if err != nil {
			return nil, err
		}
		for path, text := range tla {
			files[filepath.Base(path)] = text
		}
	}
	sys, err := emitSystem(p)
	if err != nil {
		return nil, err
	}
	for path, text := range sys {
		files[path] = text
	}
	return files, nil
}

// checkModels writes p's models to a new directory and runs TLC on each
// machine's any-environment model and on the system model. It returns
// the first check that refuses, or "".
func checkModels(p *Protocol, jar string) (refusedBy string, states map[string]string, err error) {
	if err := p.safeNames(); err != nil {
		return "", nil, err
	}
	files, err := modelFiles(p)
	if err != nil {
		return "", nil, err
	}
	dir, err := os.MkdirTemp("", "machgen-models")
	if err != nil {
		return "", nil, err
	}
	defer os.RemoveAll(dir)
	var modules []string
	for path, text := range files {
		if err := os.WriteFile(filepath.Join(dir, path), []byte(text), 0o644); err != nil {
			return "", nil, err
		}
		if name, ok := strings.CutSuffix(path, ".cfg"); ok {
			modules = append(modules, name)
		}
	}
	// Cheapest first: the machines alone, the patient system, the full system.
	sort.Slice(modules, func(i, j int) bool {
		rank := func(m string) int {
			switch {
			case strings.HasSuffix(m, "Settles"):
				return 1
			case strings.HasSuffix(m, "System"):
				return 2
			}
			return 0
		}
		if rank(modules[i]) != rank(modules[j]) {
			return rank(modules[i]) < rank(modules[j])
		}
		return modules[i] < modules[j]
	})
	states = map[string]string{}
	for _, module := range modules {
		res := runTLC(jar, dir, module)
		states[module] = res.States
		if !res.OK {
			return module + ": " + res.Why, states, nil
		}
		if strings.HasSuffix(module, "System") {
			// Every transition is taken by some run, except those marked
			// unreachable, which none takes.
			var missing, wrong []string
			number := 0
			for _, m := range p.machines() {
				for _, t := range m.Transitions {
					number++
					took := res.Taken[number]
					switch {
					case took && t.Unreachable:
						wrong = append(wrong, m.Name+" "+t.Name)
					case !took && !t.Unreachable && !t.auto:
						missing = append(missing, m.Name+" "+t.Name)
					}
				}
			}
			if len(wrong) > 0 {
				return fmt.Sprintf("%s: marked unreachable, and a run takes it: %s", module, strings.Join(wrong, ", ")), states, nil
			}
			if len(missing) > 0 {
				return fmt.Sprintf("%s: no run of the system takes %s", module, strings.Join(missing, ", ")), states, nil
			}
		}
	}
	return "", states, nil
}

// RunMutants checks the description as written, then every faulty
// variant, and reports which check refused each.
func RunMutants(spec, jar string, jobs int, w io.Writer) error {
	if jar == "" {
		return fmt.Errorf("no tla2tools.jar: pass --jar or set TLA2TOOLS")
	}
	data, err := os.ReadFile(spec)
	if err != nil {
		return err
	}
	start := time.Now()
	p, err := ParseProtocol(spec, data)
	if err != nil {
		return err
	}
	refused, states, err := checkModels(p, jar)
	if err != nil {
		return err
	}
	if refused != "" {
		return fmt.Errorf("the description as written is refused: %s", refused)
	}
	var names []string
	for name := range states {
		names = append(names, name)
	}
	sort.Strings(names)
	for _, name := range names {
		fmt.Fprintf(w, "as written: %s holds over %s states\n", name, states[name])
	}

	count := len(mutations(p))
	results := make([]string, count)
	whats := make([]string, count)
	sem := make(chan struct{}, max(jobs, 1))
	var wg sync.WaitGroup
	for k := 0; k < count; k++ {
		wg.Add(1)
		go func(k int) {
			defer wg.Done()
			sem <- struct{}{}
			defer func() { <-sem }()
			mp, err := ParseProtocol(spec, data)
			if err != nil {
				results[k] = "error: " + err.Error()
				return
			}
			mu := mutations(mp)[k]
			whats[k] = mu.Machine + " " + mu.What
			mu.Apply()
			for _, m := range mp.machines() {
				if err := m.validate(); err != nil {
					results[k] = "validator: " + err.Error()
					return
				}
			}
			if err := mp.validateSystem(); err != nil {
				results[k] = "validator: " + err.Error()
				return
			}
			refused, _, err := checkModels(mp, jar)
			switch {
			case err != nil:
				results[k] = "error: " + err.Error()
			case refused == "":
				results[k] = "SURVIVED"
			default:
				results[k] = refused
			}
		}(k)
	}
	wg.Wait()

	by := map[string]int{}
	var survivors []string
	for k := range results {
		kind := "model"
		switch {
		case results[k] == "SURVIVED":
			kind = "survived"
			survivors = append(survivors, whats[k])
		case strings.HasPrefix(results[k], "validator:"):
			kind = "validator"
		case strings.HasPrefix(results[k], "error:") || strings.Contains(results[k], "TLC failed"):
			kind = "broken"
		}
		by[kind]++
		fmt.Fprintf(w, "%-9s %s\n          -> %s\n", kind, whats[k], results[k])
	}
	fmt.Fprintf(w, "\n%d seeded faults in %s: %d refused by the validator, %d by a model, %d survived, %d could not be checked (%.0fs)\n",
		count, baseName(spec), by["validator"], by["model"], by["survived"], by["broken"], time.Since(start).Seconds())
	for _, s := range survivors {
		fmt.Fprintf(w, "  survived: %s\n", s)
	}
	if by["broken"] > 0 {
		return fmt.Errorf("%d variants could not be checked", by["broken"])
	}
	return checkSurvivors(strings.TrimSuffix(spec, filepath.Ext(spec))+".survivors", survivors)
}

func checkSurvivors(path string, got []string) error {
	data, err := os.ReadFile(path)
	if err != nil && !os.IsNotExist(err) {
		return err
	}
	var accepted []string
	for _, line := range strings.Split(string(data), "\n") {
		if line != "" && !strings.HasPrefix(line, "#") {
			accepted = append(accepted, line)
		}
	}
	if strings.Join(got, "\n") != strings.Join(accepted, "\n") {
		return fmt.Errorf("survivors differ from %s: review the changed faults before updating the baseline", path)
	}
	return nil
}

// RunModels checks the description's models as written: each machine
// against any environment, the system, what it settles to, and that every
// transition is accounted for. It is what the mutants are measured against.
func RunModels(spec, jar string, w io.Writer) error {
	if jar == "" {
		return fmt.Errorf("no tla2tools.jar: pass --jar or set TLA2TOOLS")
	}
	p, err := LoadProtocol(spec)
	if err != nil {
		return err
	}
	refused, states, err := checkModels(p, jar)
	if err != nil {
		return err
	}
	names := make([]string, 0, len(states))
	for name := range states {
		names = append(names, name)
	}
	sort.Strings(names)
	for _, name := range names {
		if refused == "" || !strings.HasPrefix(refused, name+":") {
			fmt.Fprintf(w, "%s holds over %s states\n", name, states[name])
		}
	}
	if refused != "" {
		return fmt.Errorf("%s", refused)
	}
	return nil
}
