// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"encoding/json"
	"fmt"
	"os"
	"path/filepath"
	"regexp"
	"strings"
	"testing"
)

const (
	stabilityVersionSection   = "## SDK and release version lines"
	versionMappingTableMark   = "<!-- version-mapping-table -->"
	referenceReleaseTag       = "v0.35.0"
	versionSectionEndBoundary = "\n---\n\n## Interaction"
)

type mappingRow struct {
	surface string
	cells   []string // Surface, Source, Field semantics, At immutable tag, Tracks
}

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

func extractVersionMappingSection(stability string) (string, error) {
	i := strings.Index(stability, stabilityVersionSection)
	if i < 0 {
		return "", &mappingError{missing: []string{"section: " + stabilityVersionSection}}
	}
	rest := stability[i:]
	j := strings.Index(rest, versionSectionEndBoundary)
	if j < 0 {
		return "", &mappingError{missing: []string{"section end before Interaction Surface Catalogue"}}
	}
	return rest[:j], nil
}

func splitMarkdownTableRow(line string) []string {
	raw := strings.Split(line, "|")
	var cells []string
	for _, c := range raw {
		c = strings.TrimSpace(c)
		if c == "" && len(cells) == 0 {
			continue
		}
		cells = append(cells, c)
	}
	return cells
}

func parseVersionMappingTable(section string) ([]mappingRow, error) {
	idx := strings.Index(section, versionMappingTableMark)
	if idx < 0 {
		return nil, &mappingError{missing: []string{"table marker: " + versionMappingTableMark}}
	}
	rest := section[idx+len(versionMappingTableMark):]
	var rows []mappingRow
	for _, line := range strings.Split(rest, "\n") {
		trim := strings.TrimSpace(line)
		if trim == "" {
			if len(rows) > 0 {
				break
			}
			continue
		}
		if !strings.HasPrefix(trim, "|") {
			if len(rows) > 0 {
				break
			}
			continue
		}
		if strings.Contains(trim, "---") {
			continue
		}
		cells := splitMarkdownTableRow(trim)
		if len(cells) < 5 {
			return nil, fmt.Errorf("mapping table row has %d columns, want ≥5: %q", len(cells), trim)
		}
		if strings.EqualFold(cells[0], "Surface") {
			continue
		}
		rows = append(rows, mappingRow{surface: cells[0], cells: cells[:5]})
	}
	if len(rows) < 5 {
		return nil, &mappingError{missing: []string{fmt.Sprintf("mapping table rows: want ≥5, got %d", len(rows))}}
	}
	return rows, nil
}

func findMappingRow(rows []mappingRow, surfaceContains string) *mappingRow {
	for i := range rows {
		if strings.Contains(rows[i].surface, surfaceContains) {
			return &rows[i]
		}
	}
	return nil
}

func rowCell(r *mappingRow, col int) string {
	if r == nil || col < 0 || col >= len(r.cells) {
		return ""
	}
	return r.cells[col]
}

func requireRowLiteral(rows []mappingRow, surfaceSub, label, atTagLiteral string, missing *[]string) *mappingRow {
	r := findMappingRow(rows, surfaceSub)
	if r == nil {
		*missing = append(*missing, "table row: "+label)
		return nil
	}
	atTag := rowCell(r, 3)
	if !strings.Contains(atTag, atTagLiteral) {
		*missing = append(*missing, fmt.Sprintf("row %q at-tag column: want %q in %q", label, atTagLiteral, atTag))
	}
	return r
}

