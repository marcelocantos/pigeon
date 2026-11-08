// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"bufio"
	"os"
	"path/filepath"
	"regexp"
	"strings"
	"testing"
)

// ENT-008 / 🎯T60.8: stale dual-API commentary and undisguised legacy clients.

var (
	sessionChannelLiveAPI = regexp.MustCompile(`Session\.channel`)
	pigeonConnClass       = regexp.MustCompile(`(?i)(final\s+)?class\s+PigeonConn`)
	deprecatedMarker      = regexp.MustCompile(`(?i)@Deprecated|@available\(\*,\s*deprecated`)
)

var ent008SkipPathPart = []string{
	filepath.Join("docs", "audits"),
	filepath.Join("docs", "audit"),
	"dual_api_entropy_test.go",
}

func ent008ShouldScan(path string) bool {
	for _, skip := range ent008SkipPathPart {
		if strings.Contains(path, skip) {
			return false
		}
	}
	ext := filepath.Ext(path)
	switch ext {
	case ".go", ".swift", ".kt", ".ts", ".tsx":
		return true
	default:
		return false
	}
}

func walkENT008Files(root string) ([]string, error) {
	var out []string
	for _, rel := range []string{".", "Sources", filepath.Join("android", "pigeon", "src", "main"), filepath.Join("web", "src")} {
		base := filepath.Join(root, rel)
		err := filepath.Walk(base, func(path string, info os.FileInfo, err error) error {
			if err != nil {
				return err
			}
			if info.IsDir() {
				name := info.Name()
				if name == "vendor" || name == "testdata" || name == ".git" {
					return filepath.SkipDir
				}
				return nil
			}
			if !ent008ShouldScan(path) {
				return nil
			}
			out = append(out, path)
			return nil
		})
		if err != nil && !os.IsNotExist(err) {
			return nil, err
		}
	}
	return out, nil
}

func commentLinesGo(content string) []string {
	var lines []string
	sc := bufio.NewScanner(strings.NewReader(content))
	for sc.Scan() {
		line := strings.TrimSpace(sc.Text())
		if strings.HasPrefix(line, "//") {
			lines = append(lines, line)
		}
	}
	return lines
}

func commentLinesCStyle(content string) []string {
	var lines []string
	sc := bufio.NewScanner(strings.NewReader(content))
	for sc.Scan() {
		line := strings.TrimSpace(sc.Text())
		if strings.HasPrefix(line, "//") || strings.HasPrefix(line, "///") || strings.HasPrefix(line, "*") {
			lines = append(lines, line)
		}
	}
	return lines
}

// TestENT008NoLiveSessionChannelComment fails if any shipped comment still
// describes Session.channel as the production AEAD field (pre-🎯T53 layout).
func TestENT008NoLiveSessionChannelComment(t *testing.T) {
	root := repoRoot(t)
	files, err := walkENT008Files(root)
	if err != nil {
		t.Fatalf("walk: %v", err)
	}
	var violations []string
	for _, path := range files {
		b, err := os.ReadFile(path)
		if err != nil {
			t.Fatalf("read %s: %v", path, err)
		}
		content := string(b)
		var comments []string
		switch filepath.Ext(path) {
		case ".go":
			comments = commentLinesGo(content)
		default:
			comments = commentLinesCStyle(content)
		}
		for _, c := range comments {
			if sessionChannelLiveAPI.MatchString(c) {
				violations = append(violations, path+": "+c)
			}
		}
	}
	if len(violations) > 0 {
		t.Fatalf("Session.channel in live-source comments (use streamChans/dgChannel):\n  %s",
			strings.Join(violations, "\n  "))
	}
}

// TestENT008PigeonConnExplicitlyDeprecated requires every PigeonConn type
// definition in shipped Swift/Kotlin to carry an explicit deprecation attribute.
func TestENT008PigeonConnExplicitlyDeprecated(t *testing.T) {
	root := repoRoot(t)
	var typeDefs []struct {
		path    string
		content string
	}
	for _, dir := range []string{
		filepath.Join(root, "Sources"),
		filepath.Join(root, "android", "pigeon", "src", "main"),
	} {
		err := filepath.Walk(dir, func(path string, info os.FileInfo, err error) error {
			if err != nil || info.IsDir() {
				return err
			}
			ext := filepath.Ext(path)
			if ext != ".swift" && ext != ".kt" {
				return nil
			}
			b, err := os.ReadFile(path)
			if err != nil {
				return err
			}
			s := string(b)
			if pigeonConnClass.MatchString(s) {
				typeDefs = append(typeDefs, struct {
					path    string
					content string
				}{path, s})
			}
			return nil
		})
		if err != nil {
			t.Fatalf("walk %s: %v", dir, err)
		}
	}
	if len(typeDefs) == 0 {
		t.Fatal("expected at least one PigeonConn type definition in Sources/ or android main")
	}
	for _, td := range typeDefs {
		if !deprecatedMarker.MatchString(td.content) {
			t.Fatalf("%s defines PigeonConn without @Deprecated / @available(*, deprecated)", td.path)
		}
	}
}

// TestENT008RelayE2EUsesPigeonSession is the audit ratchet: cross-language
// relay E2E must exercise PigeonSession, not legacy PigeonConn.
func TestENT008RelayE2EUsesPigeonSession(t *testing.T) {
	path := filepath.Join(repoRoot(t), "Tests", "PigeonRelayE2ETests", "RelayE2ETests.swift")
	b, err := os.ReadFile(path)
	if err != nil {
		t.Fatalf("read %s: %v", path, err)
	}
	content := string(b)
	if !strings.Contains(content, "PigeonSession") {
		t.Fatalf("%s: cross-language relay E2E must use PigeonSession", path)
	}
	if strings.Contains(content, "PigeonConn") {
		t.Fatalf("%s: must not reference legacy PigeonConn (use PigeonSession path)", path)
	}
}

func TestENT008NoLiveSessionChannelCommentFailsClosed(t *testing.T) {
	bad := "// every production pigeon.Session (api.go stores it as Session.channel,\n"
	if !sessionChannelLiveAPI.MatchString(bad) {
		t.Fatal("test regex should match stale Session.channel comment")
	}
}
