// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package protocol

import (
	"fmt"
	"os"
	"strings"

	"gopkg.in/yaml.v3"
)

// YAML parse types — mirrors the YAML schema.

type yamlProtocol struct {
	Name         string             `yaml:"name"`
	Messages     yaml.Node          `yaml:"messages"`
	Events       yaml.Node          `yaml:"events"`
	Commands     yaml.Node          `yaml:"commands"`
	Actors       yaml.Node          `yaml:"actors"`
	Structs      yaml.Node          `yaml:"structs"`
	Vars         yaml.Node          `yaml:"vars"`
	Guards       yaml.Node          `yaml:"guards"`
	Operators    yaml.Node          `yaml:"operators"`
	Phases       yaml.Node          `yaml:"phases"`
	WireConsts   []yamlWireConstant `yaml:"wire_constants"`
	Constants    []yamlConstant     `yaml:"constants"`
	AdvGuard     string             `yaml:"adversary_guard"`
	Adversary    []yamlAdvAction    `yaml:"adversary"`
	Properties   []yamlProperty     `yaml:"properties"`
	ChannelBound int                `yaml:"channel_bound"`
	OneShot      bool               `yaml:"one_shot"`
}

type yamlWireConstant struct {
	Name  string `yaml:"name"`
	Value any    `yaml:"value"`
	Type  string `yaml:"type"` // "byte", "int", "duration_ms", "string"
	Desc  string `yaml:"desc"`
	Group string `yaml:"group"` // optional grouping
}

type yamlMessage struct {
	From string `yaml:"from"`
	To   string `yaml:"to"`
	Desc string `yaml:"desc"`
}

type yamlActor struct {
	Initial     string           `yaml:"initial"`
	States      yaml.Node        `yaml:"states"`
	Transitions []yamlTransition `yaml:"transitions"`
	Machines    yaml.Node        `yaml:"machines"`
	Routes      []yamlRoute      `yaml:"routes"`
}

type yamlSubMachine struct {
	Initial     string           `yaml:"initial"`
	States      yaml.Node        `yaml:"states"`
	Transitions []yamlTransition `yaml:"transitions"`
	Reports     []string         `yaml:"reports"`
	Accepts     []string         `yaml:"accepts"`
}

type yamlRoute struct {
	On    string          `yaml:"on"`
	From  string          `yaml:"from"`
	Guard string          `yaml:"guard"`
	Sends []yamlRouteSend `yaml:"sends"`
}

type yamlRouteSend struct {
	To    string `yaml:"to"`
	Event string `yaml:"event"`
}

type yamlStateNode struct {
	Children    []string         `yaml:"children"`
	Transitions []yamlTransition `yaml:"transitions"`
}

type yamlTransition struct {
	From       string     `yaml:"from"`
	To         string     `yaml:"to"`
	On         string     `yaml:"on"`
	Guard      string     `yaml:"guard"`
	Do         string     `yaml:"do"`
	Fairness   string     `yaml:"fairness"` // "weak" (default) or "strong"
	FormalOnly bool       `yaml:"formal_only"`
	Sends      []yamlSend `yaml:"sends"`
	Updates    yaml.Node  `yaml:"updates"`
	Emits      []string   `yaml:"emits"`
}

type yamlSend struct {
	To     string            `yaml:"to"`
	Msg    string            `yaml:"msg"`
	Fields map[string]string `yaml:"fields"`
}

type yamlVar struct {
	Initial    string `yaml:"initial"`
	Type       string `yaml:"type"`
	Desc       string `yaml:"desc"`
	FormalOnly bool   `yaml:"formal_only"`
}

type yamlOperator struct {
	Params string `yaml:"params"`
	Expr   string `yaml:"expr"`
	Desc   string `yaml:"desc"`
}

type yamlConstant struct {
	Name       string   `yaml:"name"`
	Type       string   `yaml:"type"`
	Values     []string `yaml:"values"`
	Desc       string   `yaml:"desc"`
	FormalOnly bool     `yaml:"formal_only"`
}

type yamlAdvAction struct {
	Name string `yaml:"name"`
	Desc string `yaml:"desc"`
	Code string `yaml:"code"`
}

