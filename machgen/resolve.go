// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package machgen

import (
	"fmt"
	"go/token"
	"maps"
	"slices"
	"strconv"
	"strings"
)

var wireFor = map[string]string{"u8": "u8", "u16": "u16", "u32": "u32", "round": "u64", "seq": "i64", "bool": "bool"}

func checkNames(kind string, names []string, max int, sentinel bool) error {
	if max > 0 && len(names) > max {
		return fmt.Errorf("%s: use at most %d names", kind, max)
	}
	seen := map[string]bool{}
	const keywords = " alignas alignof and and_eq asm auto bitand bitor bool break case catch char char8_t char16_t char32_t class compl concept const consteval constexpr constinit const_cast continue co_await co_return co_yield decltype default delete do double dynamic_cast else enum explicit export extern false float for friend goto if inline int long mutable namespace new noexcept not not_eq nullptr operator or or_eq private protected public register reinterpret_cast requires return short signed sizeof static static_assert static_cast struct switch template this thread_local throw true try typedef typeid typename union unsigned using virtual void volatile wchar_t while xor xor_eq ASSUME AXIOM CASE CHOOSE CONSTANT CONSTANTS DOMAIN ELSE ENABLED EXCEPT EXTENDS FALSE IF IN INSTANCE LET LOCAL MODULE OTHER RECURSIVE SUBSET THEN THEOREM TRUE UNCHANGED UNION VARIABLE VARIABLES WITH BOOLEAN STRING "
	for _, name := range names {
		if !identifier.MatchString(name) || strings.Contains(name, "__") || kind == "machines" && token.Lookup(strings.ToLower(name)).IsKeyword() || strings.Contains(keywords, " "+name+" ") || sentinel && camel(name) == "None" || seen[camel(name)] {
			return fmt.Errorf("%s: rename reserved, invalid or colliding identifier %q", kind, name)
		}
		seen[camel(name)] = true
	}
	return nil
}

func (m *Machine) prepare() error {
	if m.proto != nil {
		if m.StateType != "" || m.InlineCommands {
			return fmt.Errorf("omit legacy state_type and inline_commands")
		}
		if len(m.Symbols) > 0 {
			return fmt.Errorf("symbols must be declared on the protocol")
		}
	}
	if err := checkNames("symbols", m.symbols(), 256, false); err != nil {
		return err
	}
	for _, k := range m.Constants.Keys {
		c := m.Constants.Values[k]
		if c.Number != "" && c.Cpp == "" && c.TLA == "" {
			c.Cpp, c.TLA = c.Number, c.Number
		} else if m.proto != nil || c.Number != "" || !(c.Cpp == "kProtocolVersion" || c.Cpp == "kBaseProtocolVersion") {
			return fmt.Errorf("constant %s: use one numeric value", k)
		}
		if _, err := strconv.ParseUint(c.TLA, 10, 32); err != nil || len(c.TLA) > 1 && c.TLA[0] == '0' {
			return fmt.Errorf("constant %s: use an unsigned 32-bit number", k)
		}
		m.Constants.Set(k, c)
	}
	if m.proto != nil {
		for _, k := range m.proto.msgFields() {
			if m.Input.Has("has_"+k) || strings.HasPrefix(k, "has_") {
				return fmt.Errorf("input has_%s: reserved for message presence", k)
			}
		}
	}
	if m.proto != nil && m.proto.Versions != nil && (m.Constants.Has("current_version") || m.Constants.Has("base_version")) {
		return fmt.Errorf("versions already define current_version and base_version")
	}
	for _, k := range m.Timers.Keys {
		if m.Vars.Has(k+"_armed") || m.Events.Has(k+"_fired") || m.Commands.Has("arm_"+k) || m.Commands.Has("disarm_"+k) {
			return fmt.Errorf("timers: rename %s, generated name in use", k)
		}
	}
	return nil
}

func (m *Machine) expression(src string) (Expr, error) {
	if e, ok := m.resolved[src]; ok {
		return e, nil
	}
	return parseExpr(src)
}

type resolver struct {
	system                           bool
	reads                            *int
	budget                           *int
	m                                *Machine
	active                           map[string]bool
	event                            string
	next, property, initial, derived bool
}

