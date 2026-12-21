// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package machgen

import (
	"fmt"
	"os"
	"strings"
	"testing"
)

const sample = `name: Probe
states: [Idle]
initial: Idle
vars: {n: {type: u32, initial: 0}}
events: {tick: {}}
transitions:
  - {name: again, on: tick, from: '*', to: same}
`

func TestDiagnostics(t *testing.T) {
	rounds, err := os.ReadFile("examples/rounds.yaml")
	if err != nil {
		t.Fatal(err)
	}
	invalid := func(s string) {
		t.Helper()
		_, err := ParseProtocol("bad.yaml", []byte(s))
		if err == nil || !strings.Contains(err.Error(), "bad.yaml: line ") || strings.Contains(err.Error(), "\n") {
			t.Errorf("diagnostic %v for %.150s", err, s)
		}
	}
	for _, s := range []string{"gaurd: false", "guard: msg.", "guard: next.", "guard: Probe.", "sends: [oops]", "guard: n", "updates: {n: true}", "log: {level: Info, text: \"\\0bad\"}"} {
		invalid(strings.Replace(sample, "to: same", "to: same, "+s, 1))
	}
	for _, s := range []string{
		"input: {x: {type: sym}}", "input: {foo_bar: {type: bool}, foo__bar: {type: bool}}",
		"operators: {a: {expr: 'b()'}, b: {expr: 'a()'}}", "effects: {work: {outcomes: []}}",
		"constants: {limit: {cpp: '4', tla: '5'}}", "input: {x: {type: int, unexpected: 1}}", "timers: {retry: {}}\ninput: {x: null}",
	} {
		invalid(sample + s + "\n")
	}
	for _, s := range []string{"name: P\nmachines: {}", "name: P\nmachines: {A: null}", strings.ReplaceAll(sample, "tick", "class"), strings.ReplaceAll(sample, "again", "none"), strings.ReplaceAll(sample, "Probe", "../other"), strings.Replace(sample, "to: same", "to: same, updates: {n: 'n + msg.x'}", 1) + "input: {x: {type: int}}\n"} {
		invalid(s)
	}
	for _, pair := range [][2]string{{"version: have", "vlaue: have"}, {", version: have", ""}, {"proto: wire_version, ", ""}, {"current: 10", "current: 256"}, {"versions: {current: 10, base: 9}", ""}, {"type: u32, wire: u32", "type: int, wire: u32"}, {"type: u8, wire: u8", "type: u32, wire: u8"}, {"    timers:", "    timers:" + "\n      retry: {}"}, {"    vars:", "    vars:\n      retry_armed: {type: bool, initial: false}"}, {"  Asker:", "  Asker:\n    symbols: [x]"}, {"round_request", "none"}, {"version: have", "version: msg.refused"}, {"round_answer: {proto: msg.proto, round: msg.round, version: version}", "round_request"}} {
		invalid(strings.Replace(string(rounds), pair[0], pair[1], 1))
	}
	s := sample
	for i := 1; i < 256; i++ {
		s += fmt.Sprintf("  - {name: more%d, on: tick, from: '*', to: same}\n", i)
	}
	invalid(s)
	for _, extra := range []string{"sends: [oops]", "start: [oops]", "cancel: [oops]", "log: {level: Info, text: bad}", "emits: [oops]", "updates: {n: 1}", "to: same", "outcomes_typo: {}"} {
		invalid(strings.Replace(sample, "to: same", "effect: work, outcomes: {ok: {to: same}}, "+extra, 1) + "effects: {work: {outcomes: [ok]}}\n")
	}
}

func TestDomains(t *testing.T) {
	p, err := ParseProtocol("probe.yaml", []byte(strings.Replace(sample, "to: same", "to: same, updates: {n: 'msg.x == 100 ? n - 1 : n'}", 1)+"input: {x: {type: u32}}\n"))
	if err != nil {
		t.Fatal(err)
	}
	if d := p.machines()[0].anyDomain("u32", false); !strings.Contains(d, "99, 100, 101") {
		t.Fatal(d)
	}
}
