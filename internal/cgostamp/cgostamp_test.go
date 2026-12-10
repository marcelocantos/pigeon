// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package cgostamp

import (
	"os"
	"path/filepath"
	"strings"
	"testing"
)

const repoRoot = "../.."

// The stamps in the tree match the C sources in the tree. This is the
// standing check: it fails when c/src, c/include or dist/ changed and
// `make amalgamate` was not run, which is when Go's cache would serve
// the old core to cwire and the C SDK tests.
func TestStampsAreCurrent(t *testing.T) {
	stale, err := Stale(repoRoot)
	if err != nil {
		t.Fatal(err)
	}
	if len(stale) > 0 {
		t.Fatalf("stale or missing C-source stamps %v: run `make amalgamate`", stale)
	}
}

// The packages known to compile the core are found by the derivation,
// so the derivation cannot quietly return nothing.
func TestDirsFindsTheCgoPackages(t *testing.T) {
	dirs, err := Dirs(repoRoot)
	if err != nil {
		t.Fatal(err)
	}
	got := strings.Join(dirs, " ")
	for _, want := range []string{"cwire", "c/test/csdke2e"} {
		found := false
		for _, d := range dirs {
			found = found || d == want
		}
		if !found {
			t.Errorf("Dirs = [%s], missing %s", got, want)
		}
	}
}

// Every stamped package's directory is one Go really hashes: it holds
// the stamp as a header beside Go files, and nothing else decides
// whether the cache sees it.
func TestStampSitsBesideThePackageSources(t *testing.T) {
	dirs, err := Dirs(repoRoot)
	if err != nil {
		t.Fatal(err)
	}
	for _, d := range dirs {
		if _, err := os.Stat(filepath.Join(repoRoot, filepath.FromSlash(d), StampFile)); err != nil {
			t.Errorf("%s: %v", d, err)
		}
	}
}

// The hash moves when a hashed source changes by one byte, when a file
// is added, and when bytes move between two files.
func TestHashSeesEveryChange(t *testing.T) {
	root := t.TempDir()
	write := func(rel, content string) {
		t.Helper()
		p := filepath.Join(root, filepath.FromSlash(rel))
		if err := os.MkdirAll(filepath.Dir(p), 0o755); err != nil {
			t.Fatal(err)
		}
		if err := os.WriteFile(p, []byte(content), 0o644); err != nil {
			t.Fatal(err)
		}
	}
	hash := func() string {
		t.Helper()
		h, err := Hash(root)
		if err != nil {
			t.Fatal(err)
		}
		return h
	}
	write("dist/pigeon.c", "int a;\n")
	write("dist/pigeon.h", "int b;\n")
	write("c/src/x.c", "int c;\n")
	write("c/include/pigeon/y.h", "int d;\n")
	write("c/vendor/pins.txt", "libsodium abc\n")
	base := hash()

	write("c/src/x.c", "int C;\n")
	edited := hash()
	if edited == base {
		t.Error("a one-byte edit in c/src did not move the hash")
	}
	write("c/src/x.c", "int c;\n")
	if hash() != base {
		t.Error("restoring the file did not restore the hash")
	}

	write("c/include/pigeon/new.h", "")
	if hash() == base {
		t.Error("a new empty header did not move the hash")
	}
	if err := os.Remove(filepath.Join(root, "c/include/pigeon/new.h")); err != nil {
		t.Fatal(err)
	}

	write("c/vendor/pins.txt", "libsodium abd\n")
	if hash() == base {
		t.Error("a changed vendor pin did not move the hash")
	}
	write("c/vendor/pins.txt", "libsodium abc\n")

	// Bytes moved from the end of one file to the start of the next.
	write("dist/pigeon.c", "int a;\nint")
	write("dist/pigeon.h", " b;\n")
	if hash() == base {
		t.Error("moving bytes between two files did not move the hash")
	}

	// A file that is not C is not hashed.
	write("dist/pigeon.c", "int a;\n")
	write("dist/pigeon.h", "int b;\n")
	write("c/src/notes.txt", "x")
	if hash() != base {
		t.Error("a non-C file moved the hash")
	}
}
