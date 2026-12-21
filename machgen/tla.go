// Copyright 2026 The sqlpipe Authors
// SPDX-License-Identifier: Apache-2.0

package machgen

import (
	"fmt"
	"strings"
)

// The TLA+ output mirrors the C++ output: one pure operator
//
//	<Name>Step(state, v, event, msg, fx)
//
// that returns where the machine goes and which commands it emits. The
// hand-written model (formal/Sync.tla) plays the executor's part: it
// builds `msg`, chooses effect outcomes through `fx`, and gives the
// commands and effects their meaning over row sets. Because both step
// functions come from the same definition, a transition cannot fire in
// the model under a condition the shipped code would refuse, or the
// reverse.

// tlaScope prints expressions for the generated operator, where the
// machine's variables are fields of `v`, the event's facts are fields of
// `msg`, and effect outcomes and externs are fields of `fx`.
type tlaScope struct {
	m *Machine
	// vars is how the machine's variables are named: `v` in the step
	// operator, `<Role>_v` in a system model.
	vars string
	// state is how the machine's state is named.
	state string
}

func newTLAScope(m *Machine) tlaScope { return tlaScope{m: m, vars: "v", state: "state"} }

func (s tlaScope) Name(ident string) (string, error) {
	switch {
	case ident == "state":
		return s.state, nil
	case s.m.Vars.Has(ident):
		return s.vars + "." + ident, nil
	case s.m.hasState(ident):
		return fmt.Sprintf("%q", ident), nil
	case s.m.Constants.Has(ident):
		return s.m.Constants.Values[ident].TLA, nil
	case s.m.hasSymbol(ident):
		return fmt.Sprintf("%q", ident), nil
	}
	return "", fmt.Errorf("unknown name %q", ident)
}

func (s tlaScope) Call(ident string) (string, error) {
	if op, ok := s.m.Operators.Values[ident]; ok {
		e, err := s.m.expression(op.Expr)
		if err != nil {
			return "", err
		}
		text, err := printExpr(e, s)
		if err != nil {
			return "", fmt.Errorf("operator %s: %w", ident, err)
		}
		return "(" + text + ")", nil
	}
	if s.m.Externs.Has(ident) {
		return "fx." + ident, nil
	}
	return "", fmt.Errorf("unknown operator or extern %q", ident)
}

func (s tlaScope) Msg(field string) (string, error) {
	if !s.m.Input.Has(field) {
		return "", fmt.Errorf("unknown input field msg.%s", field)
	}
	return "msg." + field, nil
}

func (tlaScope) Not(x string) string { return "~(" + x + ")" }

func (s tlaScope) Binary(op, l, r string) string {
	tla := map[string]string{"==": "=", "!=": "/=", "&&": "/\\", "||": "\\/"}
	if t, ok := tla[op]; ok {
		op = t
	}
	if s.m != nil && s.m.fault == "tla-ge" && op == ">=" {
		op = ">"
	}
	return "(" + l + " " + op + " " + r + ")"
}

func (tlaScope) Ternary(c, t, e string) string {
	return "(IF " + c + " THEN " + t + " ELSE " + e + ")"
}

func (tlaScope) Bool(v bool) string {
	if v {
		return "TRUE"
	}
	return "FALSE"
}

func (s tlaScope) print(src string) (string, error) {
	e, err := s.m.expression(src)
	if err != nil {
		return "", err
	}
	return printExpr(e, s)
}

func (m *Machine) tlaZero(typ string) string {
	switch typ {
	case "bool":
		return "FALSE"
	case "sym":
		return fmt.Sprintf("%q", m.symbols()[0])
	}
	return "0"
}

func tlaSet(items []string) string {
	quoted := make([]string, len(items))
	for i, s := range items {
		quoted[i] = fmt.Sprintf("%q", s)
	}
	return "{" + strings.Join(quoted, ", ") + "}"
}

