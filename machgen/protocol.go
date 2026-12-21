// Copyright 2026 The sqlpipe Authors
// SPDX-License-Identifier: Apache-2.0

package machgen

import (
	"fmt"
	"maps"
	"os"
	"slices"
	"sort"
	"strings"

	"gopkg.in/yaml.v3"
)

// A Protocol is one description file: the messages two or more roles
// exchange, their wire layout at each protocol version, each role's
// machine, and the system they form (the network's faults, what the
// environment does, and what must hold).
//
// A file with no `machines:` key is one machine alone, as sqlpipe's
// machines/*.yaml are. It loads as a protocol with one role and nothing
// else, and generates what tools/machgen generated from it.
type Protocol struct {
	codes    []string
	hasCode  bool
	fault    string
	Name     string            `yaml:"name"`
	Desc     string            `yaml:"desc"`
	Versions *Versions         `yaml:"versions"`
	Symbols  []string          `yaml:"symbols"`
	Messages Ordered[*Message] `yaml:"messages"`
	Machines Ordered[*Machine] `yaml:"machines"`
	System   *System           `yaml:"system"`
	Path     string            `yaml:"-"`
	Alone    bool              `yaml:"-"` // one machine in a file of its own
}

// Versions are the wire versions a side may speak. Every message carries
// the version it was written at (the builtin field `proto`), and a field
// marked `since: N` is absent, and reads as zero, below N.
type Versions struct {
	Current int `yaml:"current"`
	Base    int `yaml:"base"`
}

type Message struct {
	Tag    int               `yaml:"tag"`
	From   string            `yaml:"from"`
	To     string            `yaml:"to"`
	Since  int               `yaml:"since"`
	Desc   string            `yaml:"desc"`
	Fields Ordered[MsgField] `yaml:"fields"`
}

type MsgField struct {
	Type  string `yaml:"type"`
	Wire  string `yaml:"wire"`
	Since int    `yaml:"since"`
	Desc  string `yaml:"desc"`
}

// wireKinds are the fixed-width little-endian encodings a field may have.
var wireKinds = map[string]int{"u8": 1, "u16": 2, "u32": 4, "u64": 8, "i64": 8, "bool": 1}

// System says how the roles are joined and what the world does to them.
type System struct {
	expressions *Machine
	Network     Network           `yaml:"network"`
	Environment Ordered[EnvEvent] `yaml:"environment"`
	// Bounds stop the model following a counter for ever: `Role.var: n`.
	Bounds     Ordered[int] `yaml:"bounds"`
	Properties []Property   `yaml:"properties"`
}

// Network is an unordered channel in each direction that may lose and
// repeat messages, each up to a budget.
type Network struct {
	Lose      int `yaml:"lose"`
	Duplicate int `yaml:"duplicate"`
	// Capacity is how many messages the model follows in flight at once
	// (0 = no limit). Retries make more without end.
	Capacity int `yaml:"capacity"`
}

// EnvEvent is something the world does: it steps one role with an event.
type EnvEvent struct {
	To    string `yaml:"to"`
	Event string `yaml:"event"`
	// When must hold for it to happen (system expression; empty = always).
	When string `yaml:"when"`
	// Owed says it will happen while When holds, so the system is not
	// quiet until it has.
	Owed bool `yaml:"owed"`
	// Budget is how many times it may happen (0 = no limit, for owed ones).
	Budget int `yaml:"budget"`
	// Clears drops every message in flight (a cut link).
	Clears bool `yaml:"clears"`
	// Free says it may happen at any time, any number of times.
	Free   bool              `yaml:"free"`
	Fields map[string]string `yaml:"fields"`
	Desc   string            `yaml:"desc"`
}

// Send is one entry of a `sends` list: a message name, or a message name
// with a value for each field.
type Send struct {
	layout []sendField
	Msg    string
	Fields map[string]string
}

func (s *Send) UnmarshalYAML(node *yaml.Node) error {
	switch node.Kind {
	case yaml.ScalarNode:
		s.Msg = node.Value
		return nil
	case yaml.MappingNode:
		if len(node.Content) != 2 {
			return fmt.Errorf("line %d: a send with fields has exactly one key", node.Line)
		}
		s.Msg = node.Content[0].Value
		return node.Content[1].Decode(&s.Fields)
	}
	return fmt.Errorf("line %d: a send is a message name or {name: {fields}}", node.Line)
}

