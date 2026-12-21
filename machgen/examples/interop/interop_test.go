// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package interop

import (
	"bytes"
	"math"
	"os/exec"
	"path/filepath"
	"testing"

	"github.com/marcelocantos/pigeon/machgen"
	r "github.com/marcelocantos/pigeon/machgen/examples/rounds/gen/go/rounds"
)

type source uint64

func (s *source) FreshRound() uint64 { *s++; return uint64(*s) }

func TestNegotiation(t *testing.T) {
	p, err := machgen.LoadProtocol("v9.yaml")
	if err != nil {
		t.Fatal(err)
	}
	files, err := machgen.Generate(p, machgen.Options{})
	if err != nil {
		t.Fatal(err)
	}
	dir := t.TempDir()
	if err := machgen.WriteOrCheck(dir, files, false); err != nil {
		t.Fatal(err)
	}
	peer := filepath.Join(dir, "peer")
	if out, err := exec.Command("c++", "-std=c++20", "-I"+filepath.Join(dir, "cpp"), "-x", "c++", "peer.cpp.txt", "-o", peer).CombinedOutput(); err != nil {
		t.Fatalf("%v: %s", err, out)
	}
	var fx source
	step := r.AskerStepOf(r.AskerInitialState, r.AskerInitialVars(), r.AskerEvLinkUp, r.AskerInput{}, &fx)
	for i, proto := range []uint8{10, 9} {
		if len(step.Sends) != 1 || step.Sends[0].Proto != proto || step.Sends[0].Round != uint64(i+1) {
			t.Fatal(step)
		}
		data, ok := r.Encode(step.Sends[0])
		if !ok {
			t.Fatal(step)
		}
		cmd := exec.Command(peer)
		cmd.Stdin = bytes.NewReader(data)
		reply, err := cmd.Output()
		if err != nil {
			t.Fatal(err)
		}
		want := [][]byte{{4, 9, 10}, {2, 9, 2, 0, 0, 0, 0, 0, 0, 0}}
		if !bytes.Equal(reply, want[i]) {
			t.Fatalf("v9 reply %x", reply)
		}
		msg, ok := r.Decode(reply)
		if !ok {
			t.Fatal(reply)
		}
		ev, in, ok := r.AskerFromMessage(msg)
		if !ok || in.HasVersion || in.HasRound != (i == 1) || in.HasRefused != (i == 0) {
			t.Fatal(in)
		}
		step = r.AskerStepOf(step.Next, step.Vars, ev, in, &fx)
	}
	if step.Next != r.AskerLive || step.Vars.RetryArmed || fx != 2 {
		t.Fatal(step)
	}
}
func TestEdges(t *testing.T) {
	var timer r.Timer
	stale := timer.Arm()
	timer.Cancel()
	current := timer.Arm()
	if timer.Fire(stale) || !timer.Fire(current) || timer.Fire(current) {
		t.Fatal("wrong timer delivered")
	}
	data := []byte{1, 10, 1, 0, 0, 0, 0, 0, 0, 0, 255, 255, 255, 255}
	m, ok := r.Decode(data)
	if !ok || m.Version != math.MaxUint32 {
		t.Fatal(m)
	}
	for _, bad := range [][]byte{{255, 9}, {4, 8, 10}, {4, 11, 10}} {
		if _, ok := r.Decode(bad); ok {
			t.Fatal(bad)
		}
	}
	v := r.AnswererInitialVars()
	v.Version = m.Version
	step := r.AnswererStepOf(r.AnswererInitialState, v, r.AnswererEvSchemaChanged, r.AnswererInput{}, nil)
	if step.Vars.Version != m.Version {
		t.Fatal(step)
	}
}