type yamlProperty struct {
	Name     string `yaml:"name"`
	Kind     string `yaml:"kind"`      // invariant, liveness, leads_to
	Expr     string `yaml:"expr"`      // for invariant and liveness
	FromExpr string `yaml:"from_expr"` // for leads_to: P in P ~> Q
	ToExpr   string `yaml:"to_expr"`   // for leads_to: Q in P ~> Q
	Desc     string `yaml:"desc"`
}

// LoadYAML reads a protocol definition from a YAML file and returns
// a Protocol struct suitable for use with the runtime executor and
// all code generators.
func LoadYAML(path string) (*Protocol, error) {
	data, err := os.ReadFile(path)
	if err != nil {
		return nil, err
	}
	return ParseYAML(data)
}

// ParseYAML parses a YAML protocol definition.
func ParseYAML(data []byte) (*Protocol, error) {
	var yp yamlProtocol
	if err := yaml.Unmarshal(data, &yp); err != nil {
		return nil, fmt.Errorf("parse YAML: %w", err)
	}

	p := &Protocol{
		Name:         yp.Name,
		ChannelBound: yp.ChannelBound,
		OneShot:      yp.OneShot,
	}

	// Wire constants — protocol constants for all platforms.
	for _, ywc := range yp.WireConsts {
		p.WireConsts = append(p.WireConsts, WireConstant{
			Name:  ywc.Name,
			Value: ywc.Value,
			Type:  ywc.Type,
			Desc:  ywc.Desc,
			Group: ywc.Group,
		})
	}

	// Events — declared event types.
	evts, err := parseOrderedMapString(&yp.Events)
	if err != nil {
		return nil, fmt.Errorf("events: %w", err)
	}
	for _, kv := range evts {
		p.Events = append(p.Events, EventDef{
			ID:   EventID(kv.key),
			Desc: kv.val,
		})
	}

	// Commands — declared command types.
	cmds, err := parseOrderedMapString(&yp.Commands)
	if err != nil {
		return nil, fmt.Errorf("commands: %w", err)
	}
	for _, kv := range cmds {
		p.Commands = append(p.Commands, CommandDef{
			ID:   CmdID(kv.key),
			Desc: kv.val,
		})
	}

	// Messages — preserve YAML key order.
	msgs, err := parseOrderedMap[yamlMessage](&yp.Messages)
	if err != nil {
		return nil, fmt.Errorf("messages: %w", err)
	}
	for _, kv := range msgs {
		p.Messages = append(p.Messages, Message{
			Type: MsgType(kv.key),
			From: kv.val.From,
			To:   kv.val.To,
			Desc: kv.val.Desc,
		})
	}

	// Actors — preserve YAML key order.
	actors, err := parseOrderedMap[yamlActor](&yp.Actors)
	if err != nil {
		return nil, fmt.Errorf("actors: %w", err)
	}
	for _, kv := range actors {
		actor := Actor{
			Name:    kv.key,
			Initial: State(kv.val.Initial),
		}

		if kv.val.Machines.Kind == yaml.MappingNode {
			// Composed actor: parse sub-machines and routes.
			machines, err := parseOrderedMap[yamlSubMachine](&kv.val.Machines)
			if err != nil {
				return nil, fmt.Errorf("actor %s machines: %w", kv.key, err)
			}
			for _, mkv := range machines {
				sm := SubMachine{
					Name:    mkv.key,
					Initial: State(mkv.val.Initial),
				}
				for _, id := range mkv.val.Reports {
					sm.Reports = append(sm.Reports, EventID(id))
				}
				for _, id := range mkv.val.Accepts {
					sm.Accepts = append(sm.Accepts, EventID(id))
				}
				for i, yt := range mkv.val.Transitions {
					t, err := convertTransition(yt)
					if err != nil {
						return nil, fmt.Errorf("actor %s machine %s transition %d: %w",
							kv.key, mkv.key, i, err)
					}
					sm.Transitions = append(sm.Transitions, t)
				}
				// Parse optional states: section for sub-machine hierarchy.
				if mkv.val.States.Kind == yaml.MappingNode {
					sm.StateIndex = make(map[State]*StateNode)
					if err := parseSubMachineStateHierarchy(&sm, &mkv.val.States); err != nil {
						return nil, fmt.Errorf("actor %s machine %s states: %w",
							kv.key, mkv.key, err)
					}
				}
				actor.Machines = append(actor.Machines, sm)
			}

			// Parse routes.
			for _, yr := range kv.val.Routes {
				r := Route{
					On:    EventID(yr.On),
					From:  yr.From,
					Guard: GuardID(yr.Guard),
				}
				for _, ys := range yr.Sends {
					r.Sends = append(r.Sends, RouteSend{
						To:    ys.To,
						Event: EventID(ys.Event),
					})
				}
				actor.Routes = append(actor.Routes, r)
			}
		} else {
			// Flat actor: parse transitions directly.
			for i, yt := range kv.val.Transitions {
				t, err := convertTransition(yt)
				if err != nil {
					return nil, fmt.Errorf("actor %s transition %d: %w", kv.key, i, err)
				}
				actor.Transitions = append(actor.Transitions, t)
			}

			// Parse optional states: section (hierarchical states).
			if kv.val.States.Kind == yaml.MappingNode {
				if err := parseStateHierarchy(&actor, &kv.val.States); err != nil {
					return nil, fmt.Errorf("actor %s states: %w", kv.key, err)
				}
			}
		}

		p.Actors = append(p.Actors, actor)
	}

	// Structs — named variable groups.
	if yp.Structs.Kind == yaml.MappingNode {
		for i := 0; i+1 < len(yp.Structs.Content); i += 2 {
			structName := yp.Structs.Content[i].Value
			fieldsNode := yp.Structs.Content[i+1]

			sd := StructDef{Name: structName}

			if fieldsNode.Kind == yaml.MappingNode {
				fields, err := parseOrderedMap[yamlVar](fieldsNode)
				if err != nil {
					return nil, fmt.Errorf("struct %q: %w", structName, err)
				}
				for _, kv := range fields {
					sd.Fields = append(sd.Fields, StructField{
						Name:    kv.key,
						Type:    parseVarType(kv.val.Type),
						Initial: kv.val.Initial,
						Desc:    kv.val.Desc,
					})
				}
			}

			p.Structs = append(p.Structs, sd)
		}
	}

	// Vars — preserve YAML key order.
	vars, err := parseOrderedMap[yamlVar](&yp.Vars)
	if err != nil {
		return nil, fmt.Errorf("vars: %w", err)
	}
	for _, kv := range vars {
		p.Vars = append(p.Vars, VarDef{
			Name:       kv.key,
			Type:       parseVarType(kv.val.Type),
			Initial:    kv.val.Initial,
			Desc:       kv.val.Desc,
			FormalOnly: kv.val.FormalOnly,
		})
	}

	// Guards — preserve YAML key order.
	guards, err := parseOrderedMapString(&yp.Guards)
	if err != nil {
		return nil, fmt.Errorf("guards: %w", err)
	}
	for _, kv := range guards {
		p.Guards = append(p.Guards, GuardDef{
			ID:   GuardID(kv.key),
			Expr: kv.val,
		})
	}

	// Operators — preserve YAML key order.
	ops, err := parseOrderedMap[yamlOperator](&yp.Operators)
	if err != nil {
		return nil, fmt.Errorf("operators: %w", err)
	}
	for _, kv := range ops {
		p.Operators = append(p.Operators, Operator{
			Name:   kv.key,
			Params: kv.val.Params,
			Expr:   kv.val.Expr,
			Desc:   kv.val.Desc,
		})
	}

	// Adversary actions.
	for _, ya := range yp.Adversary {
		code := strings.TrimRight(ya.Code, "\n")
		// Indent code lines for PlusCal either/or block.
		var indented []string
		for _, line := range strings.Split(code, "\n") {
			indented = append(indented, "      "+line)
		}
		p.AdvActions = append(p.AdvActions, AdvAction{
			Name: ya.Name,
			Desc: ya.Desc,
			Code: strings.Join(indented, "\n"),
		})
	}

	// Phases — parse either simple list or rich object form.
	if yp.Phases.Kind == yaml.MappingNode {
		for i := 0; i+1 < len(yp.Phases.Content); i += 2 {
			name := yp.Phases.Content[i].Value
			valueNode := yp.Phases.Content[i+1]

			ph := Phase{Name: name}

			if valueNode.Kind == yaml.SequenceNode {
				// Simple form: phases: { Pairing: [Idle, ...] }
				for _, n := range valueNode.Content {
					ph.States = append(ph.States, State(n.Value))
				}
			} else if valueNode.Kind == yaml.MappingNode {
				// Rich form: phases: { Pairing: { states: [...], vars: [...], adversary: true } }
				var rich struct {
					States    []string `yaml:"states"`
					Vars      []string `yaml:"vars"`
					Adversary bool     `yaml:"adversary"`
				}
				if err := valueNode.Decode(&rich); err != nil {
					return nil, fmt.Errorf("parse phase %q: %w", name, err)
				}
				for _, s := range rich.States {
					ph.States = append(ph.States, State(s))
				}
				ph.Vars = rich.Vars
				ph.Adversary = rich.Adversary
			}

			p.Phases = append(p.Phases, ph)
		}
	}

	p.AdvGuard = yp.AdvGuard

	// Constants.
	for _, yc := range yp.Constants {
		p.Constants = append(p.Constants, ConstantDef{
			Name:       yc.Name,
			Type:       parseVarType(yc.Type),
			Values:     yc.Values,
			Desc:       yc.Desc,
			FormalOnly: yc.FormalOnly,
		})
	}

	// Properties.
	for _, ypr := range yp.Properties {
		kind := Invariant
		switch ypr.Kind {
		case "liveness":
			kind = Liveness
		case "leads_to":
			kind = LeadsTo
		}
		p.Properties = append(p.Properties, Property{
			Name:     ypr.Name,
			Kind:     kind,
			Expr:     ypr.Expr,
			FromExpr: ypr.FromExpr,
			ToExpr:   ypr.ToExpr,
			Desc:     ypr.Desc,
		})
	}

	return p, nil
}