// LoadProtocol reads a description file of either kind.
func LoadProtocol(path string) (*Protocol, error) {
	data, err := os.ReadFile(path)
	if err != nil {
		return nil, err
	}
	return ParseProtocol(path, data)
}

// finish desugars and validates a protocol after it is read, or after a
// mutation.
func (p *Protocol) finish() error {
	if len(p.Machines.Keys) == 0 {
		return fmt.Errorf("machines: define at least one role")
	}
	if err := p.safeNames(); err != nil {
		return err
	}
	if err := checkNames("messages", p.Messages.Keys, 255, true); err != nil {
		return err
	}
	if err := checkNames("machines", p.Machines.Keys, 0, false); err != nil {
		return err
	}
	if err := checkNames("symbols", p.Symbols, 256, false); err != nil {
		return err
	}
	if err := checkNames("machines", []string{strings.ToLower(p.Name)}, 0, false); err != nil {
		return err
	}
	if v := p.Versions; v != nil && (v.Base <= 0 || v.Current < v.Base || v.Current > 255) {
		return fmt.Errorf("versions: need 0 < base <= current <= 255")
	}
	validSince := func(n int) bool {
		return n == 0 || p.Versions != nil && n >= p.Versions.Base && n <= p.Versions.Current
	}
	tags := map[int]string{}
	types := map[string]string{}
	for _, name := range p.Messages.Keys {
		msg := p.Messages.Values[name]
		if !validSince(msg.Since) {
			return fmt.Errorf("message %s: since requires a supported version", name)
		}
		if !p.Machines.Has(msg.From) || !p.Machines.Has(msg.To) {
			return fmt.Errorf("message %s: from and to must be machines", name)
		}
		if p.hasWire() {
			if msg.Tag <= 0 || msg.Tag > 255 {
				return fmt.Errorf("message %s: tag must be 1..255", name)
			}
			if other, dup := tags[msg.Tag]; dup {
				return fmt.Errorf("message %s: tag %d is %s's", name, msg.Tag, other)
			}
			tags[msg.Tag] = name
		}
		for _, f := range msg.Fields.Keys {
			field := msg.Fields.Values[f]
			if field.Type == "sym" && len(p.Symbols) == 0 {
				return fmt.Errorf("message %s field %s: declare symbols", name, f)
			}
			if !validSince(field.Since) {
				return fmt.Errorf("message %s field %s: since requires a supported version", name, f)
			}
			if p.hasWire() && wireFor[field.Type] != field.Wire {
				return fmt.Errorf("message %s field %s: use matching logical and wire widths", name, f)
			}
			if _, ok := varTypes[field.Type]; !ok {
				return fmt.Errorf("message %s field %s: unknown type %q", name, f, field.Type)
			}
			if _, ok := wireKinds[field.Wire]; !ok && p.hasWire() {
				return fmt.Errorf("message %s field %s: wire must be one of u8 u16 u32 u64 i64 bool", name, f)
			}
			if camel(f) == "Proto" || camel(f) == "Type" {
				return fmt.Errorf("message %s: field name %q is reserved", name, f)
			}
			if t, seen := types[f]; seen && t != field.Type {
				return fmt.Errorf("message %s field %s: type %s, but %s in another message", name, f, field.Type, t)
			}
			types[f] = field.Type
		}
	}
	if err := checkNames("fields", p.msgFields(), 0, false); err != nil {
		return err
	}
	for _, name := range p.Machines.Keys {
		m := p.Machines.Values[name]
		m.Name = name
		if !p.Alone {
			m.proto = p
		}
		if err := m.prepare(); err != nil {
			return fmt.Errorf("machine %s: %w", name, err)
		}
		if err := m.desugar(); err != nil {
			return fmt.Errorf("machine %s: %w", name, err)
		}
		if err := m.resolve(); err != nil {
			return fmt.Errorf("machine %s: %w", name, err)
		}
		if err := m.validate(); err != nil {
			return fmt.Errorf("machine %s: %w", name, err)
		}
	}
	seenCodes := map[string]bool{}
	for _, m := range p.machines() {
		p.hasCode = p.hasCode || m.arguments["code"] == "code"
		for i := range m.Transitions {
			eachLeaf(&m.Transitions[i].Branch, func(br *Branch) {
				for _, e := range br.Emits {
					if code, ok := e.Args["code"]; ok && !seenCodes[code] {
						seenCodes[code] = true
						p.codes = append(p.codes, code)
					}
				}
			})
		}
	}
	if err := checkNames("error codes", p.codes, 255, true); err != nil {
		return err
	}
	if p.System != nil && len(p.Messages.Keys) > 0 && p.System.Network.Capacity <= 0 {
		return fmt.Errorf("system: set a positive network capacity")
	}
	if err := p.namespace(); err != nil {
		return err
	}
	return p.validateSystem()
}

