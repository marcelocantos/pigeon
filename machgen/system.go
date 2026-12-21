// Copyright 2026 The sqlpipe Authors
// SPDX-License-Identifier: Apache-2.0

package machgen

import (
	"fmt"
	"strings"
)

// The system model joins the roles' generated step operators with a
// network and an environment, both printed from the `system:` section.
// It is what sqlpipe's hand-written formal/Sync.tla is to its machines,
// for the part a description can state: which message goes where and
// carries what, what the network may do to it, what the world does, and
// what must hold. What commands and effects do to data the description
// does not say, so the model picks every effect outcome.

// sysScope prints a system expression: `Role.state`, `Role.<var>`,
// `quiet`, state names, symbols, the version constants and numbers.
type sysScope struct {
	p *Protocol
}

func (s sysScope) Name(ident string) (string, error) {
	if ident == "quiet" {
		return "Quiet", nil
	}
	for _, m := range s.p.machines() {
		if m.hasState(ident) || m.hasSymbol(ident) {
			return fmt.Sprintf("%q", ident), nil
		}
		if c, ok := m.Constants.Values[ident]; ok {
			return c.TLA, nil
		}
	}
	return "", fmt.Errorf("unknown name %q (a role's variable is written Role.name)", ident)
}

func (s sysScope) Qual(role, field string) (string, error) {
	m, ok := s.p.Machines.Values[role]
	if !ok {
		return "", fmt.Errorf("unknown machine %q", role)
	}
	if field == "state" {
		return role + "_state", nil
	}
	if m.Vars.Has(field) {
		return role + "_v." + field, nil
	}
	return "", fmt.Errorf("%s has no variable %q", role, field)
}

func (sysScope) Call(ident string) (string, error) {
	return "", fmt.Errorf("a system expression cannot call %s()", ident)
}

func (sysScope) Msg(field string) (string, error) {
	return "", fmt.Errorf("a system expression cannot read msg.%s", field)
}

func (sysScope) Not(x string) string                      { return tlaScope{}.Not(x) }
func (sysScope) Binary(op, l, r string) string            { return tlaScope{}.Binary(op, l, r) }
func (sysScope) Ternary(x Ternary, c, t, e string) string { return tlaScope{}.Ternary(x, c, t, e) }
func (sysScope) Bool(v bool) string                       { return tlaScope{}.Bool(v) }

func (s sysScope) arithmeticExpr(x Binary, l, r string) string {
	return newTLAScope(s.p.System.expressions).arithmeticExpr(x, l, r)
}
func (s sysScope) print(src string) (string, error) {
	e, err := s.p.System.expressions.expression(src)
	if err != nil {
		return "", err
	}
	return printExpr(e, s)
}