func convertTransition(yt yamlTransition) (Transition, error) {
	fairness := WeakFair
	if yt.Fairness == "strong" {
		fairness = StrongFair
	}

	t := Transition{
		From:       State(yt.From),
		To:         State(yt.To),
		Guard:      GuardID(yt.Guard),
		Do:         ActionID(yt.Do),
		Fairness:   fairness,
		FormalOnly: yt.FormalOnly,
	}

	// Parse trigger: "recv <msg>" or free-form internal description.
	if strings.HasPrefix(yt.On, "recv ") {
		t.On = Recv(MsgType(strings.TrimPrefix(yt.On, "recv ")))
	} else {
		t.On = Internal(yt.On)
	}

	// Sends.
	for _, ys := range yt.Sends {
		t.Sends = append(t.Sends, Send{
			To:     ys.To,
			Msg:    MsgType(ys.Msg),
			Fields: ys.Fields,
		})
	}

	// Emits — commands emitted by this transition.
	for _, e := range yt.Emits {
		t.Emits = append(t.Emits, CmdID(e))
	}

	// Updates — preserve YAML key order.
	if yt.Updates.Kind != 0 {
		updates, err := parseOrderedMapString(&yt.Updates)
		if err != nil {
			return t, fmt.Errorf("updates: %w", err)
		}
		for _, kv := range updates {
			t.Updates = append(t.Updates, VarUpdate{
				Var:  kv.key,
				Expr: kv.val,
			})
		}
	}

	return t, nil
}