// msgFields is every field any message has, in order of first appearance,
// after the builtin `proto`. A message is one flat record with all of
// them, the ones it does not define at zero, so that every language and
// the model hold it the same way.
func (p *Protocol) msgFields() []string {
	var out []string
	if p.Versions != nil {
		out = append(out, "proto")
	}
	seen := map[string]bool{}
	for _, name := range p.Messages.Keys {
		for _, f := range p.Messages.Values[name].Fields.Keys {
			if !seen[f] {
				seen[f] = true
				out = append(out, f)
			}
		}
	}
	return out
}

// hasWire says the description states a wire layout: its messages have
// tags. One that does not (a protocol whose bytes are written elsewhere,
// as pigeon's are by its C core) gets no codec and no examples.
func (p *Protocol) hasWire() bool {
	for _, name := range p.Messages.Keys {
		if p.Messages.Values[name].Tag != 0 {
			return true
		}
	}
	return false
}

func (p *Protocol) fieldType(field string) string {
	if field == "proto" {
		return "u8"
	}
	for _, name := range p.Messages.Keys {
		if f, ok := p.Messages.Values[name].Fields.Values[field]; ok {
			return f.Type
		}
	}
	return ""
}

func (p *Protocol) machines() []*Machine {
	var out []*Machine
	for _, name := range p.Machines.Keys {
		out = append(out, p.Machines.Values[name])
	}
	return out
}

func (m *Machine) symbols() []string {
	if len(m.Symbols) > 0 || m.proto == nil {
		return m.Symbols
	}
	return m.proto.Symbols
}

func (m *Machine) hasSymbol(s string) bool {
	for _, x := range m.symbols() {
		if x == s {
			return true
		}
	}
	return false
}

func (m *Machine) hasMessages() bool {
	return m.proto != nil && len(m.proto.Messages.Keys) > 0
}

// eachLeaf calls fn on every branch that ends a step, in file order, and
// stores what it returns.
func eachLeaf(b *Branch, fn func(*Branch)) {
	if b.Effect == "" {
		fn(b)
		return
	}
	for _, key := range b.Outcomes.Keys {
		subs := b.Outcomes.Values[key]
		for i := range subs {
			eachLeaf(&subs[i], fn)
		}
	}
}