// emitSystem returns formal/<Name>System.tla and its configuration.
func emitSystem(p *Protocol) (map[string]string, error) {
	sys := p.System
	if sys == nil {
		return nil, nil
	}
	takenCount := 0
	scope := sysScope{p}
	var b strings.Builder
	var modules, stateVars []string
	for _, m := range p.machines() {
		modules = append(modules, m.Name+"Machine")
		stateVars = append(stateVars, m.Name+"_state", m.Name+"_v")
	}
	fmt.Fprintf(&b, "---- MODULE %sSystem ----\n", p.Name)
	fmt.Fprintf(&b, "\\* Generated from %s by machgen. Do not edit.\n\\*\n", baseName(p.Path))
	b.WriteString("\\* The roles' step operators joined by a network that delivers in any\n")
	b.WriteString("\\* order and may lose and repeat messages, with an environment that does\n")
	b.WriteString("\\* what the description's `system:` section says. Every effect outcome\n")
	b.WriteString("\\* is tried. `spent` counts what the network and the environment have\n")
	b.WriteString("\\* used of their budgets.\n\n")
	fmt.Fprintf(&b, "EXTENDS %s, Bags, TLC\n\n", strings.Join(modules, ", "))
	fmt.Fprintf(&b, "VARIABLES %s, net, spent\n\n", strings.Join(stateVars, ", "))
	fmt.Fprintf(&b, "roles == <<%s>>\nvars == <<%s, net, spent>>\n\n", strings.Join(stateVars, ", "), strings.Join(stateVars, ", "))

	b.WriteString("RECURSIVE AddAll(_, _)\nAddAll(bag, msgs) ==\n    IF msgs = <<>> THEN bag ELSE AddAll(bag (+) SetToBag({Head(msgs)}), Tail(msgs))\n\n")
	total := 0
	for _, m := range p.machines() {
		total += len(m.Transitions)
	}
	fmt.Fprintf(&b, "\\* The first time a run takes a transition, TLC says so. machgen reads that:\n\\* every transition must be taken by some run of the system, except the\n\\* ones marked unreachable, which none may take.\nASSUME \\A i \\in 1..%d : TLCSet(i, FALSE)\nTaken(role, name, index) ==\n    IF name \\notin DOMAIN index \\/ TLCGet(index[name]) THEN TRUE\n    ELSE TLCSet(index[name], TRUE) /\\ PrintT(<<\"machgen taken\", index[name]>>)\n\n", total)

	// The lowest version each message may be written at.
	if p.Versions != nil {
		b.WriteString("\\* The oldest version each message exists at.\nMsgSince(type) ==\n")
		first := true
		for _, name := range p.Messages.Keys {
			since := p.Messages.Values[name].Since
			if since == 0 {
				continue
			}
			lead := "    CASE "
			if !first {
				lead = "      [] "
			}
			first = false
			fmt.Fprintf(&b, "%stype = %q -> %d\n", lead, name, since)
		}
		if first {
			fmt.Fprintf(&b, "    %d\n\n", p.Versions.Base)
		} else {
			fmt.Fprintf(&b, "      [] OTHER -> %d\n\n", p.Versions.Base)
		}
	}

	// Budgets.
	var budgetFields []string
	if sys.Network.Lose > 0 {
		budgetFields = append(budgetFields, "lose |-> 0")
	}
	if sys.Network.Duplicate > 0 {
		budgetFields = append(budgetFields, "duplicate |-> 0")
	}
	for _, name := range sys.Environment.Keys {
		if sys.Environment.Values[name].Budget > 0 {
			budgetFields = append(budgetFields, name+" |-> 0")
		}
	}
	if len(budgetFields) == 0 {
		budgetFields = []string{"none |-> 0"}
	}

	b.WriteString("Init ==\n")
	for _, m := range p.machines() {
		n := m.Name
		ms := newTLAScope(m)
		fmt.Fprintf(&b, "    /\\ %s_state = %sInitialState\n", n, n)
		var binders, excepts []string
		for _, name := range m.Vars.Keys {
			configured := m.Vars.Values[name].Configured
			if len(configured) == 0 {
				continue
			}
			var values []string
			for _, src := range configured {
				text, err := ms.print(src)
				if err != nil {
					return nil, err
				}
				values = append(values, text)
			}
			binders = append(binders, fmt.Sprintf("c_%s \\in {%s}", name, strings.Join(values, ", ")))
			excepts = append(excepts, fmt.Sprintf("!.%s = c_%s", name, name))
		}
		if len(binders) == 0 {
			fmt.Fprintf(&b, "    /\\ %s_v = %sInitialVars\n", n, n)
		} else {
			fmt.Fprintf(&b, "    /\\ \\E %s :\n        %s_v = [%sInitialVars EXCEPT %s]\n", strings.Join(binders, ", "), n, n, strings.Join(excepts, ", "))
		}
	}
	fmt.Fprintf(&b, "    /\\ net = EmptyBag\n    /\\ spent = %s\n\n", tlaRecord(budgetFields))

	// One operator per role and event: take the step, whatever the
	// effects return, and put what it sends on the network.
	for _, m := range p.machines() {
		n := m.Name
		ms := tlaScope{m: m, vars: n + "_v", state: n + "_state"}
		var base []string
		for _, name := range m.Effects.Keys {
			base = append(base, fmt.Sprintf("%s |-> %q", name, m.Effects.Values[name].Outcomes[0]))
		}
		for _, name := range m.Externs.Keys {
			x := m.Externs.Values[name]
			value := m.tlaZero(x.Type)
			switch {
			case x.Mirrors != "":
				value = n + "_v." + x.Mirrors
			case x.Model != "":
				text, err := ms.print(x.Model)
				if err != nil {
					return nil, fmt.Errorf("extern %s model: %w", name, err)
				}
				value = text
			case x.Nonzero:
				value = "1"
			}
			base = append(base, fmt.Sprintf("%s |-> %s", name, value))
		}
		if len(base) == 0 {
			base = []string{"none |-> 0"}
		}
		fmt.Fprintf(&b, "%s_Fx == %s\n\n", n, tlaRecord(base))

		// Which transitions a run of the system takes, in TLC's registers.
		var takenIdx []string
		for _, t := range m.Transitions {
			takenCount++
			takenIdx = append(takenIdx, fmt.Sprintf("%s |-> %d", t.Name, takenCount))
		}
		fmt.Fprintf(&b, "%s_Taken == %s\n\n", n, tlaRecord(takenIdx))

		var others []string
		for _, o := range p.machines() {
			if o != m {
				others = append(others, o.Name+"_state", o.Name+"_v")
			}
		}
		for _, event := range m.Events.Keys {
			u, err := m.usesOf(event)
			if err != nil {
				return nil, err
			}
			var bind, fxEx []string
			for _, name := range m.Effects.Keys {
				if u.effects[name] {
					bind = append(bind, fmt.Sprintf("o_%s \\in %s%sOutcomes", name, n, camel(name)))
					fxEx = append(fxEx, fmt.Sprintf("!.%s = o_%s", name, name))
				}
			}
			for _, name := range m.Externs.Keys {
				x := m.Externs.Values[name]
				if u.externs[name] && x.Mirrors == "" && x.Model == "" {
					bind = append(bind, fmt.Sprintf("x_%s \\in %s", name, m.anyDomain(x.Type, x.Nonzero)))
					fxEx = append(fxEx, fmt.Sprintf("!.%s = x_%s", name, name))
				}
			}
			fx := n + "_Fx"
			if len(fxEx) > 0 {
				fx = fmt.Sprintf("[%s_Fx EXCEPT %s]", n, strings.Join(fxEx, ", "))
			}
			// A fact the event's transitions read that neither a message nor
			// the environment section supplies is the world's to choose.
			given := map[string]bool{}
			if name, ok := strings.CutPrefix(event, "recv_"); ok && p.Messages.Has(name) {
				given["proto"] = true
				for _, f := range p.Messages.Values[name].Fields.Keys {
					given[f] = true
					given["has_"+f] = true
				}
			}
			// Environment choices are bound at each entry, below.
			for _, name := range sys.Environment.Keys {
				e := sys.Environment.Values[name]
				if e.To == n && e.Event == event {
					for _, f := range m.Input.Keys {
						given[f] = true
					}
				}
			}
			var free []string
			for _, f := range m.Input.Keys {
				if u.fields[f] && !given[f] {
					bind = append(bind, fmt.Sprintf("m_%s \\in %s", f, m.anyDomain(m.Input.Values[f].Type, false)))
					free = append(free, fmt.Sprintf("!.%s = m_%s", f, f))
				}
			}
			msgText := "msg"
			if len(free) > 0 {
				msgText = fmt.Sprintf("[msg EXCEPT %s]", strings.Join(free, ", "))
			}
			fmt.Fprintf(&b, "%s_On_%s(msg, rest) ==\n", n, event)
			indent := "    "
			if len(bind) > 0 {
				fmt.Fprintf(&b, "    \\E %s :\n", strings.Join(bind, ", "))
				indent = "      "
			}
			fmt.Fprintf(&b, "%sLET step == %sStep(%s_state, %s_v, %q, %s, %s) IN\n", indent, n, n, n, event, msgText, fx)
			if p.Versions != nil && m.hasMessages() {
				fmt.Fprintf(&b, "%s/\\ Assert(\\A i \\in DOMAIN step.sends :\n%s          /\\ step.sends[i].proto >= MsgSince(step.sends[i].type)\n%s          /\\ step.sends[i].proto <= %d,\n", indent, indent, indent, p.Versions.Current)
				fmt.Fprintf(&b, "%s          <<\"a message is sent at a version it does not exist at\", %q, step>>)\n", indent, event)
			}
			// A refusal consumes the delivery. The machine returns unchanged state.
			fmt.Fprintf(&b, "%s/\\ Taken(%q, step.transition, %s_Taken)\n", indent, n, n)
			fmt.Fprintf(&b, "%s/\\ %s_state' = step.next\n%s/\\ %s_v' = step.vars\n", indent, n, indent, n)
			if m.hasMessages() {
				fmt.Fprintf(&b, "%s/\\ net' = AddAll(rest, step.sends)\n", indent)
			} else {
				fmt.Fprintf(&b, "%s/\\ net' = rest\n", indent)
			}
			if len(others) > 0 {
				fmt.Fprintf(&b, "%s/\\ UNCHANGED <<%s>>\n", indent, strings.Join(others, ", "))
			}
			b.WriteString("\n")
		}
	}

	// Next.
	b.WriteString("\\* One step of the system. A patient timer runs out only when nothing is in\n\\* flight, which is a timeout long enough to mean a loss.\nStep(patient) ==\n")
	spend := func(name string) string {
		return fmt.Sprintf("spent' = [spent EXCEPT !.%s = @ + 1]", name)
	}
	for _, name := range p.Messages.Keys {
		msg := p.Messages.Values[name]
		to := p.Machines.Values[msg.To]
		fields := msg.Fields.Keys
		if p.Versions != nil {
			fields = append([]string{"proto"}, fields...)
		}
		var excepts []string
		for _, f := range fields {
			excepts = append(excepts, fmt.Sprintf("!.%s = m.%s", f, f))
			if f != "proto" {
				test := "TRUE"
				if since := msg.Fields.Values[f].Since; since > 0 {
					test = fmt.Sprintf("m.proto >= %d", since)
				}
				excepts = append(excepts, "!.has_"+f+" = "+test)
			}
		}
		input := to.Name + "NoInput"
		if len(excepts) > 0 {
			input = fmt.Sprintf("[%sNoInput EXCEPT %s]", to.Name, strings.Join(excepts, ", "))
		}
		fmt.Fprintf(&b, "    \\* %s: %s to %s\n", name, msg.From, msg.To)
		fmt.Fprintf(&b, "    \\/ \\E m \\in BagToSet(net) :\n         /\\ m.type = %q\n         /\\ %s_On_recv_%s(%s, net (-) SetToBag({m}))\n         /\\ UNCHANGED spent\n", name, to.Name, name, input)
		if sys.Network.Duplicate > 0 {
			fmt.Fprintf(&b, "    \\/ \\E m \\in BagToSet(net) :\n         /\\ m.type = %q\n         /\\ spent.duplicate < %d\n         /\\ %s_On_recv_%s(%s, net)\n         /\\ %s\n", name, sys.Network.Duplicate, to.Name, name, input, spend("duplicate"))
		}
	}
	if sys.Network.Lose > 0 {
		fmt.Fprintf(&b, "    \\* a message is lost\n    \\/ \\E m \\in BagToSet(net) :\n         /\\ spent.lose < %d\n         /\\ net' = net (-) SetToBag({m})\n         /\\ %s\n         /\\ UNCHANGED roles\n", sys.Network.Lose, spend("lose"))
	}
	var quiet []string
	quiet = append(quiet, "net = EmptyBag")
	for _, m := range p.machines() {
		for _, t := range m.Timers.Keys {
			fmt.Fprintf(&b, "    \\* %s's timer %s runs out\n    \\/ /\\ %s_v.%s_armed\n       /\\ (patient => net = EmptyBag)\n       /\\ %s_On_%s_fired(%sNoInput, net)\n       /\\ UNCHANGED spent\n", m.Name, t, m.Name, t, m.Name, t, m.Name)
			quiet = append(quiet, fmt.Sprintf("~%s_v.%s_armed", m.Name, t))
		}
	}
	for _, name := range sys.Environment.Keys {
		e := sys.Environment.Values[name]
		fmt.Fprintf(&b, "    \\* %s", name)
		if e.Desc != "" {
			fmt.Fprintf(&b, ": %s", e.Desc)
		}
		b.WriteString("\n    \\/ ")
		lead := ""
		when := ""
		if e.When != "" {
			text, err := scope.print(e.When)
			if err != nil {
				return nil, err
			}
			when = text
			fmt.Fprintf(&b, "/\\ %s\n", text)
			lead = "       "
		}
		if e.Budget > 0 {
			fmt.Fprintf(&b, "%s/\\ spent.%s < %d\n", lead, name, e.Budget)
			lead = "       "
		}
		var excepts, bind []string
		role := p.Machines.Values[e.To]
		uses, err := role.usesOf(e.Event)
		if err != nil {
			return nil, err
		}
		for _, f := range role.Input.Keys {
			if _, ok := e.Fields[f]; !ok && uses.fields[f] {
				bind = append(bind, "env_"+f+" \\in "+role.anyDomain(role.Input.Values[f].Type, false))
				excepts = append(excepts, "!."+f+" = env_"+f)
			}
			if src, ok := e.Fields[f]; ok {
				text, err := scope.print(src)
				if err != nil {
					return nil, err
				}
				excepts = append(excepts, fmt.Sprintf("!.%s = %s", f, text))
			}
		}
		if len(bind) > 0 {
			fmt.Fprintf(&b, "%s/\\ \\E %s :\n", lead, strings.Join(bind, ", "))
			lead = "         "
		}
		input := e.To + "NoInput"
		if len(excepts) > 0 {
			input = fmt.Sprintf("[%sNoInput EXCEPT %s]", e.To, strings.Join(excepts, ", "))
		}
		rest := "net"
		if e.Clears {
			rest = "EmptyBag"
		}
		fmt.Fprintf(&b, "%s/\\ %s_On_%s(%s, %s)\n", lead, e.To, e.Event, input, rest)
		if e.Budget > 0 {
			fmt.Fprintf(&b, "       /\\ %s\n", spend(name))
		} else {
			b.WriteString("       /\\ UNCHANGED spent\n")
		}
		if e.Owed {
			if when == "" {
				return nil, fmt.Errorf("environment %s: owed needs a when (it would never be quiet)", name)
			}
			quiet = append(quiet, "~"+when)
		}
	}
	b.WriteString("\nNext == Step(FALSE)\n\nSpec == Init /\\ [][Next]_vars\n\n")
	b.WriteString("\\* With patient timers, and never stopping while a step is possible.\nPatientSpec == Init /\\ [][Step(TRUE)]_vars /\\ WF_vars(Step(TRUE))\n\n")

	b.WriteString("\\* Nothing is in flight, no timer is running and the environment owes\n\\* nothing: the system stays as it is until the world acts again.\n")
	fmt.Fprintf(&b, "Quiet ==\n    /\\ %s\n\n", strings.Join(quiet, "\n    /\\ "))

	var cfg strings.Builder
	fmt.Fprintf(&cfg, "\\* Generated by machgen from %s.\nSPECIFICATION Spec\nCHECK_DEADLOCK FALSE\n", baseName(p.Path))
	// Capacity is how many messages in flight are followed; Counted is how
	// far the counters are. The system model stops looking past either.
	capacity, counted := false, false
	if sys.Network.Capacity > 0 {
		capacity = true
		fmt.Fprintf(&b, "\\* Messages in flight are followed this far.\nCapacity == BagCardinality(net) <= %d\n\n", sys.Network.Capacity)
	}
	var finite []string
	for _, m := range p.machines() {
		for _, k := range m.Vars.Keys {
			typ := m.Vars.Values[k].Type
			if !numeric(typ) {
				continue
			}
			key := m.Name + "." + k
			limit := m.bound(typ)
			if sys.Bounds.Has(key) {
				limit = sys.Bounds.Values[key]
			}
			for _, prop := range sys.Properties {
				if prop.Within.Has(key) {
					limit = max(limit, prop.Within.Values[key]+1)
				}
			}
			finite = append(finite, fmt.Sprintf("%s_v.%s \\in (0 - %d)..%d", m.Name, k, limit, limit))
		}
	}
	if len(finite) > 0 {
		fmt.Fprintf(&b, "Finite == %s\n\n", strings.Join(finite, " /\\ "))
	}
	if len(sys.Bounds.Keys) > 0 {
		counted = true
		var bounds []string
		for _, key := range sys.Bounds.Keys {
			text, err := scope.print(key)
			if err != nil {
				return nil, err
			}
			bounds = append(bounds, fmt.Sprintf("%s <= %d", text, sys.Bounds.Values[key]))
		}
		fmt.Fprintf(&b, "\\* Counters are followed this far.\nCounted == %s\n\n", strings.Join(bounds, " /\\ "))
	}
	if capacity || counted || len(finite) > 0 {
		cfg.WriteString("\nCONSTRAINTS\n")
		if len(finite) > 0 {
			cfg.WriteString("    Finite\n")
		}
		if capacity {
			cfg.WriteString("    Capacity\n")
		}
		if counted {
			cfg.WriteString("    Counted\n")
		}
	}
	var settles strings.Builder
	var withins []string
	invariants := 0
	for _, prop := range sys.Properties {
		if prop.Kind != "settles" {
			invariants++
		}
	}
	if invariants > 0 {
		cfg.WriteString("\nINVARIANTS\n")
	}
	for _, prop := range sys.Properties {
		text, err := scope.print(prop.Expr)
		if err != nil {
			return nil, err
		}
		for _, line := range wrapWords(prop.Desc, 74) {
			b.WriteString("\\* " + line + "\n")
		}
		if prop.Kind == "settles" {
			fmt.Fprintf(&b, "Settles_%s ==\n    <>[](%s)\n\n", prop.Name, text)
			fmt.Fprintf(&settles, "    Settles_%s\n", prop.Name)
			if len(prop.Within.Keys) > 0 {
				var within []string
				for _, key := range prop.Within.Keys {
					counter, err := scope.print(key)
					if err != nil {
						return nil, err
					}
					within = append(within, fmt.Sprintf("%s <= %d", counter, prop.Within.Values[key]))
				}
				fmt.Fprintf(&b, "\\* With patient timers it has come to rest before any of these is passed.\nWithin_%s == %s\n\n", prop.Name, strings.Join(within, " /\\ "))
				withins = append(withins, "    Within_"+prop.Name+"\n")
			}
			continue
		}
		fmt.Fprintf(&b, "Inv_%s ==\n    %s\n\n", prop.Name, text)
		fmt.Fprintf(&cfg, "    Inv_%s\n", prop.Name)
	}
	b.WriteString("====\n")
	files := map[string]string{
		p.Name + "System.tla": b.String(),
		p.Name + "System.cfg": cfg.String(),
	}
	if settles.Len() > 0 {
		// The same system with patient timers and fairness, in a module of
		// its own so that each check has one configuration.
		files[p.Name+"Settles.tla"] = fmt.Sprintf("---- MODULE %sSettles ----\n\\* Generated by machgen from %s. Do not edit.\n\\* %sSystem with patient timers, never stopping while a step is possible:\n\\* what it must come to and stay at.\nEXTENDS %sSystem\n====\n", p.Name, baseName(p.Path), p.Name, p.Name)
		bounded := ""
		if len(finite) > 0 {
			bounded += "\nCONSTRAINT Finite\n"
		}
		if capacity {
			bounded += "\nCONSTRAINT Capacity\n"
		}
		if len(withins) > 0 {
			bounded += "\nINVARIANTS\n" + strings.Join(withins, "")
		}
		files[p.Name+"Settles.cfg"] = fmt.Sprintf("\\* Generated by machgen from %s.\nSPECIFICATION PatientSpec\nCHECK_DEADLOCK FALSE\n%s\nPROPERTIES\n%s", baseName(p.Path), bounded, settles.String())
	}
	return files, nil
}

func baseName(path string) string {
	if i := strings.LastIndex(path, "/"); i >= 0 {
		return path[i+1:]
	}
	return path
}
