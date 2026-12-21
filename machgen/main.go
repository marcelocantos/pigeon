// Copyright 2026 The sqlpipe Authors
// SPDX-License-Identifier: Apache-2.0

// machgen generates sqlpipe's session state machines from their
// definitions in machines/*.yaml: the C++ step functions that ship in
// dist/sqlpipe.cpp, and (see tla.go) the TLA+ models in formal/.
//
// The definitions are the source. From tools/machgen:
//
//	GOWORK=off go run . --root ../..          # rewrite generated outputs
//	GOWORK=off go run . --root ../.. --check  # fail if any is out of date
//
// The method follows pigeon's protogen
// (https://github.com/marcelocantos/pigeon, docs/formal-state-machines.md):
// a pure machine that emits commands, one definition for the code and the
// model, and a model checker in the gate.
package machgen

import (
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"regexp"
	"sort"
	"strings"
)

var _ = filepath.Glob

const (
	cppPath  = "dist/sqlpipe.cpp"
	cppBegin = "// ── GENERATED SESSION MACHINES: begin (tools/machgen from machines/*.yaml; do not edit) ──"
	cppEnd   = "// ── GENERATED SESSION MACHINES: end ──"
)

// RunSqlpipe generates sqlpipe's outputs from machines/*.yaml in the
// current directory (sqlpipe's root), exactly as tools/machgen did: the
// generated region of dist/sqlpipe.cpp and the models in formal/. With
// check it writes nothing and fails if any output is out of date.
func RunSqlpipe(check bool) error { return run(check) }

func run(check bool) error {
	paths, err := filepath.Glob("machines/*.yaml")
	if err != nil {
		return err
	}
	if len(paths) == 0 {
		return fmt.Errorf("no machines/*.yaml found; run from the repository root")
	}
	sort.Strings(paths)

	header, err := os.ReadFile("dist/sqlpipe.h")
	if err != nil {
		return err
	}
	var machines []*Machine
	for _, path := range paths {
		m, err := loadMachine(path)
		if err != nil {
			return err
		}
		if !identifier.MatchString(m.Name) {
			return fmt.Errorf("%s: invalid machine name %q", path, m.Name)
		}
		for _, key := range m.Constants.Keys {
			c := m.Constants.Values[key]
			if !isIdent(c.Cpp) {
				continue
			}
			// sqlpipe declares its public protocol constants as decimal constexprs.
			pattern := regexp.MustCompile(`(?m)^inline\s+constexpr\s+std::uint32_t\s+` + regexp.QuoteMeta(c.Cpp) + `\s*=\s*([0-9]+)\s*;`)
			match := pattern.FindSubmatch(header)
			if len(match) != 2 || string(match[1]) != c.Value() {
				return fmt.Errorf("%s: constant %s must match %s in dist/sqlpipe.h", path, key, c.Cpp)
			}
		}
		machines = append(machines, m)
	}

	var cpp strings.Builder
	cpp.WriteString(cppBegin + "\n\nnamespace sqlpipe::machine {\n\n")
	for _, m := range machines {
		text, err := emitCpp(m)
		if err != nil {
			return fmt.Errorf("%s: %w", m.Name, err)
		}
		cpp.WriteString(text + "\n")
	}
	cpp.WriteString("} // namespace sqlpipe::machine\n\n" + cppEnd)

	outputs := map[string]string{}
	source, err := os.ReadFile(cppPath)
	if err != nil {
		return err
	}
	spliced, err := splice(string(source), cpp.String())
	if err != nil {
		return fmt.Errorf("%s: %w", cppPath, err)
	}
	outputs[cppPath] = spliced

	for _, m := range machines {
		files, err := emitTLA(m)
		if err != nil {
			return fmt.Errorf("%s: %w", m.Name, err)
		}
		for path, text := range files {
			outputs[path] = text
		}
	}

	outputs["formal/StepTrace.tla"] = emitStepTrace(machines)

	root, err := os.OpenRoot(".")
	if err != nil {
		return err
	}
	defer root.Close()
	var stale []string
	for path, want := range outputs {
		have, err := readOutput(root, path)
		if err != nil && !errors.Is(err, os.ErrNotExist) {
			return err
		}
		if err == nil && string(have) == want {
			continue
		}
		if check {
			stale = append(stale, path)
			continue
		}
		if err := replaceFile(root, path, want); err != nil {
			return err
		}
		fmt.Println("machgen: wrote", path)
	}
	if len(stale) > 0 {
		sort.Strings(stale)
		return fmt.Errorf("out of date: %s (run `cd tools/machgen && GOWORK=off go run . --root ../..`)", strings.Join(stale, ", "))
	}
	return nil
}

// splice replaces the text between the generated-section markers.
func splice(source, generated string) (string, error) {
	begin := strings.Index(source, cppBegin)
	end := strings.Index(source, cppEnd)
	if begin < 0 || end < begin {
		return "", fmt.Errorf("generated-section markers not found")
	}
	return source[:begin] + generated + source[end+len(cppEnd):], nil
}