// emitTLA returns the model files generated for one machine, keyed by path.
func emitTLA(m *Machine) (map[string]string, error) {
	var b strings.Builder
	scope := newTLAScope(m)
	n := m.Name
	module := n + "Machine"

	fmt.Fprintf(&b, "---- MODULE %s ----\n", module)
	fmt.Fprintf(&b, "\\* The %s session machine as a pure step operator.\n", n)
	fmt.Fprintf(&b, "\\* Generated from machines/%s.yaml by tools/machgen. Do not edit:\n", strings.ToLower(n))
	b.WriteString("\\* change the definition and regenerate. The shipped C++ step function\n")
	b.WriteString("\\* is generated from the same definition.\n\n")
	b.WriteString("EXTENDS Integers, Sequences\n\n")

	fmt.Fprintf(&b, "%sStates == %s\n", n, tlaSet(m.States))
	fmt.Fprintf(&b, "%sInitialState == %q\n\n", n, m.Initial)

	var fields []string
	for _, name := range m.Vars.Keys {
		init, err := scope.print(m.Vars.Values[name].Initial)
		if err != nil {
			return nil, fmt.Errorf("var %s initial: %w", name, err)
		}
		fields = append(fields, fmt.Sprintf("%s |-> %s", name, init))
	}
	fmt.Fprintf(&b, "%sInitialVars == %s\n\n", n, tlaRecord(fields))

	fields = nil
	for _, name := range m.Input.Keys {
		fields = append(fields, fmt.Sprintf("%s |-> %s", name, m.tlaZero(m.Input.Values[name].Type)))
	}
	fmt.Fprintf(&b, "\\* Every input field at its zero value. The model fills in the ones an\n\\* event defines with EXCEPT.\n")
	fmt.Fprintf(&b, "%sNoInput == %s\n\n", n, tlaRecord(fields))

	for _, name := range m.Derived.Keys {
		text, err := scope.print(m.Derived.Values[name].Expr)
		if err != nil {
			return nil, fmt.Errorf("derived %s: %w", name, err)
		}
		fmt.Fprintf(&b, "%s%s(v) == %s\n\n", n, camel(name), text)
	}

	fmt.Fprintf(&b, "%sEvents == %s\n\n", n, tlaSet(m.Events.Keys))
	var names []string
	for _, t := range m.Transitions {
		names = append(names, t.Name)
	}
	fmt.Fprintf(&b, "%sTransitions == %s\n\n", n, tlaSet(names))
	for _, name := range m.Effects.Keys {
		fmt.Fprintf(&b, "%s%sOutcomes == %s\n", n, camel(name), tlaSet(m.Effects.Values[name].Outcomes))
	}
	b.WriteString("\n")

	// leaf writes the record a finished step returns. `ran` lists the
	// effects consulted on the way, in order, so the model can give each
	// its meaning.
	leaf := func(t Transition, br Branch, ran []string) (string, error) {
		next := "state"
		if br.To != "same" {
			next = fmt.Sprintf("%q", br.To)
		}
		vars := "v"
		if len(br.Updates.Keys) > 0 {
			var excepts []string
			for _, name := range br.Updates.Keys {
				text, err := scope.print(br.Updates.Values[name])
				if err != nil {
					return "", fmt.Errorf("transition %s update %s: %w", t.Name, name, err)
				}
				excepts = append(excepts, fmt.Sprintf("!.%s = %s", name, text))
			}
			vars = "[v EXCEPT " + strings.Join(excepts, ", ") + "]"
		}
		var cmds []string
		for _, e := range br.Emits {
			cmds = append(cmds, fmt.Sprintf("%q", e.Command))
		}
		var effects []string
		for _, e := range ran {
			effects = append(effects, fmt.Sprintf("%q", e))
		}
		sends := ""
		if m.hasMessages() {
			text, err := tlaSends(m, t, br, scope)
			if err != nil {
				return "", err
			}
			sends = ", sends |-> <<" + text + ">>"
		}
		if !m.legacy {
			details, err := m.observations(br)
			if err != nil {
				return "", err
			}
			sends += details
		}
		return fmt.Sprintf("[next |-> %s, vars |-> %s, cmds |-> <<%s>>, transition |-> %q, ran |-> <<%s>>%s]",
			next, vars, strings.Join(cmds, ", "), t.Name, strings.Join(effects, ", "), sends), nil
	}

	// node writes one node of a decision tree as an expression.
	var node func(t Transition, br Branch, ran []string, indent string) (string, error)
	node = func(t Transition, br Branch, ran []string, indent string) (string, error) {
		if br.Effect == "" {
			return leaf(t, br, ran)
		}
		ran = append(append([]string(nil), ran...), br.Effect)
		var out strings.Builder
		out.WriteString("CASE ")
		for i, key := range br.Outcomes.Keys {
			if i > 0 {
				out.WriteString("\n" + indent + "  [] ")
			}
			fmt.Fprintf(&out, "fx.%s = %q ->", br.Effect, key)
			branches := br.Outcomes.Values[key]
			in := indent + "       "
			for j, sub := range branches {
				text, err := node(t, sub, ran, in+"  ")
				if err != nil {
					return "", err
				}
				if sub.Guard == "" {
					out.WriteString("\n" + in + text)
					break
				}
				guard, err := scope.print(sub.Guard)
				if err != nil {
					return "", fmt.Errorf("transition %s guard: %w", t.Name, err)
				}
				fmt.Fprintf(&out, "\n%sIF %s THEN\n%s  %s\n%sELSE", in, guard, in, text, in)
				_ = j
			}
		}
		return "(" + out.String() + ")", nil
	}

	b.WriteString("\\* One step. `fx` gives each effect's outcome and each extern's value.\n")
	b.WriteString("\\* The result says where the machine goes (next, vars), which commands it\n")
	b.WriteString("\\* emits in order (cmds), which transition was taken, and which effects\n")
	b.WriteString("\\* were consulted (ran).\n")
	fmt.Fprintf(&b, "%sStep(state, v, event, msg, fx) ==\n", n)
	dropped := "[next |-> state, vars |-> v, cmds |-> <<>>, transition |-> \"none\", ran |-> <<>>]"
	if m.hasMessages() {
		dropped = "[next |-> state, vars |-> v, cmds |-> <<>>, transition |-> \"none\", ran |-> <<>>, sends |-> <<>>]"
	}
	if !m.legacy {
		dropped = strings.TrimSuffix(dropped, "]") + ", args |-> <<>>, log |-> <<>>]"
	}
	for i, event := range m.Events.Keys {
		lead := "  CASE "
		if i > 0 {
			lead = "    [] "
		}
		fmt.Fprintf(&b, "%sevent = %q ->\n", lead, event)
		indent := "        "
		closers := 0
		for _, t := range m.Transitions {
			if t.On != event {
				continue
			}
			var conds []string
			if !t.From.Any {
				conds = append(conds, "state \\in "+tlaSet(t.From.States))
			}
			if t.Guard != "" {
				text, err := scope.print(t.Guard)
				if err != nil {
					return nil, fmt.Errorf("transition %s guard: %w", t.Name, err)
				}
				conds = append(conds, text)
			}
			text, err := node(t, t.Branch, nil, indent+"  ")
			if err != nil {
				return nil, err
			}
			if len(conds) == 0 {
				// Unconditional: nothing after it for this event can fire.
				fmt.Fprintf(&b, "%s%s\n", indent, text)
				closers = -1
				break
			}
			fmt.Fprintf(&b, "%sIF %s THEN\n%s  %s\n%sELSE\n", indent, strings.Join(conds, " /\\ "), indent, text, indent)
			closers++
		}
		if closers >= 0 {
			fmt.Fprintf(&b, "%s%s\n", indent, dropped)
		}
	}
	b.WriteString("\n")
	if err := emitProperties(&b, m); err != nil {
		return nil, err
	}
	b.WriteString("====\n")

	files := map[string]string{"formal/" + module + ".tla": b.String()}
	anyFiles, err := emitAny(m)
	if err != nil {
		return nil, err
	}
	for path, text := range anyFiles {
		files[path] = text
	}
	return files, nil
}

