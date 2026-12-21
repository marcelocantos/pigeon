// Copyright 2026 The sqlpipe Authors
// SPDX-License-Identifier: Apache-2.0

package machgen

import (
	"fmt"
	"sort"

	"gopkg.in/yaml.v3"
)

// Ordered is a YAML mapping that keeps the order its keys were written in,
// so generated code follows the definition file.
type Ordered[T any] struct {
	Keys   []string
	Values map[string]T
}

func (o *Ordered[T]) UnmarshalYAML(node *yaml.Node) error {
	if node.Kind != yaml.MappingNode {
		return fmt.Errorf("line %d: expected a mapping", node.Line)
	}
	o.Values = map[string]T{}
	for i := 0; i+1 < len(node.Content); i += 2 {
		key := node.Content[i].Value
		var value T
		if err := node.Content[i+1].Decode(&value); err != nil {
			return fmt.Errorf("%s: %w", key, err)
		}
		if _, dup := o.Values[key]; dup {
			return fmt.Errorf("line %d: %q defined twice", node.Content[i].Line, key)
		}
		o.Keys = append(o.Keys, key)
		o.Values[key] = value
	}
	return nil
}

// Set adds a key at the end, or replaces its value.
func (o *Ordered[T]) Set(key string, value T) {
	if o.Values == nil {
		o.Values = map[string]T{}
	}
	if _, ok := o.Values[key]; !ok {
		o.Keys = append(o.Keys, key)
	}
	o.Values[key] = value
}

func (o Ordered[T]) Has(key string) bool {
	_, ok := o.Values[key]
	return ok
}

// Machine is one session machine as written in machines/<name>.yaml.
type Machine struct {
	Name      string `yaml:"name"`
	StateType string `yaml:"state_type"`
	// OwnStateType is set when the definition names no existing C++ enum
	// and the generator emits one.
	OwnStateType bool `yaml:"-"`
	// RejectUnhandled leaves unmatched events at transition none. The
	// executor must report the refusal instead of treating it as a step.
	RejectUnhandled bool `yaml:"reject_unhandled"`
	// InlineCommands derives a fixed capacity from the longest leaf's
	// command list, for executors that cannot allocate during a step.
	InlineCommands bool               `yaml:"inline_commands"`
	States         []string           `yaml:"states"`
	Initial        string             `yaml:"initial"`
	Constants      Ordered[Constant]  `yaml:"constants"`
	Vars           Ordered[Var]       `yaml:"vars"`
	Input          Ordered[Field]     `yaml:"input"`
	Operators      Ordered[Operator]  `yaml:"operators"`
	Derived        Ordered[Derived]   `yaml:"derived"`
	Externs        Ordered[Field]     `yaml:"externs"`
	Effects        Ordered[Effect]    `yaml:"effects"`
	Commands       Ordered[Command]   `yaml:"commands"`
	Events         Ordered[Described] `yaml:"events"`
	Transitions    []Transition       `yaml:"transitions"`
	Properties     []Property         `yaml:"properties"`
	// Timers are sugar: each becomes a variable <t>_armed, commands
	// arm_<t> and disarm_<t>, and an event <t>_fired (see desugar).
	Timers Ordered[Described] `yaml:"timers"`
	// Symbols are the values of type sym: names compared for equality.
	// The first is the type's zero value.
	Symbols []string `yaml:"symbols"`
	Desc    string   `yaml:"desc"`
	// proto is the protocol this machine is a role of, or nil for a
	// machine defined in a file of its own (sqlpipe's machines/*.yaml).
	proto       *Protocol
	legacy      bool
	fault       string
	ordered     map[Binary]bool
	arithmetic  map[Binary]string
	conditional map[Ternary]string
	resolved    map[string]Expr
	domains     map[string][]int64
	arguments   map[string]string
}

// Property is something the machine must do whatever its environment
// does: an invariant over its state and variables, or a condition on
// every step. machgen prints it as a TLA+ operator and checks it in
// formal/<Name>Any.tla, where the environment picks every event, every
// fact about the message and every effect outcome.
//
// An invariant may name `state`, the variables, state names and
// constants. A step property may also name `event` and event names, the
// message's facts (`msg.<field>`), and the machine after the step
// (`next.state`, `next.<var>`).
type Property struct {
	Name string `yaml:"name"`
	Kind string `yaml:"kind"`
	Expr string `yaml:"expr"`
	Desc string `yaml:"desc"`
	// Within, on a system's settles property, says how far each counter
	// goes before the system has come to rest: `Role.var: n`. A system
	// that passes one does not settle.
	Within Ordered[int] `yaml:"within"`
}

type Described struct {
	Desc string `yaml:"desc"`
}

