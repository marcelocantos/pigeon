// Code generated from pathswitch.yaml by machgen. DO NOT EDIT.

package main

import . "github.com/marcelocantos/pigeon/machgen/examples/pathswitch/gen/go/pathswitch"
import (
	"bytes"
	"encoding/hex"
	"fmt"
	"io"
	"sort"
)

var _ = bytes.Equal
var _ = hex.DecodeString

// conformRng is the generator the C++ program uses, drawn in the same
// order: the two must write the same file.
type conformRng struct{ x uint64 }

func (r *conformRng) pick(n uint64) uint64 {
	r.x = r.x*6364136223846793005 + 1442695040888963407
	return (r.x >> 33) % n
}

func (r *conformRng) draw(d ...int64) int64 { return d[r.pick(uint64(len(d)))] }

type backendRandFx struct {
}

func backendRecords(rng *conformRng, steps int) []string {
	seen := map[string]bool{}
	for i := 0; i < steps; i++ {
		state := BackendState(rng.pick(5))
		var v BackendVars
		v.PingFailures = int32(rng.draw(0, 1, 2, 3, 4, 5, 6))
		v.BackoffLevel = int32(rng.draw(0, 1, 2, 3, 4, 5, 6))
		v.BActivePath = Sym(rng.draw(0, 1, 2, 3, 4, 5, 6))
		v.BDispatcherPath = Sym(rng.draw(0, 1, 2, 3, 4, 5, 6))
		v.MonitorTarget = Sym(rng.draw(0, 1, 2, 3, 4, 5, 6))
		v.BLanSignal = Sym(rng.draw(0, 1, 2, 3, 4, 5, 6))
		if i == 0 {
			state = BackendInitialState
			v = BackendInitialVars()
		}
		event := BackendEvent(rng.pick(9))
		var msg BackendInput
		msg.ChallengeValid = rng.draw(0, 1) != 0
		msg.ChallengeInvalid = rng.draw(0, 1) != 0
		msg.LanServerAvailable = rng.draw(0, 1) != 0
		fx := &backendRandFx{}
		traced := &BackendTraced{Fx: fx}
		step := BackendStepOf(state, v, event, msg, traced)
		seen[BackendTraceRecord(state, v, event, msg, traced, step)] = true
	}
	out := make([]string, 0, len(seen))
	for r := range seen {
		out = append(out, r)
	}
	sort.Strings(out)
	return out
}

type clientRandFx struct {
}

func clientRecords(rng *conformRng, steps int) []string {
	seen := map[string]bool{}
	for i := 0; i < steps; i++ {
		state := ClientState(rng.pick(5))
		var v ClientVars
		v.CActivePath = Sym(rng.draw(0, 1, 2, 3, 4, 5, 6))
		v.CDispatcherPath = Sym(rng.draw(0, 1, 2, 3, 4, 5, 6))
		v.CLanSignal = Sym(rng.draw(0, 1, 2, 3, 4, 5, 6))
		if i == 0 {
			state = ClientInitialState
			v = ClientInitialVars()
		}
		event := ClientEvent(rng.pick(9))
		var msg ClientInput
		msg.LanEnabled = rng.draw(0, 1) != 0
		msg.LanDisabled = rng.draw(0, 1) != 0
		fx := &clientRandFx{}
		traced := &ClientTraced{Fx: fx}
		step := ClientStepOf(state, v, event, msg, traced)
		seen[ClientTraceRecord(state, v, event, msg, traced, step)] = true
	}
	out := make([]string, 0, len(seen))
	for r := range seen {
		out = append(out, r)
	}
	sort.Strings(out)
	return out
}

type relayRandFx struct {
}

func relayRecords(rng *conformRng, steps int) []string {
	seen := map[string]bool{}
	for i := 0; i < steps; i++ {
		state := RelayState(rng.pick(3))
		var v RelayVars
		v.RelayBridge = Sym(rng.draw(0, 1, 2, 3, 4, 5, 6))
		if i == 0 {
			state = RelayInitialState
			v = RelayInitialVars()
		}
		event := RelayEvent(rng.pick(5))
		var msg RelayInput
		fx := &relayRandFx{}
		traced := &RelayTraced{Fx: fx}
		step := RelayStepOf(state, v, event, msg, traced)
		seen[RelayTraceRecord(state, v, event, msg, traced, step)] = true
	}
	out := make([]string, 0, len(seen))
	for r := range seen {
		out = append(out, r)
	}
	sort.Strings(out)
	return out
}

// WriteStepRecords writes random steps of every machine as the TLA+
// module StepRecords, for TLC to compare with the generated operators.
func WriteStepRecords(w io.Writer, seed uint64, steps int) error {
	rng := &conformRng{x: seed}
	fmt.Fprint(w, "---- MODULE StepRecords ----\nEXTENDS Integers\n")
	fmt.Fprint(w, "BackendRecords == <<\n")
	for i, r := range backendRecords(rng, steps) {
		lead := "  "
		if i > 0 {
			lead = ", "
		}
		fmt.Fprint(w, lead, r, "\n")
	}
	fmt.Fprint(w, ">>\n")
	fmt.Fprint(w, "ClientRecords == <<\n")
	for i, r := range clientRecords(rng, steps) {
		lead := "  "
		if i > 0 {
			lead = ", "
		}
		fmt.Fprint(w, lead, r, "\n")
	}
	fmt.Fprint(w, ">>\n")
	fmt.Fprint(w, "RelayRecords == <<\n")
	for i, r := range relayRecords(rng, steps) {
		lead := "  "
		if i > 0 {
			lead = ", "
		}
		fmt.Fprint(w, lead, r, "\n")
	}
	fmt.Fprint(w, ">>\n")
	_, err := fmt.Fprint(w, "====\n")
	return err
}

// CheckWireExamples holds the codec to the examples machgen wrote with
// an encoder of its own. It returns what is wrong, or nothing.
func CheckWireExamples() []string {
	var bad []string
	return bad
}