func numeric(t string) bool {
	return t == "" || t == "int" || t == "seq" || t == "round" || t == "u32" || t == "u8" || t == "u16"
}
func compatible(a, b string) bool { return a == b || a == "" && numeric(b) || b == "" && numeric(a) }

var widths = map[string]int{"int": 31, "round": 64, "seq": 63, "u32": 32, "u16": 16, "u8": 8, "": 32}

func (r resolver) check(src, want string) error {
	// Bound operator expansion, including acyclic doubling chains.
	remaining := maxExpressionNodes
	r.budget = &remaining
	e, err := r.m.expression(src)
	if err != nil {
		return err
	}
	got, err := r.infer(e, want)
	if err != nil {
		return fmt.Errorf("%q: %w", src, err)
	}
	if !compatible(got, want) {
		return fmt.Errorf("%q: expected %s, got %s", src, want, got)
	}
	r.m.resolved[src] = e
	return nil
}

const maxExpressionNodes = 4096

func (r resolver) infer(e Expr, want string) (string, error) {
	if r.budget == nil {
		remaining := maxExpressionNodes
		r.budget = &remaining
	}
	*r.budget--
	if *r.budget < 0 {
		return "", fmt.Errorf("expression too large after expansion, simplify the operators")
	}
	m := r.m
	switch x := e.(type) {
	case Bool:
		return "bool", nil
	case Num:
		if !numeric(want) || len(x.Text) > 1 && x.Text[0] == '0' {
			return "", fmt.Errorf("use a decimal %s literal", want)
		}
		if _, err := strconv.ParseUint(x.Text, 10, widths[want]); err != nil {
			return "", fmt.Errorf("literal %s out of range for %s", x.Text, want)
		}
		return "", nil
	case Qual:
		if r.system {
			if role := m.proto.Machines.Values[x.Role]; role != nil {
				if x.Field == "state" {
					return "state", nil
				}
				if v, ok := role.Vars.Values[x.Field]; ok {
					return v.Type, nil
				}
			}
		}
	case Name:
		if r.system {
			if x.Ident == "quiet" {
				return "bool", nil
			}
			for _, role := range m.proto.machines() {
				if role.hasState(x.Ident) {
					return "state", nil
				}
				if c, ok := role.Constants.Values[x.Ident]; ok {
					return r.infer(Num{c.Value()}, want)
				}
			}
		}
		if !r.initial {
			if x.Ident == "state" && !r.derived || m.hasState(x.Ident) {
				return "state", nil
			}
			if v, ok := m.Vars.Values[x.Ident]; ok {
				return v.Type, nil
			}
			if r.property && (x.Ident == "event" || m.Events.Has(x.Ident)) {
				return "event", nil
			}
		}
		if m.hasSymbol(x.Ident) {
			return "sym", nil
		}
		if c, ok := m.Constants.Values[x.Ident]; ok {
			return r.infer(Num{c.Value()}, want)
		}
	case MsgRef:
		if f, ok := m.Input.Values[x.Field]; ok && !r.initial && !r.derived {
			if name, recv := strings.CutPrefix(r.event, "recv_"); recv && m.proto != nil && m.proto.Messages.Has(name) && x.Field != "proto" && m.proto.fieldType(x.Field) != "" && !m.proto.Messages.Values[name].Fields.Has(x.Field) {
				return "", fmt.Errorf("message %s has no field %s", name, x.Field)
			}
			return f.Type, nil
		}
	case NextRef:
		if r.next {
			if x.Field == "state" && r.property {
				return "state", nil
			}
			if v, ok := m.Vars.Values[x.Field]; ok {
				return v.Type, nil
			}
		}
	case Call:
		if o, ok := m.Operators.Values[x.Ident]; ok {
			if r.active[x.Ident] {
				return "", fmt.Errorf("recursive operator %s: remove the cycle", x.Ident)
			}
			r.active[x.Ident] = true
			defer delete(r.active, x.Ident)
			body, err := m.expression(o.Expr)
			if err != nil {
				return "", err
			}
			m.resolved[o.Expr] = body
			return r.infer(body, want)
		}
		if f, ok := m.Externs.Values[x.Ident]; ok && !r.initial && !r.derived && !r.property {
			*r.reads++
			return f.Type, nil
		}
	case Not:
		if t, err := r.infer(x.X, "bool"); err != nil {
			return "", err
		} else if t != "bool" {
			return "", fmt.Errorf("! needs a boolean")
		}
		return "bool", nil
	case Binary:
		arithmetic := x.Op == "+" || x.Op == "-"
		hint := ""
		if arithmetic {
			hint = want
		}
		before := *r.reads
		a, err := r.infer(x.L, hint)
		if err != nil {
			return "", err
		}
		middle := *r.reads
		b, err := r.infer(x.R, a)
		if before != middle && middle != *r.reads && x.Op != "&&" && x.Op != "||" {
			m.ordered[x] = true
		}
		if err != nil {
			return "", err
		}
		if a == "" && b != "" {
			if _, err = r.infer(x.L, b); err != nil {
				return "", err
			}
		}
		if !compatible(a, b) {
			return "", fmt.Errorf("cannot mix %s and %s", a, b)
		}
		if a == "" {
			a = b
		}
		if x.Op == "&&" || x.Op == "||" {
			if a != "bool" {
				return "", fmt.Errorf("boolean operands required")
			}
		} else if x.Op != "==" && x.Op != "!=" && !numeric(a) {
			return "", fmt.Errorf("numeric operands required")
		}
		if arithmetic {
			if a == "" {
				a = want
				if a != "" {
					// Both operands were bare numbers or constants: they
					// take the width the context gives, so check them
					// against it.
					for _, side := range []Expr{x.L, x.R} {
						if _, err := r.infer(side, a); err != nil {
							return "", err
						}
					}
				}
			}
			if a == "" {
				return "", fmt.Errorf("give arithmetic a fixed-width operand")
			}
			if prev, ok := m.arithmetic[x]; ok && prev != a {
				return "", fmt.Errorf("same arithmetic is used with widths %s and %s, use a typed variable", prev, a)
			}
			m.arithmetic[x] = a
			return a, nil
		}
		if numeric(a) && a != "" {
			for _, v := range []Expr{x.L, x.R} {
				if k, ok := v.(Name); ok && m.Constants.Has(k.Ident) && k.Ident != "base_version" && k.Ident != "current_version" && (a == "u8" || a == "u16" || a == "seq" || a == "round") {
					num, _ := strconv.ParseInt(m.Constants.Values[k.Ident].Value(), 10, 64)
					m.domains[a] = append(m.domains[a], num)
				}
				if n, ok := v.(Num); ok {
					num, _ := strconv.ParseInt(n.Text, 10, 64)
					m.domains[a] = append(m.domains[a], num)
				}
			}
		}
		return "bool", nil
	case Ternary:
		if t, err := r.infer(x.Cond, "bool"); err != nil {
			return "", err
		} else if t != "bool" {
			return "", fmt.Errorf("condition must be boolean")
		}
		a, err := r.infer(x.Then, want)
		if err != nil {
			return "", err
		}
		b, err := r.infer(x.Else, want)
		if err != nil {
			return "", err
		}
		if !compatible(a, b) {
			return "", fmt.Errorf("different conditional types %s and %s", a, b)
		}
		if a == "" && b != "" {
			if _, err := r.infer(x.Then, b); err != nil {
				return "", err
			}
			a = b
		}
		if b == "" && a != "" {
			if _, err := r.infer(x.Else, a); err != nil {
				return "", err
			}
		}
		if a == "" {
			a = want
		}
		if a != "" {
			if prev := m.conditional[x]; prev != "" && prev != a {
				return "", fmt.Errorf("conditional has conflicting widths %s and %s", prev, a)
			}
			m.conditional[x] = a
		}
		return a, nil
	}
	return "", fmt.Errorf("unknown or unavailable reference %v", e)
}