type Constant struct {
	Number string `yaml:"value"`
	Cpp    string `yaml:"cpp"`
	TLA    string `yaml:"tla"`
	Desc   string `yaml:"desc"`
}

// Value is the constant as a number, for the languages that are given
// the number rather than a name of their own for it.
func (c Constant) Value() string { return c.TLA }

type Var struct {
	Type    string `yaml:"type"`
	Initial string `yaml:"initial"`
	// Configured lists the values the executor may give the variable
	// before the machine's first step (ReplicaConfig::protocol_version,
	// say). The any-environment model starts from each.
	Configured []string `yaml:"configured"`
	Desc       string   `yaml:"desc"`
}

type Field struct {
	Type string `yaml:"type"`
	// Mirrors, on an extern, names the variable whose stored copy it
	// reads: the any-environment model gives it that variable's value.
	Mirrors string `yaml:"mirrors"`
	// Nonzero, on an extern, says it never returns 0.
	Nonzero bool `yaml:"nonzero"`
	// Model, on an extern, is the value a system model gives it, written
	// over the machine's variables (`round + 1`). The any-environment
	// model still tries every value.
	Model string `yaml:"model"`
	Desc  string `yaml:"desc"`
}

type Operator struct {
	Expr string `yaml:"expr"`
	Desc string `yaml:"desc"`
}

// Derived is a value computed from the variables after a step, for the
// executor to read.
type Derived struct {
	Type string `yaml:"type"`
	Expr string `yaml:"expr"`
	Desc string `yaml:"desc"`
}

type Effect struct {
	Outcomes []string `yaml:"outcomes"`
	Desc     string   `yaml:"desc"`
}

type Arguments struct{ Ordered[string] }

func (a *Arguments) UnmarshalYAML(n *yaml.Node) error {
	if n.Kind == yaml.MappingNode {
		return a.Ordered.UnmarshalYAML(n)
	}
	var list []string
	if err := n.Decode(&list); err != nil {
		return err
	}
	for _, k := range list {
		if k != "code" && k != "text" {
			return fmt.Errorf("line %d: specify argument types", n.Line)
		}
		a.Set(k, k)
	}
	return nil
}

type Command struct {
	Args Arguments `yaml:"args"`
	Desc string    `yaml:"desc"`
}

// Emit is one entry of an `emits` list: a command name, or a command name
// with arguments.
type Emit struct {
	Command string
	Args    map[string]string
}

func (e *Emit) UnmarshalYAML(node *yaml.Node) error {
	switch node.Kind {
	case yaml.ScalarNode:
		e.Command = node.Value
		return nil
	case yaml.MappingNode:
		if len(node.Content) != 2 {
			return fmt.Errorf("line %d: an emit with arguments has exactly one key", node.Line)
		}
		e.Command = node.Content[0].Value
		return node.Content[1].Decode(&e.Args)
	}
	return fmt.Errorf("line %d: an emit is a command name or {name: {args}}", node.Line)
}

type Log struct {
	Level string `yaml:"level"`
	Text  string `yaml:"text"`
}

// Branch is one node of a transition's decision tree. It either ends the
// step (to, updates, emits) or names an effect whose outcome picks among
// further branches.
type Branch struct {
	Desc     string            `yaml:"desc"`
	Guard    string            `yaml:"guard"`
	Effect   string            `yaml:"effect"`
	Outcomes Ordered[Branches] `yaml:"outcomes"`
	To       string            `yaml:"to"`
	Updates  Ordered[string]   `yaml:"updates"`
	Emits    []Emit            `yaml:"emits"`
	Log      *Log              `yaml:"log"`
	// Sends are messages of the protocol, with a value for each field.
	Sends []Send `yaml:"sends"`
	// Start and Cancel name timers.
	Start  []string `yaml:"start"`
	Cancel []string `yaml:"cancel"`
}

// Branches are tried in order; the first whose guard holds is taken. In
// YAML a single branch may be written as a mapping instead of a list.
type Branches []Branch

func (bs *Branches) UnmarshalYAML(node *yaml.Node) error {
	if node.Kind == yaml.SequenceNode {
		var list []Branch
		if err := node.Decode(&list); err != nil {
			return err
		}
		*bs = list
		return nil
	}
	var one Branch
	if err := node.Decode(&one); err != nil {
		return err
	}
	*bs = Branches{one}
	return nil
}

// From is a transition's source states: a list, or '*' for every state.
type From struct {
	Any    bool
	States []string
}

func (f *From) UnmarshalYAML(node *yaml.Node) error {
	if node.Kind == yaml.ScalarNode {
		if node.Value != "*" {
			return fmt.Errorf("line %d: from is a list of states or '*'", node.Line)
		}
		f.Any = true
		return nil
	}
	return node.Decode(&f.States)
}

