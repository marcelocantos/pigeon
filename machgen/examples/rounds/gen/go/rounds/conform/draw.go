// Code generated from rounds.yaml by machgen. DO NOT EDIT.

package main

import . "github.com/marcelocantos/pigeon/machgen/examples/rounds/gen/go/rounds"
import "os"
import (
	"bytes"
	"encoding/hex"
	"fmt"
	"io"
	"sort"
)

var _ = bytes.Equal
var _ = hex.DecodeString

func wireFailure(reason string) {
	fmt.Fprintln(os.Stderr, "wire:", reason)
	os.Exit(1)
}

// conformRng is the generator the C++ program uses, drawn in the same
// order: the two must write the same file.
type conformRng struct{ x uint64 }

func (r *conformRng) pick(n uint64) uint64 {
	r.x = r.x*6364136223846793005 + 1442695040888963407
	return (r.x >> 33) % n
}

func (r *conformRng) draw(d ...int64) int64 { return d[r.pick(uint64(len(d)))] }

type askerRandFx struct {
	freshRoundV uint64
}

func (f *askerRandFx) FreshRound() uint64 { return f.freshRoundV }

func askerRecords(rng *conformRng, steps int) []string {
	seen := map[string]bool{}
	for i := 0; i < steps; i++ {
		state := AskerState(rng.pick(5))
		var v AskerVars
		v.Have = uint32(rng.draw(0, 1, 2))
		v.Rows = uint32(rng.draw(0, 1, 2))
		v.Round = uint64(rng.draw(0, 1, 2))
		v.RoundOpen = rng.draw(0, 1) != 0
		v.WireVersion = uint8(rng.draw(9, 10))
		v.RetryArmed = rng.draw(0, 1) != 0
		if i == 0 {
			state = AskerInitialState
			v = AskerInitialVars()
		}
		event := AskerEvent(rng.pick(6))
		var msg AskerInput
		msg.Version = uint32(rng.draw(0, 1, 2))
		msg.Proto = uint8(rng.draw(9, 10))
		msg.HasRound = rng.draw(0, 1) != 0
		msg.Round = uint64(rng.draw(0, 1, 2))
		msg.HasVersion = rng.draw(0, 1) != 0
		msg.HasRefused = rng.draw(0, 1) != 0
		msg.Refused = uint8(rng.draw(9, 10))
		fx := &askerRandFx{}
		fx.freshRoundV = uint64(rng.draw(1, 2))
		traced := &AskerTraced{Fx: fx}
		step := AskerStepOf(state, v, event, msg, traced)

		for _, sent := range step.Sends {
			data, ok := Encode(sent)
			if !ok {
				wireFailure("cannot encode send")
			}
			d, ok := Decode(data)
			if !ok || d != sent {
				wireFailure("wire mismatch")
			}
			switch d.Type {
			case MsgRoundRequest:
				ev, in, ok := AnswererFromMessage(d)
				_ = in
				if !ok || ev != AnswererEvRecvRoundRequest {
					wireFailure("wrong event")
				}
				if in.Proto != sent.Proto {
					wireFailure("wrong field")
				}
				if in.HasRound != true {
					wireFailure("wrong presence: round")
				}
				if in.Round != sent.Round {
					wireFailure("wrong field")
				}
				if in.HasVersion != (sent.Proto >= 10) {
					wireFailure("wrong presence: version")
				}
				if in.Version != sent.Version {
					wireFailure("wrong field")
				}
			case MsgRoundAnswer:
				ev, in, ok := AskerFromMessage(d)
				_ = in
				if !ok || ev != AskerEvRecvRoundAnswer {
					wireFailure("wrong event")
				}
				if in.Proto != sent.Proto {
					wireFailure("wrong field")
				}
				if in.HasRound != true {
					wireFailure("wrong presence: round")
				}
				if in.Round != sent.Round {
					wireFailure("wrong field")
				}
				if in.HasVersion != (sent.Proto >= 10) {
					wireFailure("wrong presence: version")
				}
				if in.Version != sent.Version {
					wireFailure("wrong field")
				}
				if in.HasRefused != false {
					wireFailure("wrong presence: refused")
				}
				if in.Refused != sent.Refused {
					wireFailure("wrong field")
				}
			case MsgVersionRefusal:
				ev, in, ok := AskerFromMessage(d)
				_ = in
				if !ok || ev != AskerEvRecvVersionRefusal {
					wireFailure("wrong event")
				}
				if in.Proto != sent.Proto {
					wireFailure("wrong field")
				}
				if in.HasRound != true {
					wireFailure("wrong presence: round")
				}
				if in.Round != sent.Round {
					wireFailure("wrong field")
				}
				if in.HasVersion != true {
					wireFailure("wrong presence: version")
				}
				if in.Version != sent.Version {
					wireFailure("wrong field")
				}
				if in.HasRefused != false {
					wireFailure("wrong presence: refused")
				}
				if in.Refused != sent.Refused {
					wireFailure("wrong field")
				}
			case MsgUnsupported:
				ev, in, ok := AskerFromMessage(d)
				_ = in
				if !ok || ev != AskerEvRecvUnsupported {
					wireFailure("wrong event")
				}
				if in.Proto != sent.Proto {
					wireFailure("wrong field")
				}
				if in.HasRound != false {
					wireFailure("wrong presence: round")
				}
				if in.Round != sent.Round {
					wireFailure("wrong field")
				}
				if in.HasVersion != false {
					wireFailure("wrong presence: version")
				}
				if in.Version != sent.Version {
					wireFailure("wrong field")
				}
				if in.HasRefused != true {
					wireFailure("wrong presence: refused")
				}
				if in.Refused != sent.Refused {
					wireFailure("wrong field")
				}
			default:
				wireFailure("wrong type")
			}
		}
		seen[AskerTraceRecord(state, v, event, msg, traced, step)] = true
	}
	out := make([]string, 0, len(seen))
	for r := range seen {
		out = append(out, r)
	}
	sort.Strings(out)
	return out
}

