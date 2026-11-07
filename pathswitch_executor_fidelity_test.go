// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"os"
	"path/filepath"
	"strings"
	"testing"
)

// ENT-006 residual (🎯T60.6): YAML-generated PathSwitch machines are model-checked
// but the Go session path still hand-rolls I/O — TLC green does not constrain runtime.
func TestENT006GoExecutorDoesNotDispatchPathSwitchYAMLMachine(t *testing.T) {
	root := repoRoot(t)
	for _, name := range []string{"session.go", "lan.go", "api.go", "transport.go"} {
		b, err := os.ReadFile(filepath.Join(root, name))
		if err != nil {
			t.Fatalf("read %s: %v", name, err)
		}
		s := string(b)
		for _, sym := range []string{
			"PathSwitchBackendMachine",
			"PathSwitchClientMachine",
			"PathSwitchRelayMachine",
		} {
			if strings.Contains(s, sym) {
				t.Fatalf("%s references %s — ENT-006 executor dispatch not wired yet", name, sym)
			}
		}
	}
}
