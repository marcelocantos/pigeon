// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package machgen

import (
	"maps"
	"os"
	"path/filepath"
	"testing"
)

func TestOwnership(t *testing.T) {
	d := t.TempDir()
	sentinel := filepath.Join(d, "mine")
	if err := os.WriteFile(sentinel, []byte("mine"), 0600); err != nil {
		t.Fatal(err)
	}
	gen := func(path string) error { return WriteOrCheck(d, map[string]string{path: "generated"}, false) }
	if err := gen("old"); err != nil {
		t.Fatal(err)
	}
	if err := gen("new"); err != nil {
		t.Fatal(err)
	}
	if _, err := os.Stat(filepath.Join(d, "old")); !os.IsNotExist(err) {
		t.Fatal(err)
	}
	if err := os.Symlink(t.TempDir(), filepath.Join(d, "link")); err != nil {
		t.Fatal(err)
	}
	for _, bad := range []string{"../escape", "/absolute", "link/escape", "mine"} {
		if gen(bad) == nil {
			t.Errorf("accepted %s", bad)
		}
	}
	if data, err := os.ReadFile(sentinel); err != nil || string(data) != "mine" {
		t.Fatal(string(data), err)
	}
	if WriteOrCheck("", nil, false) == nil {
		t.Error("missing --out")
	}
}

func TestConcurrentFaults(t *testing.T) {
	p, err := LoadProtocol("examples/rounds.yaml")
	if err != nil {
		t.Fatal(err)
	}
	normal, err := Generate(p, Options{})
	if err != nil {
		t.Fatal(err)
	}
	for _, fault := range []string{"cpp-le", "tla-ge", "go-drop-update", "cpp-wire-endian", "go-wire-since", ""} {
		expected, err := Generate(p, Options{Fault: fault})
		if err != nil {
			t.Fatal(err)
		}
		if fault != "" && maps.Equal(normal, expected) {
			t.Fatalf("fault %s had no effect", fault)
		}
		t.Run(fault, func(t *testing.T) {
			t.Parallel()
			got, err := Generate(p, Options{Fault: fault})
			if err != nil {
				t.Fatal(err)
			}
			if !maps.Equal(got, expected) {
				t.Fatalf("fault %q leaked across calls", fault)
			}
		})
	}
}