type answererRandFx struct {
}

func answererRecords(rng *conformRng, steps int) []string {
	seen := map[string]bool{}
	for i := 0; i < steps; i++ {
		state := AnswererState(rng.pick(1))
		var v AnswererVars
		v.Version = uint32(rng.draw(0, 1, 2))
		v.MaxProto = uint8(rng.draw(9, 10))
		if i == 0 {
			state = AnswererInitialState
			v = AnswererInitialVars()
		}
		event := AnswererEvent(rng.pick(2))
		var msg AnswererInput
		msg.Proto = uint8(rng.draw(9, 10))
		msg.HasRound = rng.draw(0, 1) != 0
		msg.Round = uint64(rng.draw(0, 1, 2))
		msg.HasVersion = rng.draw(0, 1) != 0
		msg.Version = uint32(rng.draw(0, 1, 2))
		fx := &answererRandFx{}
		traced := &AnswererTraced{Fx: fx}
		step := AnswererStepOf(state, v, event, msg, traced)

		for _, sent := range step.Sends {
			data, ok := Encode(sent)
			if !ok {
				wireFailure("cannot encode send")
			}
			d, ok := Decode(data)
			if !ok || d != sent {
				wireFailure("wire mismatch")
			}
			switch d.Type {
			case MsgRoundRequest:
				ev, in, ok := AnswererFromMessage(d)
				_ = in
				if !ok || ev != AnswererEvRecvRoundRequest {
					wireFailure("wrong event")
				}
				if in.Proto != sent.Proto {
					wireFailure("wrong field")
				}
				if in.HasRound != true {
					wireFailure("wrong presence: round")
				}
				if in.Round != sent.Round {
					wireFailure("wrong field")
				}
				if in.HasVersion != (sent.Proto >= 10) {
					wireFailure("wrong presence: version")
				}
				if in.Version != sent.Version {
					wireFailure("wrong field")
				}
			case MsgRoundAnswer:
				ev, in, ok := AskerFromMessage(d)
				_ = in
				if !ok || ev != AskerEvRecvRoundAnswer {
					wireFailure("wrong event")
				}
				if in.Proto != sent.Proto {
					wireFailure("wrong field")
				}
				if in.HasRound != true {
					wireFailure("wrong presence: round")
				}
				if in.Round != sent.Round {
					wireFailure("wrong field")
				}
				if in.HasVersion != (sent.Proto >= 10) {
					wireFailure("wrong presence: version")
				}
				if in.Version != sent.Version {
					wireFailure("wrong field")
				}
				if in.HasRefused != false {
					wireFailure("wrong presence: refused")
				}
				if in.Refused != sent.Refused {
					wireFailure("wrong field")
				}
			case MsgVersionRefusal:
				ev, in, ok := AskerFromMessage(d)
				_ = in
				if !ok || ev != AskerEvRecvVersionRefusal {
					wireFailure("wrong event")
				}
				if in.Proto != sent.Proto {
					wireFailure("wrong field")
				}
				if in.HasRound != true {
					wireFailure("wrong presence: round")
				}
				if in.Round != sent.Round {
					wireFailure("wrong field")
				}
				if in.HasVersion != true {
					wireFailure("wrong presence: version")
				}
				if in.Version != sent.Version {
					wireFailure("wrong field")
				}
				if in.HasRefused != false {
					wireFailure("wrong presence: refused")
				}
				if in.Refused != sent.Refused {
					wireFailure("wrong field")
				}
			case MsgUnsupported:
				ev, in, ok := AskerFromMessage(d)
				_ = in
				if !ok || ev != AskerEvRecvUnsupported {
					wireFailure("wrong event")
				}
				if in.Proto != sent.Proto {
					wireFailure("wrong field")
				}
				if in.HasRound != false {
					wireFailure("wrong presence: round")
				}
				if in.Round != sent.Round {
					wireFailure("wrong field")
				}
				if in.HasVersion != false {
					wireFailure("wrong presence: version")
				}
				if in.Version != sent.Version {
					wireFailure("wrong field")
				}
				if in.HasRefused != true {
					wireFailure("wrong presence: refused")
				}
				if in.Refused != sent.Refused {
					wireFailure("wrong field")
				}
			default:
				wireFailure("wrong type")
			}
		}
		seen[AnswererTraceRecord(state, v, event, msg, traced, step)] = true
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
	fmt.Fprint(w, "AskerRecords == <<\n")
	for i, r := range askerRecords(rng, steps) {
		lead := "  "
		if i > 0 {
			lead = ", "
		}
		fmt.Fprint(w, lead, r, "\n")
	}
	fmt.Fprint(w, ">>\n")
	fmt.Fprint(w, "AnswererRecords == <<\n")
	for i, r := range answererRecords(rng, steps) {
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
	examples := []struct {
		name string
		msg  Msg
		hex  string
	}{
		{"round_request at version 9", Msg{Type: MsgRoundRequest, Proto: 9, Round: 72623859790382856, Version: 0, Refused: 0}, "01090807060504030201"},
		{"round_request at version 10", Msg{Type: MsgRoundRequest, Proto: 10, Round: 72623859790382856, Version: 16909061, Refused: 0}, "010a080706050403020105030201"},
		{"round_answer at version 9", Msg{Type: MsgRoundAnswer, Proto: 9, Round: 72623859790382856, Version: 0, Refused: 0}, "02090807060504030201"},
		{"round_answer at version 10", Msg{Type: MsgRoundAnswer, Proto: 10, Round: 72623859790382856, Version: 16909061, Refused: 0}, "020a080706050403020105030201"},
		{"version_refusal at version 10", Msg{Type: MsgVersionRefusal, Proto: 10, Round: 72623859790382856, Version: 16909061, Refused: 0}, "030a080706050403020105030201"},
		{"unsupported at version 9", Msg{Type: MsgUnsupported, Proto: 9, Round: 0, Version: 0, Refused: 160}, "0409a0"},
		{"unsupported at version 10", Msg{Type: MsgUnsupported, Proto: 10, Round: 0, Version: 0, Refused: 160}, "040aa0"},
	}
	for _, e := range examples {
		want, _ := hex.DecodeString(e.hex)
		if got, ok := Encode(e.msg); !ok || !bytes.Equal(got, want) {
			bad = append(bad, e.name+" does not encode to its example")
		}
		if back, ok := Decode(want); !ok || back != e.msg {
			bad = append(bad, e.name+"'s example does not decode to it")
		}
		if _, ok := Decode(want[:len(want)-1]); ok {
			bad = append(bad, e.name+" decodes with its last byte missing")
		}
		if _, ok := Decode(append(append([]byte{}, want...), 0)); ok {
			bad = append(bad, e.name+" decodes with a byte after it")
		}
	}
	return bad
}
