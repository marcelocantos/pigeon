// Code generated from pairingceremony.yaml by machgen. DO NOT EDIT.

package main

import . "github.com/marcelocantos/pigeon/machgen/examples/pairingceremony/gen/go/pairingceremony"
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

type responderRandFx struct {
}

func responderRecords(rng *conformRng, steps int) []string {
	seen := map[string]bool{}
	for i := 0; i < steps; i++ {
		state := ResponderState(rng.pick(9))
		var v ResponderVars
		v.ResponderTokenPsk = Sym(rng.draw(0, 1, 2, 3, 4, 5, 6, 7))
		v.ResponderPskConsumed = Sym(rng.draw(0, 1, 2, 3, 4, 5, 6, 7))
		v.ResponderSecret = Sym(rng.draw(0, 1, 2, 3, 4, 5, 6, 7))
		v.ResponderVerdict = Sym(rng.draw(0, 1, 2, 3, 4, 5, 6, 7))
		v.ResponderPeerVerdict = Sym(rng.draw(0, 1, 2, 3, 4, 5, 6, 7))
		if i == 0 {
			state = ResponderInitialState
			v = ResponderInitialVars()
		}
		event := ResponderEvent(rng.pick(9))
		var msg ResponderInput
		fx := &responderRandFx{}
		traced := &ResponderTraced{Fx: fx}
		step := ResponderStepOf(state, v, event, msg, traced)
		seen[ResponderTraceRecord(state, v, event, msg, traced, step)] = true
	}
	out := make([]string, 0, len(seen))
	for r := range seen {
		out = append(out, r)
	}
	sort.Strings(out)
	return out
}

type initiatorRandFx struct {
}

func initiatorRecords(rng *conformRng, steps int) []string {
	seen := map[string]bool{}
	for i := 0; i < steps; i++ {
		state := InitiatorState(rng.pick(8))
		var v InitiatorVars
		v.InitiatorTokenStatic = Sym(rng.draw(0, 1, 2, 3, 4, 5, 6, 7))
		v.InitiatorTokenPsk = Sym(rng.draw(0, 1, 2, 3, 4, 5, 6, 7))
		v.InitiatorVerdict = Sym(rng.draw(0, 1, 2, 3, 4, 5, 6, 7))
		v.InitiatorPeerVerdict = Sym(rng.draw(0, 1, 2, 3, 4, 5, 6, 7))
		if i == 0 {
			state = InitiatorInitialState
			v = InitiatorInitialVars()
		}
		event := InitiatorEvent(rng.pick(8))
		var msg InitiatorInput
		fx := &initiatorRandFx{}
		traced := &InitiatorTraced{Fx: fx}
		step := InitiatorStepOf(state, v, event, msg, traced)
		seen[InitiatorTraceRecord(state, v, event, msg, traced, step)] = true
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
	fmt.Fprint(w, "ResponderRecords == <<\n")
	for i, r := range responderRecords(rng, steps) {
		lead := "  "
		if i > 0 {
			lead = ", "
		}
		fmt.Fprint(w, lead, r, "\n")
	}
	fmt.Fprint(w, ">>\n")
	fmt.Fprint(w, "InitiatorRecords == <<\n")
	for i, r := range initiatorRecords(rng, steps) {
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