// emitStepTrace returns formal/StepTrace.tla: the check that every step
// recorded from the C++ suite (the module StepRecords, written by
// tests/doctest_main.cpp) is what the TLA+ operator returns for the same
// state, event, facts, outcomes and extern values, and that the suite took
// every transition of every machine apart from those StepUncovered.tla
// names. Both step functions are printed from one definition by two
// printers; this is what holds the printers to each other.
func emitStepTrace(machines []*Machine) string {
	var b strings.Builder
	var modules []string
	for _, m := range machines {
		modules = append(modules, m.Name+"Machine")
	}
	b.WriteString("---- MODULE StepTrace ----\n")
	b.WriteString("\\* Generated by tools/machgen. Do not edit.\n")
	b.WriteString("\\* Each step the C++ suite recorded (StepRecords) against the generated\n")
	b.WriteString("\\* operator, and the transitions the suite never took. Run by\n")
	b.WriteString("\\* scripts/check-traces.sh.\n\n")
	fmt.Fprintf(&b, "EXTENDS %s, StepRecords, StepUncovered, TLC\n\n", strings.Join(modules, ", "))
	b.WriteString("VARIABLE done\n\n")
	b.WriteString("Agrees(got, r) ==\n    /\\ got.next = r.next\n    /\\ got.vars = r.vars\n    /\\ got.cmds = r.cmds\n    /\\ got.transition = r.transition\n")
	if len(machines) > 0 && !machines[0].legacy {
		b.WriteString("    /\\ got.ran = r.ran\n    /\\ got.log = r.log\n    /\\ got.args = r.args\n")
	}
	if len(machines) > 0 && machines[0].hasMessages() {
		b.WriteString("    /\\ got.sends = r.sends\n")
	}
	b.WriteString("\n")
	b.WriteString("Check(machine, got, r) ==\n    Agrees(got, r)\n        \\/ (PrintT(<<\"step disagrees\", machine, \"recorded\", r, \"TLA+ gives\", got>>) /\\ FALSE)\n\n")
	b.WriteString("Covered(machine, all, records, excused) ==\n    LET missed == all \\ ({records[i].transition : i \\in DOMAIN records} \\cup excused)\n        stale == excused \\cap {records[i].transition : i \\in DOMAIN records}\n    IN /\\ missed = {} \\/ (PrintT(<<\"never taken by the suite\", machine, missed>>) /\\ FALSE)\n       /\\ stale = {} \\/ (PrintT(<<\"excused in StepUncovered.tla but taken\", machine, stale>>) /\\ FALSE)\n\n")
	for _, m := range machines {
		n := m.Name
		fmt.Fprintf(&b, "ASSUME \\A i \\in DOMAIN %sRecords :\n    LET r == %sRecords[i]\n    IN Check(%q, %sStep(r.state, r.v, r.event, r.msg, r.fx), r)\n", n, n, n, n)
		fmt.Fprintf(&b, "ASSUME Covered(%q, %sTransitions, %sRecords, %sUncovered)\n\n", n, n, n, n)
	}
	b.WriteString("Init == done = TRUE\nNext == UNCHANGED done\n\n====\n")
	return b.String()
}

