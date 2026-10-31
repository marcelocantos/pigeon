// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"encoding/json"
	"os"
	"path/filepath"
	"regexp"
	"strings"
	"testing"
)

const (
	stabilityVersionSection = "## SDK and release version lines"
	versionMappingTableMark = "<!-- version-mapping-table -->"
	referenceReleaseTag     = "v0.35.0"
)

// loadRepoVersionFields reads the SDK version literals consumers actually see in-tree.
func loadRepoVersionFields(t *testing.T) (npmVersion, gradleFallback string) {
	t.Helper()
	root := repoRoot(t)

	pkgPath := filepath.Join(root, "web", "package.json")
	pkgBytes, err := os.ReadFile(pkgPath)
	if err != nil {
		t.Fatalf("read %s: %v", pkgPath, err)
	}
	var pkg struct {
		Version string `json:"version"`
	}
	if err := json.Unmarshal(pkgBytes, &pkg); err != nil {
		t.Fatalf("parse %s: %v", pkgPath, err)
	}
	if pkg.Version == "" {
		t.Fatalf("%s: empty version", pkgPath)
	}

	gradlePath := filepath.Join(root, "android", "pigeon", "build.gradle.kts")
	gradleBytes, err := os.ReadFile(gradlePath)
	if err != nil {
		t.Fatalf("read %s: %v", gradlePath, err)
	}
	re := regexp.MustCompile(`version\s*=\s*jitpackVersion\s*\?:\s*"([^"]+)"`)
	m := re.FindSubmatch(gradleBytes)
	if len(m) != 2 {
		t.Fatalf("%s: no jitpackVersion ?: fallback version literal", gradlePath)
	}
	return pkg.Version, string(m[1])
}

func repoRoot(t *testing.T) string {
	t.Helper()
	wd, err := os.Getwd()
	if err != nil {
		t.Fatalf("getwd: %v", err)
	}
	return wd
}

// checkStabilityVersionMapping fails closed if STABILITY.md does not document the
// actual SDK fields and release-tag semantics (🎯T60.9 / ENT-009 documented-mapping path).
func checkStabilityVersionMapping(stability string, npmVersion, gradleFallback string) error {
	var missing []string
	addMissing := func(label, want string) {
		if !strings.Contains(stability, want) {
			missing = append(missing, label+": "+want)
		}
	}

	if !strings.Contains(stability, stabilityVersionSection) {
		missing = append(missing, "section: "+stabilityVersionSection)
	}
	addMissing("table marker", versionMappingTableMark)
	addMissing("reference tag", referenceReleaseTag)
	addMissing("npm field", npmVersion)
	addMissing("gradle fallback", gradleFallback)
	addMissing("web/package.json path", "`web/package.json`")
	addMissing("gradle path", "`android/pigeon/build.gradle.kts`")
	addMissing("jitpack coordinate", "com.github.marcelocantos:pigeon")
	addMissing("npm unpublished", "not published")
	addMissing("v-prefix tag semantics", "`v` prefix")
	addMissing("ahead-of-tag", "ahead of")
	addMissing("go module tag", "go get")
	return joinMissing(missing)
}

func joinMissing(missing []string) error {
	if len(missing) == 0 {
		return nil
	}
	return &mappingError{missing: missing}
}

type mappingError struct {
	missing []string
}

func (e *mappingError) Error() string {
	return "STABILITY version mapping missing or stale: " + strings.Join(e.missing, "; ")
}

func TestStabilityVersionMapping(t *testing.T) {
	root := repoRoot(t)
	stabilityPath := filepath.Join(root, "STABILITY.md")
	stabilityBytes, err := os.ReadFile(stabilityPath)
	if err != nil {
		t.Fatalf("read STABILITY.md: %v", err)
	}
	stability := string(stabilityBytes)

	npmVersion, gradleFallback := loadRepoVersionFields(t)
	if err := checkStabilityVersionMapping(stability, npmVersion, gradleFallback); err != nil {
		t.Fatal(err)
	}
}

func TestStabilityVersionMappingMutatedFieldFailsClosed(t *testing.T) {
	root := repoRoot(t)
	stabilityPath := filepath.Join(root, "STABILITY.md")
	stabilityBytes, err := os.ReadFile(stabilityPath)
	if err != nil {
		t.Fatalf("read STABILITY.md: %v", err)
	}
	stability := string(stabilityBytes)

	npmVersion, gradleFallback := loadRepoVersionFields(t)
	if err := checkStabilityVersionMapping(stability, npmVersion, gradleFallback); err != nil {
		t.Fatalf("baseline mapping should pass: %v", err)
	}

	wrongNPM := npmVersion + "-mutated"
	if err := checkStabilityVersionMapping(stability, wrongNPM, gradleFallback); err == nil {
		t.Fatal("expected fail-closed when npm version literal does not match package.json")
	}

	wrongGradle := gradleFallback + "-mutated"
	if err := checkStabilityVersionMapping(stability, npmVersion, wrongGradle); err == nil {
		t.Fatal("expected fail-closed when Gradle fallback literal does not match build.gradle.kts")
	}
}