// checkStabilityVersionMapping fails closed if STABILITY.md does not document the
// actual SDK fields and release-tag semantics within the version-mapping section
// and table only (🎯T60.9 / ENT-009 documented-mapping path).
func checkStabilityVersionMapping(stability string, npmVersion, gradleFallback string) error {
	var missing []string

	section, err := extractVersionMappingSection(stability)
	if err != nil {
		if me, ok := err.(*mappingError); ok {
			return me
		}
		return err
	}

	rows, err := parseVersionMappingTable(section)
	if err != nil {
		if me, ok := err.(*mappingError); ok {
			return me
		}
		return err
	}

	goRow := requireRowLiteral(rows, "Go module", "GitHub release / Go module", referenceReleaseTag, &missing)
	if goRow != nil {
		sem := rowCell(goRow, 2)
		if !strings.Contains(sem, "go get") {
			missing = append(missing, "row Go module semantics: go get")
		}
		if !strings.Contains(sem, "`v` prefix") && !strings.Contains(sem, "**`v` prefix**") {
			missing = append(missing, "row Go module semantics: v-prefix tag")
		}
	}

	relayRow := requireRowLiteral(rows, "Relay", "Relay binary / Homebrew", referenceReleaseTag, &missing)
	if relayRow != nil {
		tracks := strings.ToLower(rowCell(relayRow, 4))
		if !strings.Contains(tracks, "yes") {
			missing = append(missing, "row Relay tracks release tag: Yes")
		}
	}

	npmRow := requireRowLiteral(rows, "npm", "npm @marcelocantos/pigeon", npmVersion, &missing)
	if npmRow != nil {
		sem := rowCell(npmRow, 2)
		if !strings.Contains(strings.ToLower(sem), "not published") {
			missing = append(missing, "row npm semantics: not published")
		}
		src := rowCell(npmRow, 1)
		if !strings.Contains(src, "web/package.json") {
			missing = append(missing, "row npm source: web/package.json")
		}
	}

	localRow := requireRowLiteral(rows, "local / checkout", "Android AAR (local)", gradleFallback, &missing)
	if localRow == nil {
		localRow = requireRowLiteral(rows, "checkout", "Android AAR (local)", gradleFallback, &missing)
	}
	if localRow != nil {
		src := rowCell(localRow, 1)
		if !strings.Contains(src, "build.gradle.kts") {
			missing = append(missing, "row Android local source: build.gradle.kts")
		}
		sem := rowCell(localRow, 2)
		if !strings.Contains(sem, "jitpackVersion") {
			missing = append(missing, "row Android local semantics: jitpackVersion")
		}
	}

	jitRow := requireRowLiteral(rows, "JitPack", "Android AAR (JitPack)", referenceReleaseTag, &missing)
	if jitRow != nil {
		src := rowCell(jitRow, 1)
		if !strings.Contains(src, "com.github.marcelocantos:pigeon") {
			missing = append(missing, "row JitPack source: com.github.marcelocantos:pigeon")
		}
	}

	if !strings.Contains(section, "**Ahead of latest tag:**") {
		missing = append(missing, "section prose: Ahead of latest tag heading")
	} else {
		ahead := section[strings.Index(section, "**Ahead of latest tag:**"):]
		if end := strings.Index(ahead, "**Consumer resolution:**"); end > 0 {
			ahead = ahead[:end]
		}
		if !strings.Contains(strings.ToLower(ahead), "ahead of") {
			missing = append(missing, "ahead-of-tag prose: ahead of")
		}
		if !strings.Contains(ahead, "git describe") {
			missing = append(missing, "ahead-of-tag prose: git describe")
		}
		if !strings.Contains(ahead, "explicitly changed") {
			missing = append(missing, "ahead-of-tag prose: explicitly changed (no implied release automation)")
		}
		if strings.Contains(ahead, "retargets") {
			missing = append(missing, "ahead-of-tag prose: must not imply automated retarget on release")
		}
	}

	if !strings.Contains(section, "**Consumer resolution:**") {
		missing = append(missing, "section prose: Consumer resolution heading")
	} else {
		cons := section[strings.Index(section, "**Consumer resolution:**"):]
		if !strings.Contains(cons, "web/package.json") {
			missing = append(missing, "consumer resolution: web/package.json")
		}
		if !strings.Contains(cons, "Gradle") {
			missing = append(missing, "consumer resolution: Gradle")
		}
	}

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

func TestStabilityVersionMappingDeletedRowFailsClosed(t *testing.T) {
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

	var out []string
	removed := false
	for _, line := range strings.Split(stability, "\n") {
		trim := strings.TrimSpace(line)
		if !removed && strings.HasPrefix(trim, "|") && strings.Contains(trim, "@marcelocantos/pigeon") {
			removed = true
			continue
		}
		out = append(out, line)
	}
	if !removed {
		t.Fatal("could not locate npm mapping table row to delete")
	}
	mutated := strings.Join(out, "\n")
	if err := checkStabilityVersionMapping(mutated, npmVersion, gradleFallback); err == nil {
		t.Fatal("expected fail-closed when a mapping table row is removed")
	}
}

func TestStabilityVersionMappingLiteralOutsideTableFailsClosed(t *testing.T) {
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

	// Remove npm row from the table but leave the version literal in the stale catalogue below.
	var out []string
	removed := false
	for _, line := range strings.Split(stability, "\n") {
		trim := strings.TrimSpace(line)
		if !removed && strings.HasPrefix(trim, "|") && strings.Contains(trim, "@marcelocantos/pigeon") {
			removed = true
			continue
		}
		out = append(out, line)
	}
	if !removed {
		t.Fatal("could not locate npm mapping table row to delete")
	}
	// Decoy: literal still appears outside the version-mapping table.
	out = append(out, "", "<!-- decoy -->", "npm version decoy: "+npmVersion)
	mutated := strings.Join(out, "\n")
	if err := checkStabilityVersionMapping(mutated, npmVersion, gradleFallback); err == nil {
		t.Fatal("expected fail-closed when npm literal appears only outside the mapping table row")
	}
}