// tlaPropScope prints a property of the machine (see Property). An
// invariant is an operator of (state, v); a step property is one of
// (state, v, event, msg, next, nv), where next and nv are the state and
// variables after the step.
type tlaPropScope struct {
	tlaScope
	step bool
}

func (s tlaPropScope) Name(ident string) (string, error) {
	if s.step {
		if ident == "event" {
			return "event", nil
		}
		if s.m.Events.Has(ident) {
			return fmt.Sprintf("%q", ident), nil
		}
	}
	return s.tlaScope.Name(ident)
}

func (s tlaPropScope) Msg(field string) (string, error) {
	if !s.step {
		return "", fmt.Errorf("an invariant cannot read msg.%s: there is no message", field)
	}
	return s.tlaScope.Msg(field)
}

func (s tlaPropScope) Call(ident string) (string, error) {
	op, ok := s.m.Operators.Values[ident]
	if !ok {
		return "", fmt.Errorf("a property cannot call %s(): only operators", ident)
	}
	text, err := s.print(op.Expr)
	if err != nil {
		return "", fmt.Errorf("operator %s: %w", ident, err)
	}
	return "(" + text + ")", nil
}

func (s tlaPropScope) Next(field string) (string, error) {
	switch {
	case !s.step:
		return "", fmt.Errorf("an invariant cannot read next.%s: there is no step", field)
	case field == "state":
		return "next", nil
	case s.m.Vars.Has(field):
		return "nv." + field, nil
	}
	return "", fmt.Errorf("unknown next.%s", field)
}