// desugar turns what a protocol adds into the plain machine the
// generators print: a receive event and input facts for each message the
// machine is sent, the version constants, and each timer as a variable,
// two commands and an event.
func (m *Machine) desugar() error {
	if p := m.proto; p != nil {
		if v := p.Versions; v != nil {
			for name, n := range map[string]int{"current_version": v.Current, "base_version": v.Base} {
				if !m.Constants.Has(name) {
					text := fmt.Sprint(n)
					m.Constants.Set(name, Constant{Cpp: text, TLA: text})
				}
			}
			// Map order is random; keep the two in a fixed order.
			sort.Strings(m.Constants.Keys)
		}
		for _, name := range p.Messages.Keys {
			msg := p.Messages.Values[name]
			if msg.To != m.Name {
				continue
			}
			event := "recv_" + name
			if m.Events.Has(event) {
				return fmt.Errorf("event %s is generated by the receiver", event)
			}
			m.Events.Set(event, Described{Desc: msg.Desc})
			fields := msg.Fields.Keys
			if p.Versions != nil {
				fields = append([]string{"proto"}, fields...)
			}
			for _, f := range fields {
				if f != "proto" && !m.Input.Has("has_"+f) {
					m.Input.Set("has_"+f, Field{Type: "bool", Desc: "the wire message carried " + f})
				}
				typ := p.fieldType(f)
				if have, ok := m.Input.Values[f]; ok {
					if have.Type != typ {
						return fmt.Errorf("input %s is %s but message %s has it as %s", f, have.Type, name, typ)
					}
					continue
				}
				desc := "the version the message was written at"
				if f != "proto" {
					desc = msg.Fields.Values[f].Desc
				}
				m.Input.Set(f, Field{Type: typ, Desc: desc})
			}
		}
	}

	for _, t := range m.Timers.Keys {
		armed := t + "_armed"
		m.Vars.Set(armed, Var{Type: "bool", Initial: "false", Desc: "timer " + t + " is running. " + m.Timers.Values[t].Desc})
		m.Commands.Set("arm_"+t, Command{Desc: "start timer " + t + " (again, if it is running)"})
		m.Commands.Set("disarm_"+t, Command{Desc: "stop timer " + t})
		m.Events.Set(t+"_fired", Described{Desc: "timer " + t + " ran out"})
		m.Transitions = append([]Transition{{
			Name: t + "_fired_unarmed", On: t + "_fired", From: From{Any: true},

			Branch: Branch{Desc: "A timer that was stopped after it ran out, before the executor said so.", Guard: "!" + armed, To: "same"},
			auto:   true,
		}}, m.Transitions...)
	}
	for i := range m.Transitions {
		t := &m.Transitions[i]
		var bad error
		eachLeaf(&t.Branch, func(b *Branch) {
			started := map[string]bool{}
			for _, name := range b.Start {
				if started[name] {
					bad = fmt.Errorf("transition %s: start timer %s once", t.Name, name)
					return
				}
				if !m.Timers.Has(name) {
					bad = fmt.Errorf("transition %s: start of unknown timer %q", t.Name, name)
					return
				}
				started[name] = true
				b.Updates.Set(name+"_armed", "true")
				b.Emits = append(b.Emits, Emit{Command: "arm_" + name})
			}
			for _, name := range b.Cancel {
				if started[name] {
					bad = fmt.Errorf("transition %s: do not start and cancel %s together", t.Name, name)
					return
				}
				if !m.Timers.Has(name) {
					bad = fmt.Errorf("transition %s: cancel of unknown timer %q", t.Name, name)
					return
				}
				b.Updates.Set(name+"_armed", "false")
				b.Emits = append(b.Emits, Emit{Command: "disarm_" + name})
			}
			b.Start, b.Cancel = nil, nil
			// A timer that has run out is no longer running unless the
			// step starts it again.
			if name, ok := strings.CutSuffix(t.On, "_fired"); ok && m.Timers.Has(name) && !started[name] && !t.auto {
				b.Updates.Set(name+"_armed", "false")
			}
		})
		if bad != nil {
			return bad
		}
	}
	return nil
}

// validateSends checks one leaf's sends.
func (m *Machine) validateSends(where string, b Branch) error {
	for _, s := range b.Sends {
		if m.proto == nil {
			return fmt.Errorf("%s: sends need a protocol with messages", where)
		}
		msg, ok := m.proto.Messages.Values[s.Msg]
		if !ok {
			return fmt.Errorf("%s: unknown message %q", where, s.Msg)
		}
		if msg.From != m.Name {
			return fmt.Errorf("%s: message %s is sent by %s", where, s.Msg, msg.From)
		}
		if m.proto.Versions != nil {
			if _, ok := s.Fields["proto"]; !ok {
				return fmt.Errorf("%s: send of %s must say the version it is written at (proto)", where, s.Msg)
			}
		}
		// A misspelt field name is the likelier cause of a missing one, so
		// name it first.
		for _, f := range slices.Sorted(maps.Keys(s.Fields)) {
			if f != "proto" || m.proto.Versions == nil {
				if !msg.Fields.Has(f) {
					return fmt.Errorf("%s: message %s has no field %q (its fields: %s)", where, s.Msg, f, strings.Join(msg.Fields.Keys, ", "))
				}
			}
		}
		for _, f := range msg.Fields.Keys {
			if _, ok := s.Fields[f]; !ok {
				return fmt.Errorf("%s: supply %s.%s explicitly", where, s.Msg, f)
			}
		}
		for _, f := range slices.Sorted(maps.Keys(s.Fields)) {
			src := s.Fields[f]
			if _, err := m.expression(src); err != nil {
				return fmt.Errorf("%s: send %s.%s: %w", where, s.Msg, f, err)
			}
		}
	}
	return nil
}