func (m *Machine) resolve() error {
	m.resolved = map[string]Expr{}
	m.domains = map[string][]int64{}
	m.ordered = map[Binary]bool{}
	m.arithmetic = map[Binary]string{}
	m.conditional = map[Ternary]string{}
	m.arguments = map[string]string{}
	var transitions []string
	for _, t := range m.Transitions {
		transitions = append(transitions, t.Name)
	}
	for _, group := range []struct {
		name  string
		keys  []string
		limit int
	}{
		{"states", m.States, 256}, {"events", m.Events.Keys, 256}, {"commands", m.Commands.Keys, 256}, {"transitions", transitions, 255}, {"input", m.Input.Keys, 0}, {"vars", m.Vars.Keys, 0}, {"constants", m.Constants.Keys, 0}, {"operators", m.Operators.Keys, 0}, {"derived", m.Derived.Keys, 0}, {"effects and externs", slices.Concat(m.Effects.Keys, m.Externs.Keys), 0}, {"timers", m.Timers.Keys, 0},
	} {
		if err := checkNames(group.name, group.keys, group.limit, group.name == "transitions"); err != nil {
			return err
		}
	}
	if len(m.Events.Keys) == 0 {
		return fmt.Errorf("events: declare at least one event")
	}
	// Say what is wrong with a declared type or property kind before the
	// expressions that depend on it produce a puzzling message.
	for _, d := range []struct {
		what string
		keys []string
		typ  func(string) string
	}{
		{"var", m.Vars.Keys, func(k string) string { return m.Vars.Values[k].Type }},
		{"input", m.Input.Keys, func(k string) string { return m.Input.Values[k].Type }},
		{"extern", m.Externs.Keys, func(k string) string { return m.Externs.Values[k].Type }},
		{"derived", m.Derived.Keys, func(k string) string { return m.Derived.Values[k].Type }},
	} {
		for _, k := range d.keys {
			if _, ok := varTypes[d.typ(k)]; !ok {
				return fmt.Errorf("%s %s: unknown type %q (use %s)", d.what, k, d.typ(k), strings.Join(slices.Sorted(maps.Keys(varTypes)), ", "))
			}
		}
	}
	for _, p := range m.Properties {
		if p.Kind != "invariant" && p.Kind != "step" {
			return fmt.Errorf("property %s: kind is invariant or step, not %q", p.Name, p.Kind)
		}
	}
	for _, k := range m.Effects.Keys {
		out := m.Effects.Values[k].Outcomes
		if len(out) == 0 {
			return fmt.Errorf("effect %s: list the possible outcomes", k)
		}
		if err := checkNames("outcomes", out, 256, false); err != nil {
			return err
		}
	}
	var fields []string
	for _, k := range m.Commands.Keys {
		args := m.Commands.Values[k].Args
		if err := checkNames("arguments", args.Keys, 0, false); err != nil {
			return err
		}
		for _, a := range args.Keys {
			typ := args.Values[a]
			if a == "code" && typ != "code" || camel(a) == "Kind" || typ != "text" && typ != "code" && typ != "bool" && typ != "u32" || typ == "code" && a != "code" || m.arguments[a] != "" && m.arguments[a] != typ {
				return fmt.Errorf("command %s: use a consistent text, code, bool or u32 argument for %s", k, a)
			}
			if _, seen := m.arguments[a]; !seen {
				fields = append(fields, a)
			}
			m.arguments[a] = typ
		}
	}
	if err := checkNames("command fields", fields, 0, false); err != nil {
		return err
	}
	r := resolver{reads: new(int), m: m, active: map[string]bool{}}
	for _, k := range m.Operators.Keys {
		if _, err := r.infer(Call{k}, ""); err != nil {
			return fmt.Errorf("operator %s: %w", k, err)
		}
	}
	for _, k := range m.Vars.Keys {
		v := m.Vars.Values[k]
		r.initial = true
		if v.Type == "sym" && len(m.symbols()) == 0 {
			return fmt.Errorf("var %s: declare symbols", k)
		}
		for _, src := range append([]string{v.Initial}, v.Configured...) {
			if err := r.check(src, v.Type); err != nil {
				return fmt.Errorf("var %s initial: %w", k, err)
			}
		}
		r.initial = false
	}
	for _, k := range m.Input.Keys {
		if m.Input.Values[k].Type == "sym" && len(m.symbols()) == 0 {
			return fmt.Errorf("input %s: declare symbols", k)
		}
	}
	r.derived = true
	for _, k := range m.Derived.Keys {
		d := m.Derived.Values[k]
		if err := r.check(d.Expr, d.Type); err != nil {
			return fmt.Errorf("derived %s: %w", k, err)
		}
	}
	for _, k := range m.Externs.Keys {
		x := m.Externs.Values[k]
		if x.Mirrors != "" && m.Vars.Values[x.Mirrors].Type != x.Type {
			return fmt.Errorf("extern %s: mirrors must name a variable of the same type", k)
		}
		if x.Type == "sym" && len(m.symbols()) == 0 {
			return fmt.Errorf("extern %s: declare symbols", k)
		}
		if x.Model != "" {
			if err := r.check(x.Model, x.Type); err != nil {
				return fmt.Errorf("extern %s: %w", k, err)
			}
		}
	}
	r.derived = false
	for _, t := range m.Transitions {
		r.event = t.On
		if err := r.branch(t.Branch); err != nil {
			return fmt.Errorf("transition %s: %w", t.Name, err)
		}
	}
	r.event = ""
	r.property = true
	for _, p := range m.Properties {
		r.next = p.Kind == "step"
		if err := r.check(p.Expr, "bool"); err != nil {
			return fmt.Errorf("property %s: %w", p.Name, err)
		}
	}
	return nil
}

