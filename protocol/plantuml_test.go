// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package protocol

import (
	"strings"
	"testing"
)

// An actor whose states are in no phase (session.yaml's relay) still
// gets its initial marker and every transition. Before 🎯T74 the relay
// was drawn only because its Idle shared a name with a Pairing-phase
// state, and its Bridged transitions were never drawn.
func TestPlantUMLDrawsUnphasedActor(t *testing.T) {
	p, err := LoadYAML("session.yaml")
	if err != nil {
		t.Fatalf("LoadYAML: %v", err)
	}
	var b strings.Builder
	if err := p.ExportPlantUMLActors(&b, "Relay", []string{"relay"}); err != nil {
		t.Fatalf("ExportPlantUMLActors: %v", err)
	}
	out := b.String()
	for _, want := range []string{
		"[*] --> R_Idle",
		"R_Idle --> R_BackendRegistered : backend_register",
		"R_BackendRegistered --> R_Bridged : client_connect",
		"R_Bridged --> R_BackendRegistered : client_disconnect",
		"R_BackendRegistered --> R_Idle : backend_disconnect",
	} {
		if !strings.Contains(out, want) {
			t.Errorf("relay diagram lacks %q:\n%s", want, out)
		}
	}
}