func (f From) Matches(state string) bool {
	if f.Any {
		return true
	}
	for _, s := range f.States {
		if s == state {
			return true
		}
	}
	return false
}

type Transition struct {
	Name string `yaml:"name"`
	On   string `yaml:"on"`
	From From   `yaml:"from"`
	// Unreachable says no run of the system takes this transition: it is
	// there so that every case is handled. The system model checks it both
	// ways.
	Unreachable bool `yaml:"unreachable"`
	Branch      `yaml:",inline"`
	// auto marks a transition desugar added (a timer's stale firing).
	auto bool
}

func loadMachine(path string) (*Machine, error) {
	p, err := LoadProtocol(path)
	if err != nil {
		return nil, err
	}
	if !p.Alone {
		return nil, fmt.Errorf("%s: expected a standalone sqlpipe machine", path)
	}
	m := p.machines()[0]
	m.legacy = true
	return m, nil
}

var varTypes = map[string]string{
	"seq":   "Seq",
	"round": "RoundId",
	"bool":  "bool",
	"u32":   "std::uint32_t",
	"int":   "std::int32_t", "u8": "std::uint8_t", "u16": "std::uint16_t",
	"sym": "Sym",
}

func (m *Machine) hasState(s string) bool {
	for _, x := range m.States {
		if x == s {
			return true
		}
	}
	return false
}

// validate checks every name the definition uses and that the machine is
// total: for each event, every state reaches a transition with no guard.
// Without that, some (state, event) would depend on a guard being true to
// have any defined behaviour.
func (m *Machine) validate() error {
	if m.Name == "" {
		return fmt.Errorf("name is required")
	}
	if m.StateType == "" {
		// No public enum to reuse: machgen emits <Name>State.
		m.StateType = m.Name + "State"
		m.OwnStateType = true
	}
	if !m.hasState(m.Initial) {
		return fmt.Errorf("initial state %q is not a state", m.Initial)
	}
	for _, name := range m.Vars.Keys {
		if _, ok := varTypes[m.Vars.Values[name].Type]; !ok {
			return fmt.Errorf("var %s: unknown type %q", name, m.Vars.Values[name].Type)
		}
	}
	for _, name := range m.Input.Keys {
		if _, ok := varTypes[m.Input.Values[name].Type]; !ok {
			return fmt.Errorf("input %s: unknown type %q", name, m.Input.Values[name].Type)
		}
	}
	for _, name := range m.Externs.Keys {
		if _, ok := varTypes[m.Externs.Values[name].Type]; !ok {
			return fmt.Errorf("extern %s: unknown type %q", name, m.Externs.Values[name].Type)
		}
	}

	seen := map[string]bool{}
	for _, t := range m.Transitions {
		where := "transition " + t.Name
		if t.Name == "" {
			return fmt.Errorf("a transition on %q has no name", t.On)
		}
		if seen[t.Name] {
			return fmt.Errorf("%s: name used twice", where)
		}
		seen[t.Name] = true
		if !m.Events.Has(t.On) {
			return fmt.Errorf("%s: unknown event %q", where, t.On)
		}
		for _, s := range t.From.States {
			if !m.hasState(s) {
				return fmt.Errorf("%s: unknown state %q in from", where, s)
			}
		}
		if !t.From.Any && len(t.From.States) == 0 {
			return fmt.Errorf("%s: from is required", where)
		}
		if err := m.validateBranch(where, t.Branch); err != nil {
			return err
		}
	}
	for _, name := range m.Derived.Keys {
		d := m.Derived.Values[name]
		if _, ok := varTypes[d.Type]; !ok {
			return fmt.Errorf("derived %s: unknown type %q", name, d.Type)
		}
		if _, err := m.expression(d.Expr); err != nil {
			return fmt.Errorf("derived %s: %w", name, err)
		}
	}
	for _, name := range m.Operators.Keys {
		if _, err := m.expression(m.Operators.Values[name].Expr); err != nil {
			return fmt.Errorf("operator %s: %w", name, err)
		}
	}

	seenProp := map[string]bool{}
	for _, prop := range m.Properties {
		where := "property " + prop.Name
		if prop.Name == "" {
			return fmt.Errorf("a property has no name")
		}
		if seenProp[prop.Name] {
			return fmt.Errorf("%s: name used twice", where)
		}
		seenProp[prop.Name] = true
		if prop.Kind != "invariant" && prop.Kind != "step" {
			return fmt.Errorf("%s: kind is invariant or step", where)
		}
		if _, err := (tlaPropScope{newTLAScope(m), prop.Kind == "step"}).print(prop.Expr); err != nil {
			return fmt.Errorf("%s: %w", where, err)
		}
	}
	for _, name := range m.Externs.Keys {
		if mirrors := m.Externs.Values[name].Mirrors; mirrors != "" && !m.Vars.Has(mirrors) {
			return fmt.Errorf("extern %s: mirrors unknown var %q", name, mirrors)
		}
	}
	for _, name := range m.Vars.Keys {
		for _, value := range m.Vars.Values[name].Configured {
			if _, err := m.expression(value); err != nil {
				return fmt.Errorf("var %s configured: %w", name, err)
			}
		}
	}

	// A transition with no guard takes every case of its event in its
	// states, so a later one that covers nothing else is dead text.
	for i, t := range m.Transitions {
		if t.auto || t.Unreachable {
			continue
		}
		dead := true
		for _, state := range m.States {
			if !t.From.Matches(state) {
				continue
			}
			shadowed := false
			for _, earlier := range m.Transitions[:i] {
				if earlier.On == t.On && earlier.From.Matches(state) && earlier.Guard == "" {
					shadowed = true
					break
				}
			}
			if !shadowed {
				dead = false
				break
			}
		}
		if dead {
			return fmt.Errorf("transition %s on %s can never be taken: earlier transitions without a guard handle every state it covers", t.Name, t.On)
		}
	}

	if m.RejectUnhandled {
		return nil
	}
	for _, event := range m.Events.Keys {
		for _, state := range m.States {
			total := false
			for _, t := range m.Transitions {
				if t.On == event && t.From.Matches(state) && t.Guard == "" {
					total = true
					break
				}
			}
			if !total {
				return fmt.Errorf("event %s in state %s can fall through every transition: add one with no guard", event, state)
			}
		}
	}
	return nil
}