func (s tlaPropScope) print(src string) (string, error) {
	e, err := s.m.expression(src)
	if err != nil {
		return "", err
	}
	return printExpr(e, s)
}

// emitProperties writes the machine's properties as operators, for
// <Name>Machine.tla.
func emitProperties(b *strings.Builder, m *Machine) error {
	if len(m.Properties) == 0 {
		return nil
	}
	b.WriteString("\\* The machine's own properties (machines/" + strings.ToLower(m.Name) + ".yaml, `properties:`).\n")
	b.WriteString("\\* Checked in " + m.Name + "Any.tla against an environment that does anything.\n")
	for _, prop := range m.Properties {
		text, err := (tlaPropScope{newTLAScope(m), prop.Kind == "step"}).print(prop.Expr)
		if err != nil {
			return fmt.Errorf("property %s: %w", prop.Name, err)
		}
		for _, line := range wrapWords(prop.Desc, 74) {
			b.WriteString("\\* " + line + "\n")
		}
		if prop.Kind == "step" {
			fmt.Fprintf(b, "%sStepProp_%s(state, v, event, msg, next, nv) ==\n    %s\n\n", m.Name, prop.Name, text)
		} else {
			fmt.Fprintf(b, "%sInv_%s(state, v) ==\n    %s\n\n", m.Name, prop.Name, text)
		}
	}
	return nil
}

func wrapWords(text string, width int) []string {
	var lines []string
	line := ""
	for _, word := range strings.Fields(text) {
		if line != "" && len(line)+1+len(word) > width {
			lines = append(lines, line)
			line = ""
		}
		if line != "" {
			line += " "
		}
		line += word
	}
	if line != "" {
		lines = append(lines, line)
	}
	return lines
}

// eventUses is what the transitions on one event can read: facts about
// the message, externs, and effect outcomes.
type eventUses struct {
	fields, externs, effects map[string]bool
}

func (m *Machine) usesOf(event string) (eventUses, error) {
	u := eventUses{map[string]bool{}, map[string]bool{}, map[string]bool{}}
	var walkExpr func(src string) error
	var walk func(e Expr) error
	walk = func(e Expr) error {
		switch e := e.(type) {
		case MsgRef:
			u.fields[e.Field] = true
		case Call:
			if op, ok := m.Operators.Values[e.Ident]; ok {
				return walkExpr(op.Expr)
			}
			u.externs[e.Ident] = true
		case Not:
			return walk(e.X)
		case Binary:
			if err := walk(e.L); err != nil {
				return err
			}
			return walk(e.R)
		case Ternary:
			for _, x := range []Expr{e.Cond, e.Then, e.Else} {
				if err := walk(x); err != nil {
					return err
				}
			}
		}
		return nil
	}
	walkExpr = func(src string) error {
		if src == "" {
			return nil
		}
		e, err := m.expression(src)
		if err != nil {
			return err
		}
		return walk(e)
	}
	var walkBranch func(b Branch) error
	walkBranch = func(b Branch) error {
		if err := walkExpr(b.Guard); err != nil {
			return err
		}
		for _, name := range b.Updates.Keys {
			if err := walkExpr(b.Updates.Values[name]); err != nil {
				return err
			}
		}
		for _, send := range b.Sends {
			for _, src := range send.Fields {
				if err := walkExpr(src); err != nil {
					return err
				}
			}
		}
		if b.Effect != "" {
			u.effects[b.Effect] = true
		}
		for _, outcome := range b.Outcomes.Keys {
			for _, sub := range b.Outcomes.Values[outcome] {
				if err := walkBranch(sub); err != nil {
					return err
				}
			}
		}
		return nil
	}
	for _, t := range m.Transitions {
		if t.On != event {
			continue
		}
		if err := walkBranch(t.Branch); err != nil {
			return u, err
		}
	}
	// A step property may read a fact no transition on this event does.
	for _, prop := range m.Properties {
		if prop.Kind == "step" {
			if err := walkExpr(prop.Expr); err != nil {
				return u, err
			}
		}
	}
	// A property names operators, never externs.
	for name := range u.externs {
		if !m.Externs.Has(name) {
			delete(u.externs, name)
		}
	}
	return u, nil
}

