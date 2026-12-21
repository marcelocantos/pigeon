// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Package difftests shows that pigeon's descriptions move over with the
// same behaviour: the committed conversions are what the converter gives,
// and each converted machine does what pigeon's own generated Go does.
package difftests

import (
	"os"
	"testing"

	"github.com/marcelocantos/pigeon/machgen"
	"github.com/marcelocantos/pigeon/machgen/examples/pairingceremony/gen/go/pairingceremony"
	"github.com/marcelocantos/pigeon/machgen/examples/pathswitch/gen/go/pathswitch"
	"github.com/marcelocantos/pigeon/machgen/pigeonconv"
	"github.com/marcelocantos/pigeon/machgen/pigeonconv/difftest"
	"github.com/marcelocantos/pigeon/protocol"
)

func load(t *testing.T, path string) *protocol.Protocol {
	t.Helper()
	p, err := protocol.LoadYAML(path)
	if err != nil {
		t.Fatal(err)
	}
	return p
}

// The committed descriptions are the converter's output, not hand work.
func TestConversionsAreCurrent(t *testing.T) {
	for from, to := range map[string]string{
		"../../../protocol/pathswitch.yaml": "../pathswitch.yaml",
		"../../../protocol/pairing.yaml":    "../pairingceremony.yaml",
	} {
		res, err := pigeonconv.Convert(load(t, from))
		if err != nil {
			t.Fatalf("%s: %v", from, err)
		}
		have, err := os.ReadFile(to)
		if err != nil {
			t.Fatal(err)
		}
		if string(have) != res.YAML {
			t.Errorf("%s is not what converting %s gives; run machgen convert-pigeon", to, from)
		}
	}
}

// pigeon's largest protocol converts to a description that generates.
func TestSessionConverts(t *testing.T) {
	res, err := pigeonconv.Convert(load(t, "../../../protocol/session.yaml"))
	if err != nil {
		t.Fatal(err)
	}
	p, err := machgen.ParseProtocol("session.yaml", []byte(res.YAML))
	if err != nil {
		t.Fatal(err)
	}
	files, err := machgen.Generate(p, machgen.Options{GoImport: "example/session"})
	if err != nil {
		t.Fatal(err)
	}
	t.Logf("session: %d notes, %d generated files", len(res.Notes), len(files))
}

func TestPathSwitchBehavesAsPigeons(t *testing.T) {
	p := load(t, "../../../protocol/pathswitch.yaml")
	min := func(a, b int) int {
		if a < b {
			return a
		}
		return b
	}
	for _, a := range []difftest.Actor{
		{Name: "backend", Old: func() any { return protocol.NewPathSwitchBackendMachine() }, StepOf: pathswitch.BackendStepOf},
		{Name: "client", Old: func() any { return protocol.NewPathSwitchClientMachine() }, StepOf: pathswitch.ClientStepOf},
		{Name: "relay", Old: func() any { return protocol.NewPathSwitchRelayMachine() }, StepOf: pathswitch.RelayStepOf},
	} {
		a.Proto, a.MaxInt = p, 5
		a.Guards = map[string]func(map[string]int) bool{
			"under_max_failures": func(v map[string]int) bool { return v["ping_failures"]+1 < 3 },
			"at_max_failures":    func(v map[string]int) bool { return v["ping_failures"]+1 >= 3 },
		}
		a.LeftToAction = map[string]func(map[string]int) int{
			"backoff_level": func(v map[string]int) int { return min(v["backoff_level"]+1, 5) },
		}
		steps, left := difftest.Run(t, a)
		t.Logf("%s: %d steps agree; %d of them make an update pigeon's generated Go leaves to an action", a.Name, steps, left)
	}
}

func TestPairingBehavesAsPigeons(t *testing.T) {
	p := load(t, "../../../protocol/pairing.yaml")
	for _, a := range []difftest.Actor{
		{Name: "responder", Old: func() any { return protocol.NewPairingCeremonyResponderMachine() }, StepOf: pairingceremony.ResponderStepOf},
		{Name: "initiator", Old: func() any { return protocol.NewPairingCeremonyInitiatorMachine() }, StepOf: pairingceremony.InitiatorStepOf},
	} {
		a.Proto, a.MaxInt = p, 1
		steps, _ := difftest.Run(t, a)
		t.Logf("%s: %d steps agree", a.Name, steps)
	}
}
