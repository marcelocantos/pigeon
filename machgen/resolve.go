// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package machgen

import (
	"fmt"
	"go/token"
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
		if _, err := strconv.ParseUint(c.TLA, 10, 32); err != nil {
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

func (r resolver) infer(e Expr, want string) (string, error) {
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
	case Name:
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
		a, err := r.infer(x.L, hint)
		if err != nil {
			return "", err
		}
		b, err := r.infer(x.R, a)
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
			}
			if a == "" {
				return "", fmt.Errorf("give arithmetic a fixed-width operand")
			}
			m.arithmetic[x] = a
			return a, nil
		}
		if numeric(a) && a != "" {
			for _, v := range []Expr{x.L, x.R} {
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
		if a == "" {
			a = b
		}
		return a, nil
	}
	return "", fmt.Errorf("unknown or unavailable reference %v", e)
}

func (m *Machine) resolve() error {
	m.resolved = map[string]Expr{}
	m.domains = map[string][]int64{}
	m.arithmetic = map[Binary]string{}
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
	for _, k := range m.Effects.Keys {
		out := m.Effects.Values[k].Outcomes
		if len(out) == 0 {
			return fmt.Errorf("effect %s: list the possible outcomes", k)
		}
		if err := checkNames("outcomes", out, 256, false); err != nil {
			return err
		}
	}
	for _, k := range m.Commands.Keys {
		args := m.Commands.Values[k].Args
		if err := checkNames("arguments", args.Keys, 0, false); err != nil {
			return err
		}
		for _, a := range args.Keys {
			typ := args.Values[a]
			if camel(a) == "Kind" || typ != "text" && typ != "code" && typ != "bool" && typ != "u32" || typ == "code" && a != "code" || m.arguments[a] != "" && m.arguments[a] != typ {
				return fmt.Errorf("command %s: use a consistent text, code, bool or u32 argument for %s", k, a)
			}
			m.arguments[a] = typ
		}
	}
	r := resolver{m: m, active: map[string]bool{}}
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
	for _, list := range b.Outcomes.Values {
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
	if b.Log != nil && (!slices.Contains([]string{"Debug", "Info", "Warn", "Error"}, b.Log.Level) || strings.ContainsRune(b.Log.Text, 0)) {
		return fmt.Errorf("use a valid log level and text without NUL")
	}
	for _, e := range b.Emits {
		for a, v := range e.Args {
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
	for _, s := range b.Sends {
		for f, src := range s.Fields {
			if err := r.check(src, m.proto.fieldType(f)); err != nil {
				return fmt.Errorf("sends %s.%s: %w", s.Msg, f, err)
			}
		}
	}
	return nil
}