// sendField is one field of a message being sent, as an expression.
type sendField struct {
	Name, Type string
	Expr       Expr
}

func zeroExpr(m *Machine, typ string) Expr {
	switch typ {
	case "bool":
		return Bool{false}
	case "sym":
		return Name{m.symbols()[0]}
	}
	return Num{"0"}
}

// sendFields gives every field of the flat message record for one send.
// A field the message does not define is zero. A field marked `since: N`
// is zero when the message is written below version N, because it is not
// on the wire then: the model and the code must both see what arrives.
func (m *Machine) sendFields(s Send) ([]sendField, error) {
	p := m.proto
	msg := p.Messages.Values[s.Msg]
	var protoExpr Expr
	if src, ok := s.Fields["proto"]; ok {
		e, err := m.expression(src)
		if err != nil {
			return nil, err
		}
		protoExpr = e
	}
	var out []sendField
	for _, f := range p.msgFields() {
		typ := p.fieldType(f)
		sf := sendField{Name: f, Type: typ, Expr: zeroExpr(m, typ)}
		if src, ok := s.Fields[f]; ok {
			e, err := m.expression(src)
			if err != nil {
				return nil, err
			}
			sf.Expr = e
			if f != "proto" && msg.Fields.Values[f].Since > 0 && protoExpr != nil {
				sf.Expr = Ternary{
					Cond: Binary{">=", protoExpr, Num{fmt.Sprint(msg.Fields.Values[f].Since)}},
					Then: e, Else: zeroExpr(m, typ),
				}
			}
		}
		out = append(out, sf)
	}
	return out, nil
}

// validateSystem checks the names a system section uses.
func (p *Protocol) validateSystem() error {
	s := p.System
	if s == nil {
		return nil
	}
	for _, name := range s.Environment.Keys {
		e := s.Environment.Values[name]
		m, ok := p.Machines.Values[e.To]
		if !ok {
			return fmt.Errorf("environment %s: unknown machine %q", name, e.To)
		}
		if !m.Events.Has(e.Event) {
			return fmt.Errorf("environment %s: %s has no event %q", name, e.To, e.Event)
		}
		if !e.Owed && !e.Free && e.Budget <= 0 {
			return fmt.Errorf("environment %s: needs a budget, owed: true or free: true", name)
		}
		uses, err := m.usesOf(e.Event)
		if err != nil {
			return fmt.Errorf("environment %s: %w", name, err)
		}
		for _, f := range slices.Sorted(maps.Keys(e.Fields)) {
			if !m.Input.Has(f) {
				return fmt.Errorf("environment %s: %s has no input %q", name, e.To, f)
			}
			if !uses.fields[f] {
				return fmt.Errorf("environment %s: no transition of %s on %s reads msg.%s, so this field would be ignored", name, e.To, e.Event, f)
			}
		}
	}
	if err := p.resolveSystem(); err != nil {
		return err
	}
	scope := sysScope{p}
	for _, name := range s.Environment.Keys {
		e := s.Environment.Values[name]
		if e.When != "" {
			if _, err := scope.print(e.When); err != nil {
				return fmt.Errorf("environment %s when: %w", name, err)
			}
		}
		for f, src := range e.Fields {
			if _, err := scope.print(src); err != nil {
				return fmt.Errorf("environment %s field %s: %w", name, f, err)
			}
		}
	}
	for _, key := range s.Bounds.Keys {
		if _, err := scope.print(key); err != nil {
			return fmt.Errorf("bounds %s: %w", key, err)
		}
	}
	for _, prop := range s.Properties {
		if prop.Kind != "invariant" && prop.Kind != "settles" {
			return fmt.Errorf("system property %s: kind is invariant or settles", prop.Name)
		}
		if _, err := scope.print(prop.Expr); err != nil {
			return fmt.Errorf("system property %s: %w", prop.Name, err)
		}
		if prop.Kind != "settles" && len(prop.Within.Keys) > 0 {
			return fmt.Errorf("system property %s: within belongs to a settles property", prop.Name)
		}
		for _, key := range prop.Within.Keys {
			if _, err := scope.print(key); err != nil {
				return fmt.Errorf("system property %s within %s: %w", prop.Name, key, err)
			}
		}
	}
	return nil
}
