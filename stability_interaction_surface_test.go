// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"os"
	"path/filepath"
	"regexp"
	"strconv"
	"strings"
	"testing"
)

// ENT-005 / 🎯T60.5: stale interaction-surface strings must not appear as
// current API in CLAUDE.md or STABILITY.md unless under a "removed in v0.xx"
// heading.
var (
	removedInVersionHeading = regexp.MustCompile(`(?i)removed in v0\.`)
	markdownHeading         = regexp.MustCompile(`^(#{1,6})\s+(.*)$`)
	staleSurfacePatterns    = []struct {
		label string
		re    *regexp.Regexp
	}{
		{"WithToken", regexp.MustCompile(`WithToken`)},
		{"conn.go", regexp.MustCompile(`conn\.go`)},
		{"GET /register", regexp.MustCompile(`GET /register`)},
	}
)

func interactionSurfaceDocPaths(t *testing.T) []string {
	t.Helper()
	root := repoRoot(t)
	return []string{
		filepath.Join(root, "CLAUDE.md"),
		filepath.Join(root, "STABILITY.md"),
	}
}

func scanDocForbiddenOutsideRemoved(path, content string) []string {
	lines := strings.Split(content, "\n")
	var headings []string
	var violations []string

	flushHeading := func(level int, title string) {
		if level < 1 || level > 6 {
			return
		}
		if level-1 < len(headings) {
			headings = headings[:level-1]
		}
		headings = append(headings, title)
	}

	underRemoved := func() bool {
		for _, h := range headings {
			if removedInVersionHeading.MatchString(h) {
				return true
			}
		}
		return false
	}

	for i, line := range lines {
		if m := markdownHeading.FindStringSubmatch(line); len(m) == 3 {
			flushHeading(len(m[1]), strings.TrimSpace(m[2]))
			continue
		}
		if underRemoved() {
			continue
		}
		for _, p := range staleSurfacePatterns {
			if p.re.MatchString(line) {
				violations = append(violations, filepath.Base(path)+":"+strconv.Itoa(i+1)+": "+p.label)
			}
		}
	}
	return violations
}

func TestInteractionSurfaceDocsNoStaleCurrentAPI(t *testing.T) {
	for _, path := range interactionSurfaceDocPaths(t) {
		b, err := os.ReadFile(path)
		if err != nil {
			t.Fatalf("read %s: %v", path, err)
		}
		if v := scanDocForbiddenOutsideRemoved(path, string(b)); len(v) > 0 {
			t.Fatalf("stale interaction-surface docs:\n  %s", strings.Join(v, "\n  "))
		}
	}
}

func TestInteractionSurfaceDocsStaleAPIFailsClosed(t *testing.T) {
	path := filepath.Join(repoRoot(t), "CLAUDE.md")
	b, err := os.ReadFile(path)
	if err != nil {
		t.Fatalf("read %s: %v", path, err)
	}
	mutated := strings.Replace(string(b), "## Build, Test & Run", "WithToken\n\n## Build, Test & Run", 1)
	if v := scanDocForbiddenOutsideRemoved(path, mutated); len(v) == 0 {
		t.Fatal("expected violation outside removed heading after mutation")
	}
	onlyRemoved := "## Removed in v0.99\n\n`conn.go` and WithToken and GET /register were deleted.\n"
	if v := scanDocForbiddenOutsideRemoved(path, onlyRemoved); len(v) != 0 {
		t.Fatalf("expected no violation under removed heading, got: %v", v)
	}
}