func (r resolver) branch(b Branch) error {
	m := r.m
	if b.Guard != "" {
		if err := r.check(b.Guard, "bool"); err != nil {
			return fmt.Errorf("guard: %w", err)
		}
	}
	for _, key := range b.Outcomes.Keys {
		list := b.Outcomes.Values[key]
		for _, sub := range list {
			if err := r.branch(sub); err != nil {
				return err
			}
		}
	}
	for _, k := range b.Updates.Keys {
		if err := r.check(b.Updates.Values[k], m.Vars.Values[k].Type); err != nil {
			return fmt.Errorf("updates %s: %w", k, err)
		}
	}
	if b.Log != nil && (!slices.Contains([]string{"Debug", "Info", "Warn", "Error"}, b.Log.Level) || b.Log.Text == "" || strings.ContainsRune(b.Log.Text, 0)) {
		return fmt.Errorf("use a log level (Debug, Info, Warn or Error) and non-empty text without NUL")
	}
	for _, e := range b.Emits {
		for _, a := range m.Commands.Values[e.Command].Args.Keys {
			v := e.Args[a]
			switch m.arguments[a] {
			case "text":
				if strings.ContainsRune(v, 0) {
					return fmt.Errorf("command text cannot contain NUL")
				}
			case "code":
				if err := checkNames("error code", []string{v}, 0, true); err != nil {
					return err
				}
			case "bool", "u32":
				if err := r.check(v, m.arguments[a]); err != nil {
					return err
				}
			}
		}
	}
	if err := m.validateSends("sends", b); err != nil {
		return err
	}
	r.next = true
	for i, s := range b.Sends {
		for _, f := range m.proto.msgFields() {
			src, ok := s.Fields[f]
			if !ok {
				continue
			}
			if err := r.check(src, m.proto.fieldType(f)); err != nil {
				return fmt.Errorf("sends %s.%s: %w", s.Msg, f, err)
			}
		}
		layout, err := m.sendFields(s)
		if err != nil {
			return err
		}
		for _, f := range layout {
			if x, ok := f.Expr.(Ternary); ok {
				m.conditional[x] = f.Type
			}
		}
		b.Sends[i].layout = layout
	}
	return nil
}

