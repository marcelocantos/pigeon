// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"os"
	"path/filepath"
	"strings"
	"testing"
)

// ENT-010 (🎯T60.10): hygiene posture is declared and SDLC scanners are wired.
// Historical audit evidence is docs/audits/entropy-audit-2026-08-22.md — these
// tests fail closed if that gap reproduces on the shipped tree.

func hygieneRepoRoot(t *testing.T) string {
	t.Helper()
	dir, err := os.Getwd()
	if err != nil {
		t.Fatal(err)
	}
	for {
		if _, err := os.Stat(filepath.Join(dir, "go.mod")); err == nil {
			if _, err := os.Stat(filepath.Join(dir, ".github", "workflows", "ci.yml")); err == nil {
				return dir
			}
		}
		parent := filepath.Dir(dir)
		if parent == dir {
			t.Fatal("repo root not found")
		}
		dir = parent
	}
}

func TestENT010HygieneYAMLDeclared(t *testing.T) {
	root := hygieneRepoRoot(t)
	if _, err := os.Stat(filepath.Join(root, "hygiene.yaml")); err != nil {
		t.Fatalf("hygiene.yaml missing (ENT-010 evidence): %v", err)
	}
}

func TestENT010HygieneCheckScriptPresent(t *testing.T) {
	root := hygieneRepoRoot(t)
	script := filepath.Join(root, "hygiene_check.py")
	st, err := os.Stat(script)
	if err != nil {
		t.Fatalf("hygiene_check.py missing (ENT-010 verification path): %v", err)
	}
	if st.Mode()&0111 == 0 {
		t.Fatal("hygiene_check.py must be executable")
	}
}

func TestENT010DependabotConfigured(t *testing.T) {
	root := hygieneRepoRoot(t)
	path := filepath.Join(root, ".github", "dependabot.yml")
	b, err := os.ReadFile(path)
	if err != nil {
		t.Fatalf(".github/dependabot.yml missing (ENT-010: manual dependency refresh): %v", err)
	}
	body := string(b)
	for _, needle := range []string{"package-ecosystem: gomod", "package-ecosystem: npm"} {
		if !strings.Contains(body, needle) {
			t.Fatalf("dependabot.yml missing %q", needle)
		}
	}
}

func TestENT010SDLCScannersInCI(t *testing.T) {
	root := hygieneRepoRoot(t)
	b, err := os.ReadFile(filepath.Join(root, ".github", "workflows", "ci.yml"))
	if err != nil {
		t.Fatal(err)
	}
	ci := string(b)
	if !strings.Contains(ci, "govulncheck") {
		t.Fatal("ci.yml must run govulncheck (ENT-010: vuln scan standing gate)")
	}
	if !strings.Contains(ci, "hygiene_check.py") {
		t.Fatal("ci.yml must validate hygiene.yaml floors via hygiene_check.py")
	}
}

func TestMakefileHygieneTarget(t *testing.T) {
	root := hygieneRepoRoot(t)
	b, err := os.ReadFile(filepath.Join(root, "Makefile"))
	if err != nil {
		t.Fatal(err)
	}
	if !strings.Contains(string(b), "hygiene:") || !strings.Contains(string(b), "hygiene_check.py") {
		t.Fatal("Makefile must expose a hygiene target that runs hygiene_check.py")
	}
}
