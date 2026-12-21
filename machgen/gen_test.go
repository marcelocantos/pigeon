// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package machgen

import (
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