// System expressions have qualified variables and no implicit current role.
func (p *Protocol) resolveSystem() error {
	s := p.System
	if s.Network.Lose < 0 || s.Network.Duplicate < 0 || s.Network.Capacity < 0 {
		return fmt.Errorf("system network: use nonnegative budgets")
	}
	if err := checkNames("environment", s.Environment.Keys, 0, false); err != nil {
		return err
	}
	s.expressions = &Machine{proto: p, resolved: map[string]Expr{}, arithmetic: map[Binary]string{}, conditional: map[Ternary]string{}, domains: map[string][]int64{}}
	r := resolver{reads: new(int), m: s.expressions, system: true}
	for _, k := range s.Environment.Keys {
		e := s.Environment.Values[k]
		if e.Budget < 0 || e.Owed && e.When == "" {
			return fmt.Errorf("environment %s: use nonnegative budgets and provide when for owed events", k)
		}
		if e.When != "" {
			if err := r.check(e.When, "bool"); err != nil {
				return fmt.Errorf("environment %s when: %w", k, err)
			}
		}
		for f, src := range e.Fields {
			if err := r.check(src, p.Machines.Values[e.To].Input.Values[f].Type); err != nil {
				return fmt.Errorf("environment %s field %s: %w", k, f, err)
			}
		}
	}
	bounds := []Ordered[int]{s.Bounds}
	var names []string
	for _, prop := range s.Properties {
		names = append(names, prop.Name)
		if err := r.check(prop.Expr, "bool"); err != nil {
			return fmt.Errorf("system property %s: %w", prop.Name, err)
		}
		bounds = append(bounds, prop.Within)
	}
	for _, limits := range bounds {
		for _, key := range limits.Keys {
			role, k, _ := strings.Cut(key, ".")
			m := p.Machines.Values[role]
			if m == nil || !m.Vars.Has(k) || !numeric(m.Vars.Values[k].Type) || limits.Values[key] < 0 {
				return fmt.Errorf("system bounds: specify a numeric Role.variable and a nonnegative limit for %q", key)
			}
		}
	}
	return checkNames("properties", names, 0, false)
}