// anyDomain is the set of values the any-environment model tries for a
// value of a definition type: few, and on both sides of every comparison
// the definitions make.
func (m *Machine) anyDomain(typ string, nonzero bool) string {
	if !m.legacy && numeric(typ) {
		return "{" + strings.ReplaceAll(goInts(m.randomDomain(typ, nonzero)), "-1", "(0 - 1)") + "}"
	}
	switch typ {
	case "bool":
		return "BOOLEAN"
	case "sym":
		return tlaSet(m.symbols())
	case "seq":
		return "(0 - 1)..2"
	case "round":
		if nonzero {
			return "1..2"
		}
		return "0..2"
	case "u32":
		// 0 (a sender that predates the field), each named constant, and
		// the value after it.
		values := []string{"0"}
		for _, name := range m.Constants.Keys {
			c := m.Constants.Values[name].TLA
			values = append(values, c, "("+c+" + 1)")
		}
		return "{" + strings.Join(values, ", ") + "}"
	}
	if nonzero {
		return "1..2"
	}
	return "0..2"
}

// emitAny returns formal/<Name>Any.tla and its configuration: the machine
// alone, against an environment that picks every event, every fact the
// event's transitions read and every outcome and extern value they
// consult. The machine's properties must hold whatever it picks.
func emitAny(m *Machine) (map[string]string, error) {
	if len(m.Properties) == 0 {
		return nil, nil
	}
	n := m.Name
	scope := newTLAScope(m)
	var b strings.Builder
	fmt.Fprintf(&b, "---- MODULE %sAny ----\n", n)
	fmt.Fprintf(&b, "\\* Generated from machines/%s.yaml by tools/machgen. Do not edit.\n", strings.ToLower(n))
	if !m.legacy {
		b.WriteString("\\* Bounded exploration. See the protocol page for domains and limits.\n\n")
	} else {
		fmt.Fprintf(&b, "\\*\n\\* The %s machine alone, against an environment that does anything: it\n", n)
		b.WriteString("\\* picks every event, every fact about the message that the event's\n")
		b.WriteString("\\* transitions read, and every effect outcome and extern value they\n")
		b.WriteString("\\* consult. The machine's own properties must hold whatever it picks, so\n")
		b.WriteString("\\* they hold of the shipped code under every executor and every peer.\n")
		b.WriteString("\\* Values are tried from small sets: a sequence from -1 to 2, a round id\n")
		b.WriteString("\\* from 0 to 2, a version from 0, the named versions and the one after\n")
		b.WriteString("\\* each. An extern that mirrors a variable returns that variable.\n\n")
	}
	fmt.Fprintf(&b, "EXTENDS %sMachine, TLC\n\nVARIABLES state, v\n\nvars == <<state, v>>\n\n", n)

	// Init: the initial variables, with every configured alternative.
	initial := n + "InitialVars"
	var binders []string
	var excepts []string
	for _, name := range m.Vars.Keys {
		configured := m.Vars.Values[name].Configured
		if len(configured) == 0 {
			continue
		}
		var values []string
		for _, src := range configured {
			text, err := scope.print(src)
			if err != nil {
				return nil, fmt.Errorf("var %s configured: %w", name, err)
			}
			values = append(values, text)
		}
		binders = append(binders, fmt.Sprintf("c_%s \\in {%s}", name, strings.Join(values, ", ")))
		excepts = append(excepts, fmt.Sprintf("!.%s = c_%s", name, name))
	}
	fmt.Fprintf(&b, "Init ==\n    /\\ state = %sInitialState\n", n)
	if len(binders) == 0 {
		fmt.Fprintf(&b, "    /\\ v = %s\n\n", initial)
	} else {
		fmt.Fprintf(&b, "    /\\ \\E %s :\n        v = [%s EXCEPT %s]\n\n", strings.Join(binders, ", "), initial, strings.Join(excepts, ", "))
	}

	// What an effect or extern returns when the step does not consult it.
	var base []string
	for _, name := range m.Effects.Keys {
		base = append(base, fmt.Sprintf("%s |-> %q", name, m.Effects.Values[name].Outcomes[0]))
	}
	for _, name := range m.Externs.Keys {
		x := m.Externs.Values[name]
		value := m.tlaZero(x.Type)
		if x.Mirrors != "" {
			value = "v." + x.Mirrors
		} else if x.Nonzero {
			value = "1"
		}
		base = append(base, fmt.Sprintf("%s |-> %s", name, value))
	}
	fmt.Fprintf(&b, "Base == %s\n\n", tlaRecord(base))

	b.WriteString("\\* One step, and what every step must satisfy.\n")
	b.WriteString("Take(event, msg, fx) ==\n")
	fmt.Fprintf(&b, "    LET step == %sStep(state, v, event, msg, fx) IN\n", n)
	for _, prop := range m.Properties {
		if prop.Kind != "step" {
			continue
		}
		fmt.Fprintf(&b, "    /\\ Assert(%sStepProp_%s(state, v, event, msg, step.next, step.vars),\n", n, prop.Name)
		fmt.Fprintf(&b, "              <<\"step property %s fails\", state, v, event, msg, fx, step>>)\n", prop.Name)
	}
	b.WriteString("    /\\ state' = step.next\n    /\\ v' = step.vars\n\n")

	b.WriteString("Next ==\n")
	for _, event := range m.Events.Keys {
		u, err := m.usesOf(event)
		if err != nil {
			return nil, err
		}
		var bind, msgEx, fxEx []string
		for _, name := range m.Input.Keys {
			if u.fields[name] {
				bind = append(bind, fmt.Sprintf("m_%s \\in %s", name, m.anyDomain(m.Input.Values[name].Type, false)))
				msgEx = append(msgEx, fmt.Sprintf("!.%s = m_%s", name, name))
			}
		}
		for _, name := range m.Effects.Keys {
			if u.effects[name] {
				bind = append(bind, fmt.Sprintf("o_%s \\in %s%sOutcomes", name, n, camel(name)))
				fxEx = append(fxEx, fmt.Sprintf("!.%s = o_%s", name, name))
			}
		}
		for _, name := range m.Externs.Keys {
			x := m.Externs.Values[name]
			if u.externs[name] && x.Mirrors == "" {
				bind = append(bind, fmt.Sprintf("x_%s \\in %s", name, m.anyDomain(x.Type, x.Nonzero)))
				fxEx = append(fxEx, fmt.Sprintf("!.%s = x_%s", name, name))
			}
		}
		msg := n + "NoInput"
		if len(msgEx) > 0 {
			msg = fmt.Sprintf("[%sNoInput EXCEPT %s]", n, strings.Join(msgEx, ", "))
		}
		fx := "Base"
		if len(fxEx) > 0 {
			fx = fmt.Sprintf("[Base EXCEPT %s]", strings.Join(fxEx, ", "))
		}
		if len(bind) == 0 {
			fmt.Fprintf(&b, "    \\/ Take(%q, %s, %s)\n", event, msg, fx)
		} else {
			fmt.Fprintf(&b, "    \\/ \\E %s :\n         Take(%q, %s,\n              %s)\n", strings.Join(bind, ", "), event, msg, fx)
		}
	}
	b.WriteString("\nSpec == Init /\\ [][Next]_vars\n\n")

	// A counter the environment can push up for ever is cut off.
	var bounds []string
	for _, name := range m.Vars.Keys {
		if typ := m.Vars.Values[name].Type; !m.legacy && numeric(typ) {
			bounds = append(bounds, fmt.Sprintf("v.%s \\in (0 - %d)..%d", name, m.bound(typ), m.bound(typ)))
		} else if typ == "int" {
			bounds = append(bounds, fmt.Sprintf("v.%s <= 3", name))
		}
	}
	if len(bounds) > 0 {
		fmt.Fprintf(&b, "\\* A counter the environment can push up for ever is followed this far.\nBounded == %s\n\n", strings.Join(bounds, " /\\ "))
	}
	var cfg strings.Builder
	fmt.Fprintf(&cfg, "\\* Generated by tools/machgen. The %s machine's own properties against\n\\* any environment (%sAny.tla).\nSPECIFICATION Spec\n", n, n)
	if len(bounds) > 0 {
		cfg.WriteString("\nCONSTRAINT Bounded\n")
	}
	first := true
	for _, prop := range m.Properties {
		if prop.Kind != "invariant" {
			continue
		}
		fmt.Fprintf(&b, "Inv_%s == %sInv_%s(state, v)\n", prop.Name, n, prop.Name)
		if first {
			cfg.WriteString("\nINVARIANTS\n")
			first = false
		}
		fmt.Fprintf(&cfg, "    Inv_%s\n", prop.Name)
	}
	b.WriteString("\n====\n")
	return map[string]string{
		"formal/" + n + "Any.tla": b.String(),
		"formal/" + n + "Any.cfg": cfg.String(),
	}, nil
}