// validateBranch checks one node of a decision tree and, below an effect,
// that each outcome's branches end with one that has no guard.
func (m *Machine) validateBranch(where string, b Branch) error {
	if b.Guard != "" {
		if _, err := m.expression(b.Guard); err != nil {
			return fmt.Errorf("%s: guard: %w", where, err)
		}
	}
	if b.Effect == "" {
		if len(b.Outcomes.Keys) > 0 {
			return fmt.Errorf("%s: outcomes without an effect", where)
		}
		if b.To != "same" && !m.hasState(b.To) {
			return fmt.Errorf("%s: unknown target state %q", where, b.To)
		}
		for _, v := range b.Updates.Keys {
			if !m.Vars.Has(v) {
				return fmt.Errorf("%s: update of unknown var %q", where, v)
			}
			if _, err := m.expression(b.Updates.Values[v]); err != nil {
				return fmt.Errorf("%s: update %s: %w", where, v, err)
			}
		}
		for _, e := range b.Emits {
			cmd, ok := m.Commands.Values[e.Command]
			if !ok {
				return fmt.Errorf("%s: unknown command %q", where, e.Command)
			}
			if len(cmd.Args.Keys) != len(e.Args) {
				return fmt.Errorf("%s: command %s takes arguments %v", where, e.Command, cmd.Args.Keys)
			}
			for _, a := range cmd.Args.Keys {
				if _, ok := e.Args[a]; !ok {
					return fmt.Errorf("%s: command %s is missing argument %q", where, e.Command, a)
				}
			}
		}
		return m.validateSends(where, b)
	}
	effect, ok := m.Effects.Values[b.Effect]
	if !ok {
		return fmt.Errorf("%s: unknown effect %q", where, b.Effect)
	}
	if b.Log != nil || len(b.Sends)+len(b.Start)+len(b.Cancel) > 0 || b.To != "" || len(b.Emits) > 0 || len(b.Updates.Keys) > 0 {
		return fmt.Errorf("%s: a branch with an effect puts all updates, sends, commands, timers and logs under outcomes", where)
	}
	want := append([]string(nil), effect.Outcomes...)
	got := append([]string(nil), b.Outcomes.Keys...)
	sort.Strings(want)
	sort.Strings(got)
	if fmt.Sprint(want) != fmt.Sprint(got) {
		return fmt.Errorf("%s: outcomes %v do not match effect %s outcomes %v", where, got, b.Effect, want)
	}
	for _, outcome := range b.Outcomes.Keys {
		branches := b.Outcomes.Values[outcome]
		at := where + " outcome " + outcome
		if len(branches) == 0 || branches[len(branches)-1].Guard != "" {
			return fmt.Errorf("%s: the last branch must have no guard", at)
		}
		for _, sub := range branches {
			if err := m.validateBranch(at, sub); err != nil {
				return err
			}
		}
	}
	return nil
}