// Distinct source names can still collide after prefixes, case conversion
// and implicit declarations. Check the package as a whole before printing.
func (p *Protocol) namespace() error {
	var names []string
	names = append(names, "LogLevel", "LogInfo", "LogDebug", "LogWarn", "LogError")
	if len(p.Messages.Keys) > 0 {
		names = append(names, "Msg", "MsgType", "MsgNone")
		for _, k := range p.Messages.Keys {
			names = append(names, "Msg"+camel(k))
		}
	}
	if p.hasWire() {
		names = append(names, "Encode", "Decode", "NewerOffer")
	}
	if len(p.Symbols) > 0 {
		names = append(names, "Sym")
		for _, k := range p.Symbols {
			names = append(names, "Sym"+camel(k))
		}
	}
	for _, m := range p.machines() {
		n := m.Name
		for _, suffix := range []string{"State", "Event", "Transition", "Vars", "Input", "CmdKind", "Cmd", "Step", "Fx", "StepOf", "InitialVars", "InitialState", "TrNone", "Traced", "TraceRecord", "FromMessage"} {
			names = append(names, n+suffix)
		}
		for _, k := range m.States {
			names = append(names, n+k)
		}
		for _, k := range m.Derived.Keys {
			names = append(names, n+camel(k))
		}
		for _, k := range m.Events.Keys {
			names = append(names, n+"Ev"+camel(k))
		}
		for _, k := range m.Commands.Keys {
			names = append(names, n+"Cmd"+camel(k))
		}
		for _, t := range m.Transitions {
			names = append(names, n+"Tr"+camel(t.Name))
		}
		for _, k := range m.Effects.Keys {
			names = append(names, n+camel(k)+"Outcome")
			for _, o := range m.Effects.Values[k].Outcomes {
				names = append(names, n+camel(k)+camel(o))
			}
		}
		seen := map[string]bool{"state": true, "event": true, "msg": true, "next": true}
		for _, k := range slices.Concat(m.States, m.symbols(), m.Constants.Keys, m.Vars.Keys) {
			if seen[k] {
				return fmt.Errorf("machine %s: rename ambiguous name %q", n, k)
			}
			seen[k] = true
		}
		for _, k := range m.Externs.Keys {
			if m.Operators.Has(k) || camel(k) == "Fx" || camel(k) == "Ran" || camel(k) == "Calls" {
				return fmt.Errorf("machine %s: rename ambiguous extern %s", n, k)
			}
		}
		var props []string
		for _, prop := range m.Properties {
			props = append(props, prop.Name)
		}
		if err := checkNames("properties", props, 0, false); err != nil {
			return err
		}
	}
	seen := map[string]bool{}
	for _, k := range names {
		if seen[k] {
			return fmt.Errorf("generated name %s collides: rename one declaration", k)
		}
		seen[k] = true
	}
	return nil
}