// tlaSendScope prints a send's field values: `next.<var>` is the variable
// after the step's updates.
type tlaSendScope struct {
	tlaScope
	updates map[string]string
}

func (s tlaSendScope) Next(field string) (string, error) {
	if text, ok := s.updates[field]; ok {
		return text, nil
	}
	if s.m.Vars.Has(field) {
		return s.vars + "." + field, nil
	}
	return "", fmt.Errorf("unknown next.%s", field)
}

// tlaSends prints a leaf's sends as records with every message field.
func tlaSends(m *Machine, t Transition, br Branch, scope tlaScope) (string, error) {
	updates := map[string]string{}
	for _, name := range br.Updates.Keys {
		text, err := scope.print(br.Updates.Values[name])
		if err != nil {
			return "", err
		}
		updates[name] = text
	}
	ss := tlaSendScope{scope, updates}
	var out []string
	for _, send := range br.Sends {
		fields, err := m.sendFields(send)
		if err != nil {
			return "", fmt.Errorf("transition %s send %s: %w", t.Name, send.Msg, err)
		}
		parts := []string{fmt.Sprintf("type |-> %q", send.Msg)}
		for _, f := range fields {
			text, err := printExpr(f.Expr, ss)
			if err != nil {
				return "", fmt.Errorf("transition %s send %s.%s: %w", t.Name, send.Msg, f.Name, err)
			}
			parts = append(parts, f.Name+" |-> "+text)
		}
		out = append(out, "["+strings.Join(parts, ", ")+"]")
	}
	return strings.Join(out, ", "), nil
}

// tlaRecord prints a record of the given `name |-> value` fields. TLA+ has
// no empty record, so one with nothing in it gets a field nobody reads.
func tlaRecord(fields []string) string {
	if len(fields) == 0 {
		return "[none |-> 0]"
	}
	return "[" + strings.Join(fields, ", ") + "]"
}
