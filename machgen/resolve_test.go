// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package machgen

import (
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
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
	for _, s := range []string{"gaurd: false", "guard: ''", "guard: msg.", "guard: next.", "guard: Probe.", "sends: [oops]", "guard: n", "updates: {n: true}", "log: {level: Info, text: \"\\0bad\"}"} {
		invalid(strings.Replace(sample, "to: same", "to: same, "+s, 1))
	}
	for _, s := range []string{
		"reject_unhandled: maybe", "commands: {a: {args: {row_id: u32}}, b: {args: {rowId: u32}}}", "input: {x: {type: sym}}", "input: {foo_bar: {type: bool}, foo__bar: {type: bool}}",
		"operators: {a: {expr: 'b()'}, b: {expr: 'a()'}}", "effects: {work: {outcomes: []}}",
		"constants: {limit: {cpp: '4', tla: '5'}}", "input: {x: {type: int, unexpected: 1}}", "timers: {retry: {}}\ninput: {x: null}",
	} {
		invalid(sample + s + "\n")
	}
	for _, s := range []string{"name: P\nmachines: {}", "name: P\nmachines: {A: null}", strings.ReplaceAll(sample, "tick", "class"), strings.ReplaceAll(sample, "again", "none"), strings.ReplaceAll(sample, "Probe", "../other"), strings.Replace(sample, "to: same", "to: same, updates: {n: 'n + msg.x'}", 1) + "input: {x: {type: int}}\n"} {
		invalid(s)
	}
	for _, pair := range [][2]string{{"version: have", "vlaue: have"}, {", version: have", ""}, {"proto: wire_version, ", ""}, {"current: 10", "current: 256"}, {"versions: {current: 10, base: 9}", ""}, {"type: u32, wire: u32", "type: int, wire: u32"}, {"type: u8, wire: u8", "type: u32, wire: u8"}, {"    timers:", "    timers:" + "\n      retry: {}"}, {"    vars:", "    vars:\n      retry_armed: {type: bool, initial: false}"}, {"  Asker:", "  Asker:\n    symbols: [x]"}, {"round_request", "none"}, {"version: have", "version: msg.refused"}, {"round_answer: {proto: msg.proto, round: msg.round, version: version}", "round_request"},
		{"kind: step\n        expr: 'next.have >= have'", "kind: stepp\n        expr: 'next.have >= have'"},
		{"have: {type: u32,", "have: {type: u33,"},
		{"have: {type: u32,", "have: {type: boolean,"},
		{"emits: [apply_rows]", "emits: [apply_rows]\n        log: {level: Info}"},
		{"initial: current_version\n        configured: [current_version, base_version]\n        desc: the newest", "initial: 'current_version + 1000'\n        desc: the newest"},
		{"initial: current_version\n        configured: [current_version, base_version]\n        desc: the newest", "initial: '256 + 1'\n        desc: the newest"},
		{"      - name: retry_not_asking\n", "      - name: retry_dup\n        on: retry_fired\n        from: [Asking]\n        to: Asking\n      - name: retry_not_asking\n"},
		{"      budget: 2\n", "      budget: 2\n      fields: {version: 3}\n"},
		{"guard: 'msg.version <= have'", "guard: '" + strings.Repeat("(", 500000) + "true" + strings.Repeat(")", 500000) + "'"},
		{"guard: 'msg.version <= have'", "guard: '" + strings.Repeat("!", 500000) + "true'"}} {
		invalid(strings.Replace(string(rounds), pair[0], pair[1], 1))
	}
	// The message names what is wrong, not a symptom of it.
	for _, c := range [][3]string{
		{"version: have}}]\n        start: [retry]\n        desc: >-\n          On a reconnect", "vlaue: have}}]\n        start: [retry]\n        desc: >-\n          On a reconnect", `"vlaue"`},
		{"kind: step\n        expr: 'next.have >= have'", "kind: stepp\n        expr: 'next.have >= have'", `"stepp"`},
		{"have: {type: u32,", "have: {type: u33,", `"u33"`},
		{"      budget: 2\n", "      budget: 2\n      fields: {version: 3}\n", "msg.version"},
	} {
		_, err := ParseProtocol("bad.yaml", []byte(strings.Replace(string(rounds), c[0], c[1], 1)))
		if err == nil || !strings.Contains(err.Error(), c[2]) || strings.Contains(err.Error(), "sends: sends:") {
			t.Errorf("diagnostic %v should mention %s", err, c[2])
		}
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

func TestSurvivorRatchet(t *testing.T) {
	path := t.TempDir() + "/empty"
	if err := checkSurvivors(path, []string{"new fault"}); err == nil {
		t.Fatal("new survivor allowed")
	}
}

func TestGeneratedEdges(t *testing.T) {
	const spec = `name: Edges
machines:
  Source:
    states: [Ready]
    initial: Ready
    vars:
      n: {type: u32, initial: 0}
      old: {type: u32, initial: 0}
      delta: {type: u32, initial: 0}
      signed_count: {type: int, initial: 2147483647}
      schema: {type: u32, initial: 4294967295}
    externs: {fresh: {type: u32}, second: {type: u32}}
    events:
      tick:
        desc: |
          Line one
          Line two
    commands: {report: {args: {text: text, value: u32}}}
    operators: {take: {expr: 'fresh()'}}
    transitions:
      - name: update
        on: tick
        from: '*'
        to: same
        updates: {delta: 'take() - second()', n: 'take()', old: 'n - 1', signed_count: 'signed_count + 1', schema: 'schema + 1'}
        emits: [{report: {text: "\x01A", value: 'fresh()'}}]
        log: {level: Info, text: "\x01A"}
        sends: [{number: {value: 'take()', valid: true}}]
  Sink:
    states: [Ready]
    initial: Ready
    transitions: [{name: receive, on: recv_number, from: '*', to: same}]
messages:
  number:
    tag: 1
    from: Source
    to: Sink
    fields: {value: {type: u32, wire: u32}, valid: {type: bool, wire: bool}}
`
	p, err := ParseProtocol("edges.yaml", []byte(spec))
	if err != nil {
		t.Fatal(err)
	}
	files, err := Generate(p, Options{})
	if err != nil {
		t.Fatal(err)
	}
	dir := t.TempDir()
	files["go/edges/edges_test.go"] = `package edges
import "testing"
type counter uint32
func(c *counter)Second()uint32{*c++;return uint32(*c)}
func(c *counter)Fresh()uint32{*c++;return uint32(*c)}
func TestStep(t *testing.T){
 var c counter
 step:=SourceStepOf(SourceInitialState,SourceInitialVars(),SourceEvTick,SourceInput{},&c)
 if c!=2||step.Vars.Delta!=0||step.Vars.N!=1||step.Vars.Old!=0||step.Sends[0].Value!=1||step.Cmds[0].Value!=1||step.Log!="\x01A"||step.Cmds[0].Text!=step.Log{t.Fatal(step)}
 m,ok:=Decode([]byte{1,255,255,255,255,1})
 if !ok||step.Vars.SignedCount!=2147483647||step.Vars.Schema!=4294967295||m.Value!=step.Vars.Schema{t.Fatal(step,m)}
 if _,ok:=Decode([]byte{1,1,0,0,0,2});ok{t.Fatal("bad bool")}
}
`
	files["cpp/test.cpp"] = `#include "edges.hpp"
#include <cassert>
using namespace edges;
using namespace edges::machine;
int main(){
 struct { unsigned n=0; unsigned fresh(){return ++n;} unsigned second(){return ++n;} } fx;
 auto s=source_step(source_initial_state,{},SourceEvent::tick,{},fx);
 assert(fx.n==2 && s.vars.delta==0 && s.vars.n==1 && s.vars.old==0 && s.sends[0].value==1 && s.cmds[0].value==1);
 assert(std::string(s.log)=="\001A" && std::string(s.cmds[0].text)==s.log);
 const std::uint8_t max[]={1,255,255,255,255,1};
 auto m=decode(max,sizeof max);
 assert(m && s.vars.signed_count==2147483647 && s.vars.schema==4294967295 && m->value==s.vars.schema);
 const std::uint8_t invalid[]={1,1,0,0,0,2};
 assert(!decode(invalid,sizeof invalid));
}
`
	if err := WriteOrCheck(dir, files, false); err != nil {
		t.Fatal(err)
	}
	for _, cmd := range []*exec.Cmd{exec.Command("go", "test", "go/edges/edges.go", "go/edges/edges_test.go"), exec.Command("c++", "-std=c++20", "cpp/test.cpp", "-o", "probe"), exec.Command(filepath.Join(dir, "probe"))} {
		cmd.Dir = dir
		if out, err := cmd.CombinedOutput(); err != nil {
			t.Fatalf("%v: %s", err, out)
		}
	}
}

func TestUnknownFaultIsRefused(t *testing.T) {
	p, err := ParseProtocol("probe.yaml", []byte(sample))
	if err != nil {
		t.Fatal(err)
	}
	if _, err := Generate(p, Options{Fault: "cpp-lee"}); err == nil || !strings.Contains(err.Error(), "cpp-lee") {
		t.Errorf("a misspelt fault was accepted: %v", err)
	}
	for _, f := range knownFaults {
		if _, err := Generate(p, Options{Fault: f}); err != nil {
			t.Errorf("fault %s: %v", f, err)
		}
	}
}
