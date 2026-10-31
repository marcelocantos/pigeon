// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package protocol

// RuntimeFlattenedTransitions returns actor transitions excluding formal-only
// edges (TLC replay scaffolding). TLA+ export uses FlattenedTransitions.
func (a *Actor) RuntimeFlattenedTransitions() []Transition {
	return filterRuntimeTransitions(a.FlattenedTransitions())
}

// RuntimeFlattenedTransitions returns sub-machine transitions excluding formal-only edges.
func (m *SubMachine) RuntimeFlattenedTransitions() []Transition {
	return filterRuntimeTransitions(m.FlattenedTransitions())
}

func filterRuntimeTransitions(ts []Transition) []Transition {
	out := make([]Transition, 0, len(ts))
	for _, t := range ts {
		if !t.FormalOnly {
			out = append(out, t)
		}
	}
	return out
}

func (p *Protocol) varFormalOnly(name string) bool {
	for _, v := range p.Vars {
		if v.Name == name {
			return v.FormalOnly
		}
	}
	return false
}

// RuntimeVar returns true if the variable should appear in generated runtime machines.
func (p *Protocol) RuntimeVar(v VarDef) bool {
	return !v.FormalOnly
}

// RuntimeUpdates drops formal-only variable assignments from a transition.
func (p *Protocol) RuntimeUpdates(updates []VarUpdate) []VarUpdate {
	if len(updates) == 0 {
		return updates
	}
	out := make([]VarUpdate, 0, len(updates))
	for _, u := range updates {
		if !p.varFormalOnly(u.Var) {
			out = append(out, u)
		}
	}
	return out
}

// RuntimeSendFields drops send fields bound to formal-only variables (wire nonces are host-filled).
func (p *Protocol) RuntimeSendFields(fields map[string]string) map[string]string {
	if len(fields) == 0 {
		return fields
	}
	out := make(map[string]string, len(fields))
	for k, v := range fields {
		if p.varFormalOnly(v) {
			continue
		}
		out[k] = v
	}
	return out
}