// Ordered map parsing — YAML maps don't guarantee order, but
// yaml.Node preserves it.

type kv[V any] struct {
	key string
	val V
}

func parseOrderedMap[V any](node *yaml.Node) ([]kv[V], error) {
	if node.Kind == 0 {
		return nil, nil
	}
	if node.Kind != yaml.MappingNode {
		return nil, fmt.Errorf("expected mapping, got %d", node.Kind)
	}
	var result []kv[V]
	for i := 0; i < len(node.Content); i += 2 {
		key := node.Content[i].Value
		var val V
		if err := node.Content[i+1].Decode(&val); err != nil {
			return nil, fmt.Errorf("key %s: %w", key, err)
		}
		result = append(result, kv[V]{key: key, val: val})
	}
	return result, nil
}

func parseVarType(s string) VarType {
	switch s {
	case "int":
		return VarInt
	case "bool":
		return VarBool
	case "set<string>":
		return VarSetString
	default:
		return VarString
	}
}

func parseOrderedMapString(node *yaml.Node) ([]kv[string], error) {
	if node.Kind == 0 {
		return nil, nil
	}
	if node.Kind != yaml.MappingNode {
		return nil, fmt.Errorf("expected mapping, got %d", node.Kind)
	}
	var result []kv[string]
	for i := 0; i < len(node.Content); i += 2 {
		result = append(result, kv[string]{
			key: node.Content[i].Value,
			val: node.Content[i+1].Value,
		})
	}
	return result, nil
}

