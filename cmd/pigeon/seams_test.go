// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package main

import (
	"go/ast"
	"go/parser"
	"go/token"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"testing"
)

// 🎯T97.4: the tamper seam is absent from the shipped relay. Two
// checks: no untagged, non-test source assigns the hub's bridge tap (so
// it stays nil), and the relay binary built without the tamper tag
// carries no tamper symbol and rejects the tamper flag, while the same
// build with the tag has both (so the check can fail).

func TestNoUntaggedCodeSetsTheBridgeTap(t *testing.T) {
	root := filepath.Join("..", "..")
	files, err := filepath.Glob(filepath.Join(root, "*.go"))
	if err != nil {
		t.Fatal(err)
	}
	fset := token.NewFileSet()
	for _, f := range files {
		if strings.HasSuffix(f, "_test.go") {
			continue
		}
		af, err := parser.ParseFile(fset, f, nil, parser.ParseComments)
		if err != nil {
			t.Fatal(err)
		}
		tagged := false
		for _, cg := range af.Comments {
			for _, c := range cg.List {
				if strings.HasPrefix(c.Text, "//go:build") && strings.Contains(c.Text, "pigeon_tamper") && !strings.Contains(c.Text, "!pigeon_tamper") {
					tagged = true
				}
			}
		}
		ast.Inspect(af, func(n ast.Node) bool {
			as, ok := n.(*ast.AssignStmt)
			if !ok {
				return true
			}
			for _, lhs := range as.Lhs {
				if sel, ok := lhs.(*ast.SelectorExpr); ok && sel.Sel.Name == "tap" && !tagged {
					t.Errorf("%s: assigns .tap outside a pigeon_tamper file", fset.Position(as.Pos()))
				}
			}
			return true
		})
	}
}

func TestShippedRelayHasNoTamperSeam(t *testing.T) {
	if _, err := exec.LookPath("go"); err != nil {
		t.Skip("no go tool")
	}
	dir := t.TempDir()
	build := func(name string, tags ...string) string {
		out := filepath.Join(dir, name)
		args := []string{"build", "-o", out}
		if len(tags) > 0 {
			args = append(args, "-tags", strings.Join(tags, ","))
		}
		args = append(args, ".")
		if b, err := exec.Command("go", args...).CombinedOutput(); err != nil {
			t.Fatalf("go %v: %v\n%s", args, err, b)
		}
		return out
	}
	symbols := func(bin string) string {
		b, err := exec.Command("go", "tool", "nm", bin).CombinedOutput()
		if err != nil {
			t.Fatalf("go tool nm: %v\n%s", err, b)
		}
		return strings.ToLower(string(b))
	}
	shipped := build("pigeon")
	tamper := build("pigeon-tamper", "pigeon_tamper")

	if n := strings.Count(symbols(shipped), "tamper"); n != 0 {
		t.Errorf("the shipped relay has %d symbols mentioning tamper", n)
	}
	if n := strings.Count(symbols(tamper), "tamper"); n == 0 {
		t.Errorf("the tamper build has no tamper symbols: the check above proves nothing")
	}
	out, err := exec.Command(shipped, "-tamper-control", "127.0.0.1:0").CombinedOutput()
	if err == nil || !strings.Contains(string(out), "flag provided but not defined: -tamper-control") {
		t.Errorf("the shipped relay accepts -tamper-control: %v\n%s", err, out)
	}
	if _, err := os.Stat(shipped); err != nil {
		t.Fatal(err)
	}
}