// parseSubMachineStateHierarchy builds the state hierarchy for a sub-machine.
func parseSubMachineStateHierarchy(sm *SubMachine, node *yaml.Node) error {
	getOrCreate := func(name State) *StateNode {
		if n, ok := sm.StateIndex[name]; ok {
			return n
		}
		n := &StateNode{Name: name}
		sm.StateIndex[name] = n
		return n
	}

	states, err := parseOrderedMap[yamlStateNode](node)
	if err != nil {
		return fmt.Errorf("parse states map: %w", err)
	}

	for _, skv := range states {
		parent := getOrCreate(State(skv.key))
		for _, childName := range skv.val.Children {
			child := getOrCreate(State(childName))
			if child.Parent != nil {
				return fmt.Errorf("state %s has multiple parents (%s and %s)",
					childName, child.Parent.Name, parent.Name)
			}
			child.Parent = parent
			parent.Children = append(parent.Children, child)
		}
		for i, yt := range skv.val.Transitions {
			t, err := convertTransition(yt)
			if err != nil {
				return fmt.Errorf("superstate %s transition %d: %w", skv.key, i, err)
			}
			parent.Transitions = append(parent.Transitions, t)
		}
	}

	for _, skv := range states {
		node := sm.StateIndex[State(skv.key)]
		if node.Parent == nil && !node.IsLeaf() {
			sm.Roots = append(sm.Roots, node)
		}
	}

	return nil
}

// parseStateHierarchy builds the state hierarchy from the YAML states: section.
func parseStateHierarchy(actor *Actor, node *yaml.Node) error {
	actor.StateIndex = make(map[State]*StateNode)

	// getOrCreate ensures a StateNode exists for a given name.
	getOrCreate := func(name State) *StateNode {
		if n, ok := actor.StateIndex[name]; ok {
			return n
		}
		n := &StateNode{Name: name}
		actor.StateIndex[name] = n
		return n
	}

	// Parse each superstate definition (preserving YAML order).
	states, err := parseOrderedMap[yamlStateNode](node)
	if err != nil {
		return fmt.Errorf("parse states map: %w", err)
	}

	for _, skv := range states {
		parent := getOrCreate(State(skv.key))

		for _, childName := range skv.val.Children {
			child := getOrCreate(State(childName))
			if child.Parent != nil {
				return fmt.Errorf("state %s has multiple parents (%s and %s)",
					childName, child.Parent.Name, parent.Name)
			}
			child.Parent = parent
			parent.Children = append(parent.Children, child)
		}

		// Parse superstate transitions (self-loops — no from/to).
		for i, yt := range skv.val.Transitions {
			t, err := convertTransition(yt)
			if err != nil {
				return fmt.Errorf("superstate %s transition %d: %w", skv.key, i, err)
			}
			// Superstate transitions have no from/to in YAML; they're
			// inherited self-loops expanded by FlattenedTransitions.
			parent.Transitions = append(parent.Transitions, t)
		}
	}

	// Build roots: superstates with no parent.
	for _, skv := range states {
		node := actor.StateIndex[State(skv.key)]
		if node.Parent == nil && !node.IsLeaf() {
			actor.Roots = append(actor.Roots, node)
		}
	}

	return nil
}
