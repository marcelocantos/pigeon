// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Package pigeonconv turns a protocol written for pigeon's protogen
// (protocol/*.yaml) into a machgen description. It is a migration tool:
// run once per protocol, read the notes, then the machgen file is the
// source.
//
// What moves over unchanged: actors, states, messages, events, the order
// of transitions, sends, and the commands and actions a transition names.
//
// What changes meaning, because protogen wrote it as TLA+ text that only
// the model read:
//
//   - A guard whose expression reads only the actor's own variables
//     becomes a guard expression, printed into every language. In pigeon
//     it was a callback each executor wrote by hand.
//   - Any other guard (TRUE, FALSE, or one that reads what the actor does
//     not hold) becomes a fact the executor supplies with the event, which
//     is what pigeon's callback already was.
//   - An update the actor's own variables can express is generated. One
//     that cannot (symbolic cryptography, sets) is dropped with its
//     variable: that state is the executor's, as it already was ("set by
//     action").
//   - `do:` actions become commands, emitted before the transition's own.
//   - An invariant that still has all its variables becomes a system
//     property. The rest are listed in the notes.
package pigeonconv

import (
	"fmt"
	"sort"
	"strings"
	"unicode"

	"github.com/marcelocantos/pigeon/protocol"
)

// Result is the converted description and what a person must know about
// the conversion.
type Result struct {
	YAML  string
	Notes []string
}

type actorInfo struct {
	name  string // machgen name
	actor protocol.Actor
	owned map[string]bool // variables its transitions update and can express
	trans []protocol.Transition
}

type converter struct {
	p         *protocol.Protocol
	vars      map[string]protocol.VarDef
	constants map[string]string // variable no transition updates -> its number
	ops       map[string]protocol.Operator
	symbols   []string
	symSeen   map[string]bool
	notes     []string
	owner     map[string]string // variable -> machgen machine that owns it
	dropped   map[string]bool
}

func camel(s string) string {
	var b strings.Builder
	for _, part := range strings.FieldsFunc(s, func(r rune) bool { return r == '_' || r == ' ' || r == '-' }) {
		b.WriteString(strings.ToUpper(part[:1]) + part[1:])
	}
	return b.String()
}

func snake(s string) string {
	var b strings.Builder
	for i, r := range s {
		if unicode.IsUpper(r) {
			if i > 0 && !unicode.IsUpper(rune(s[i-1])) {
				b.WriteByte('_')
			}
			b.WriteRune(unicode.ToLower(r))
		} else if r == ' ' || r == '-' {
			b.WriteByte('_')
		} else {
			b.WriteRune(r)
		}
	}
	return b.String()
}

func (c *converter) note(format string, args ...any) {
	c.notes = append(c.notes, fmt.Sprintf(format, args...))
}

func (c *converter) symbol(s string) string {
	// A symbol may not be spelt as a word of the expression language.
	if s == "true" || s == "false" {
		if !c.symSeen["is_"+s] {
			c.note("the symbol %q is spelt is_%s (true and false are the expression language's booleans)", s, s)
		}
		s = "is_" + s
	}
	if !c.symSeen[s] {
		c.symSeen[s] = true
		c.symbols = append(c.symbols, s)
	}
	return s
}

func eventName(t protocol.Transition) string {
	if t.On.Kind == protocol.TriggerRecv {
		return "recv_" + string(t.On.Msg)
	}
	return snake(t.On.Desc)
}

func flat(a protocol.Actor) []protocol.Transition { return a.FlattenedTransitions() }

func states(a protocol.Actor) []string {
	seen := map[string]bool{}
	var out []string
	add := func(s protocol.State) {
		if !seen[string(s)] {
			seen[string(s)] = true
			out = append(out, string(s))
		}
	}
	add(a.Initial)
	for _, t := range flat(a) {
		add(t.From)
		add(t.To)
	}
	return out
}

// Convert converts one protocol.
func Convert(p *protocol.Protocol) (*Result, error) {
	c := &converter{p: p, vars: map[string]protocol.VarDef{}, constants: map[string]string{},
		ops: map[string]protocol.Operator{}, symSeen: map[string]bool{}, owner: map[string]string{}, dropped: map[string]bool{}}
	for _, v := range p.Vars {
		c.vars[v.Name] = v
	}
	for _, op := range p.Operators {
		c.ops[op.Name] = op
	}
	var actors []*actorInfo
	updated := map[string][]string{}
	for _, a := range p.Actors {
		if a.IsComposed() {
			return nil, fmt.Errorf("actor %s is composed of sub-machines: not converted yet", a.Name)
		}
		info := &actorInfo{name: camel(a.Name), actor: a, owned: map[string]bool{}, trans: flat(a)}
		for _, t := range info.trans {
			for _, u := range t.Updates {
				if !info.owned[u.Var] {
					info.owned[u.Var] = true
					updated[u.Var] = append(updated[u.Var], info.name)
				}
			}
		}
		actors = append(actors, info)
	}
	// A variable nothing updates is a constant if it is a number.
	for _, v := range p.Vars {
		if len(updated[v.Name]) == 0 {
			if n := strings.TrimSpace(v.Initial); isNumber(n) {
				c.constants[v.Name] = n
			}
		}
	}
	for name, owners := range updated {
		if len(owners) > 1 {
			sort.Strings(owners)
			c.note("variable %s is written by %s: a machine's variables are its own, so it was dropped; give each side its own", name, strings.Join(owners, " and "))
			c.dropped[name] = true
			for _, info := range actors {
				delete(info.owned, name)
			}
		} else {
			c.owner[name] = owners[0]
		}
	}
	// Drop a variable when any update of it cannot be expressed. Dropping
	// one may strand another that reads it, so repeat until nothing moves.
	for changed := true; changed; {
		changed = false
		for _, info := range actors {
			for _, t := range info.trans {
				for _, u := range t.Updates {
					if !info.owned[u.Var] {
						continue
					}
					if _, err := c.expr(u.Expr, info, nil); err != nil {
						c.note("%s: variable %s is the executor's, as before: its update `%s` cannot be generated (%v)", info.name, u.Var, u.Expr, err)
						delete(info.owned, u.Var)
						delete(c.owner, u.Var)
						c.dropped[u.Var] = true
						changed = true
					}
				}
			}
		}
	}

	var b strings.Builder
	fmt.Fprintf(&b, "# Converted from pigeon's protocol/%s.yaml by machgen/pigeonconv.\n", strings.ToLower(p.Name))
	b.WriteString("# The notes of the conversion are in the file beside this one.\n")
	fmt.Fprintf(&b, "name: %s\n", p.Name)

	var body strings.Builder
	body.WriteString("\nmessages:\n")
	actorName := map[string]string{}
	for _, info := range actors {
		actorName[info.actor.Name] = info.name
	}
	for _, m := range p.Messages {
		fmt.Fprintf(&body, "  %s: {from: %s, to: %s, desc: %s}\n", m.Type, actorName[m.From], actorName[m.To], quote(m.Desc))
	}

	body.WriteString("\nmachines:\n")
	guardExpr := map[protocol.GuardID]string{}
	for _, g := range p.Guards {
		guardExpr[g.ID] = g.Expr
	}
	env := &strings.Builder{}
	for _, info := range actors {
		if err := c.machine(&body, env, info, guardExpr); err != nil {
			return nil, err
		}
	}

	// The system: pigeon's model delivers every message and lets every
	// internal event happen whenever its state allows.
	var sys strings.Builder
	sys.WriteString("\nsystem:\n")
	if p.ChannelBound > 0 {
		fmt.Fprintf(&sys, "  network: {capacity: %d}\n", p.ChannelBound)
	}
	sys.WriteString("  environment:\n" + env.String())
	var props []string
	for _, prop := range p.Properties {
		if prop.Kind != protocol.Invariant {
			c.note("property %s is a liveness property: machgen's system model checks invariants only, so it was not converted", prop.Name)
			continue
		}
		text, err := c.expr(prop.Expr, nil, nil)
		if err != nil {
			c.note("property %s was not converted (%v)", prop.Name, err)
			continue
		}
		props = append(props, fmt.Sprintf("    - name: %s\n      kind: invariant\n      expr: %s\n      desc: %s\n", prop.Name, quote(text), quote(prop.Desc)))
	}
	if len(props) > 0 {
		sys.WriteString("  properties:\n" + strings.Join(props, ""))
	}

	if len(c.symbols) > 0 {
		fmt.Fprintf(&b, "symbols: [%s]\n", strings.Join(c.symbols, ", "))
	}
	b.WriteString(body.String())
	b.WriteString(sys.String())
	return &Result{YAML: b.String(), Notes: c.notes}, nil
}

func isNumber(s string) bool {
	if s == "" {
		return false
	}
	for _, r := range s {
		if !unicode.IsDigit(r) {
			return false
		}
	}
	return true
}

func quote(s string) string {
	return "'" + strings.ReplaceAll(s, "'", "''") + "'"
}

func (c *converter) varType(v protocol.VarDef) (string, bool) {
	switch v.Type {
	case protocol.VarInt:
		return "int", true
	case protocol.VarBool:
		return "bool", true
	case protocol.VarString, "":
		return "sym", true
	}
	return "", false
}

func (c *converter) machine(b, env *strings.Builder, info *actorInfo, guardExpr map[protocol.GuardID]string) error {
	p := c.p
	fmt.Fprintf(b, "  %s:\n    states: [%s]\n    initial: %s\n    reject_unhandled: true\n", info.name, strings.Join(states(info.actor), ", "), info.actor.Initial)

	// Constants the actor's expressions read.
	used := map[string]bool{}
	facts := map[string]bool{}
	var factOrder []string
	guardText := map[protocol.GuardID]string{}
	for _, t := range info.trans {
		if t.Guard == "" {
			continue
		}
		if _, done := guardText[t.Guard]; done {
			continue
		}
		src := strings.TrimSpace(guardExpr[t.Guard])
		text, err := c.expr(src, info, used)
		if src == "TRUE" || src == "FALSE" {
			err = fmt.Errorf("it is the constant %s in the model, and a callback in the executors", src)
		}
		if err != nil {
			guardText[t.Guard] = "msg." + string(t.Guard)
			if !facts[string(t.Guard)] {
				facts[string(t.Guard)] = true
				factOrder = append(factOrder, string(t.Guard))
				c.note("%s: guard %s is a fact the executor supplies (%v)", info.name, t.Guard, err)
			}
			continue
		}
		guardText[t.Guard] = text
	}
	var varLines []string
	for _, v := range p.Vars {
		if !info.owned[v.Name] {
			continue
		}
		typ, ok := c.varType(v)
		if !ok {
			return fmt.Errorf("variable %s: type %s", v.Name, v.Type)
		}
		init, err := c.expr(v.Initial, info, used)
		if err != nil {
			return fmt.Errorf("variable %s initial: %w", v.Name, err)
		}
		varLines = append(varLines, fmt.Sprintf("      %s: {type: %s, initial: %s, desc: %s}\n", v.Name, typ, quote(init), quote(v.Desc)))
	}
	type row struct {
		t       protocol.Transition
		updates []string
	}
	var rows []row
	for _, t := range info.trans {
		r := row{t: t}
		for _, u := range t.Updates {
			if !info.owned[u.Var] {
				continue
			}
			text, err := c.expr(u.Expr, info, used)
			if err != nil {
				return fmt.Errorf("update of %s: %w", u.Var, err)
			}
			r.updates = append(r.updates, fmt.Sprintf("%s: %s", u.Var, quote(text)))
		}
		rows = append(rows, r)
	}
	var names []string
	for name := range used {
		names = append(names, name)
	}
	sort.Strings(names)
	if len(names) > 0 {
		b.WriteString("    constants:\n")
		for _, name := range names {
			fmt.Fprintf(b, "      %s: {cpp: '%s', tla: '%s', desc: %s}\n", name, c.constants[name], c.constants[name], quote(c.vars[name].Desc))
		}
	}
	if len(varLines) > 0 {
		b.WriteString("    vars:\n" + strings.Join(varLines, ""))
	}
	if len(factOrder) > 0 {
		b.WriteString("    input:\n")
		for _, f := range factOrder {
			fmt.Fprintf(b, "      %s: {type: bool, desc: %s}\n", f, quote("guard "+f+": "+guardExpr[protocol.GuardID(f)]))
		}
	}

	// Commands: actions, then emitted commands.
	var cmds []string
	seenCmd := map[string]bool{}
	events := []string{}
	seenEvent := map[string]bool{}
	for _, t := range info.trans {
		if t.Do != "" && !seenCmd[string(t.Do)] {
			seenCmd[string(t.Do)] = true
			cmds = append(cmds, string(t.Do))
		}
		for _, e := range t.Emits {
			if !seenCmd[string(e)] {
				seenCmd[string(e)] = true
				cmds = append(cmds, string(e))
			}
		}
		if t.On.Kind == protocol.TriggerInternal && !seenEvent[eventName(t)] {
			seenEvent[eventName(t)] = true
			events = append(events, eventName(t))
		}
	}
	if len(cmds) > 0 {
		b.WriteString("    commands:\n")
		for _, name := range cmds {
			fmt.Fprintf(b, "      %s: {desc: %s}\n", name, quote(name))
		}
	}
	if len(events) > 0 {
		b.WriteString("    events:\n")
		for _, name := range events {
			fmt.Fprintf(b, "      %s: {desc: %s}\n", name, quote(name))
			fmt.Fprintf(env, "    %s_%s: {to: %s, event: %s, free: true}\n", strings.ToLower(info.name), name, info.name, name)
		}
	}
	b.WriteString("    transitions:\n")
	usedName := map[string]int{}
	for _, r := range rows {
		t := r.t
		name := snake(string(t.From)) + "_" + eventName(t)
		if t.Guard != "" {
			name += "_" + string(t.Guard)
		}
		usedName[name]++
		if usedName[name] > 1 {
			name = fmt.Sprintf("%s_%d", name, usedName[name])
		}
		fmt.Fprintf(b, "      - name: %s\n        on: %s\n        from: [%s]\n", name, eventName(t), t.From)
		if t.On.Kind == protocol.TriggerRecv && !c.sent(t.On.Msg) {
			b.WriteString("        unreachable: true\n")
			c.note("%s: %s is marked unreachable: nothing in the protocol sends %s", info.name, name, t.On.Msg)
		}
		if t.Guard != "" {
			fmt.Fprintf(b, "        guard: %s\n", quote(guardText[t.Guard]))
		}
		fmt.Fprintf(b, "        to: %s\n", t.To)
		if len(r.updates) > 0 {
			fmt.Fprintf(b, "        updates: {%s}\n", strings.Join(r.updates, ", "))
		}
		var emits []string
		if t.Do != "" {
			emits = append(emits, string(t.Do))
		}
		for _, e := range t.Emits {
			emits = append(emits, string(e))
		}
		if len(emits) > 0 {
			fmt.Fprintf(b, "        emits: [%s]\n", strings.Join(emits, ", "))
		}
		var sends []string
		for _, s := range t.Sends {
			sends = append(sends, string(s.Msg))
		}
		if len(sends) > 0 {
			fmt.Fprintf(b, "        sends: [%s]\n", strings.Join(sends, ", "))
		}
	}
	return nil
}

// ── pigeon's TLA+ expression text, as a machgen expression ────────────

type tlaParser struct {
	c    *converter
	info *actorInfo        // nil for a system property
	used map[string]bool   // constants read
	env  map[string]string // operator parameters
	toks []string
	pos  int
}

func tokenize(src string) ([]string, error) {
	var toks []string
	for i := 0; i < len(src); {
		ch := src[i]
		switch {
		case ch == ' ' || ch == '\n' || ch == '\t':
			i++
		case ch == '"':
			j := strings.IndexByte(src[i+1:], '"')
			if j < 0 {
				return nil, fmt.Errorf("unterminated string")
			}
			toks = append(toks, src[i:i+j+2])
			i += j + 2
		case unicode.IsDigit(rune(ch)):
			j := i
			for j < len(src) && unicode.IsDigit(rune(src[j])) {
				j++
			}
			toks = append(toks, src[i:j])
			i = j
		case unicode.IsLetter(rune(ch)) || ch == '_':
			j := i
			for j < len(src) && (unicode.IsLetter(rune(src[j])) || unicode.IsDigit(rune(src[j])) || src[j] == '_') {
				j++
			}
			toks = append(toks, src[i:j])
			i = j
		default:
			matched := false
			for _, op := range []string{"/\\", "\\/", "/=", "<=", ">=", "=>", "\\in", "=", "<", ">", "+", "-", "~", "(", ")", ",", "{", "}"} {
				if strings.HasPrefix(src[i:], op) {
					toks = append(toks, op)
					i += len(op)
					matched = true
					break
				}
			}
			if !matched {
				return nil, fmt.Errorf("it uses %q", string(ch))
			}
		}
	}
	return toks, nil
}

func (c *converter) expr(src string, info *actorInfo, used map[string]bool) (string, error) {
	return c.exprEnv(src, info, used, nil)
}

func (c *converter) exprEnv(src string, info *actorInfo, used map[string]bool, env map[string]string) (string, error) {
	toks, err := tokenize(src)
	if err != nil {
		return "", err
	}
	p := &tlaParser{c: c, info: info, used: used, env: env, toks: toks}
	text, err := p.implies()
	if err != nil {
		return "", err
	}
	if p.pos != len(p.toks) {
		return "", fmt.Errorf("it uses %q", p.toks[p.pos])
	}
	return text, nil
}

func (p *tlaParser) peek() string {
	if p.pos < len(p.toks) {
		return p.toks[p.pos]
	}
	return ""
}

func (p *tlaParser) accept(tok string) bool {
	if p.peek() == tok {
		p.pos++
		return true
	}
	return false
}

func (p *tlaParser) implies() (string, error) {
	if p.accept("IF") {
		cond, err := p.implies()
		if err != nil {
			return "", err
		}
		if !p.accept("THEN") {
			return "", fmt.Errorf("IF without THEN")
		}
		then, err := p.implies()
		if err != nil {
			return "", err
		}
		if !p.accept("ELSE") {
			return "", fmt.Errorf("IF without ELSE")
		}
		els, err := p.implies()
		if err != nil {
			return "", err
		}
		return "(" + cond + " ? " + then + " : " + els + ")", nil
	}
	left, err := p.or()
	if err != nil {
		return "", err
	}
	if p.accept("=>") {
		right, err := p.implies()
		if err != nil {
			return "", err
		}
		return "(!(" + left + ") || " + right + ")", nil
	}
	return left, nil
}

func (p *tlaParser) or() (string, error) {
	left, err := p.and()
	if err != nil {
		return "", err
	}
	for p.accept("\\/") {
		right, err := p.and()
		if err != nil {
			return "", err
		}
		left = "(" + left + " || " + right + ")"
	}
	return left, nil
}

func (p *tlaParser) and() (string, error) {
	left, err := p.cmp()
	if err != nil {
		return "", err
	}
	for p.accept("/\\") {
		right, err := p.cmp()
		if err != nil {
			return "", err
		}
		left = "(" + left + " && " + right + ")"
	}
	return left, nil
}

func (p *tlaParser) cmp() (string, error) {
	left, err := p.sum()
	if err != nil {
		return "", err
	}
	if p.accept("\\in") {
		if !p.accept("{") {
			return "", fmt.Errorf("it uses a set that is not written out")
		}
		var alts []string
		for {
			item, err := p.sum()
			if err != nil {
				return "", err
			}
			alts = append(alts, left+" == "+item)
			if p.accept("}") {
				break
			}
			if !p.accept(",") {
				return "", fmt.Errorf("unfinished set")
			}
		}
		return "(" + strings.Join(alts, " || ") + ")", nil
	}
	ops := map[string]string{"=": "==", "/=": "!=", "<": "<", "<=": "<=", ">": ">", ">=": ">="}
	if op, ok := ops[p.peek()]; ok {
		p.pos++
		right, err := p.sum()
		if err != nil {
			return "", err
		}
		return "(" + left + " " + op + " " + right + ")", nil
	}
	return left, nil
}

func (p *tlaParser) sum() (string, error) {
	left, err := p.unary()
	if err != nil {
		return "", err
	}
	for p.peek() == "+" || p.peek() == "-" {
		op := p.peek()
		p.pos++
		right, err := p.unary()
		if err != nil {
			return "", err
		}
		left = "(" + left + " " + op + " " + right + ")"
	}
	return left, nil
}

func (p *tlaParser) unary() (string, error) {
	if p.accept("~") {
		x, err := p.unary()
		return "!(" + x + ")", err
	}
	return p.primary()
}

func (p *tlaParser) primary() (string, error) {
	tok := p.peek()
	if tok == "" {
		return "", fmt.Errorf("unexpected end")
	}
	p.pos++
	c := p.c
	switch {
	case tok == "(":
		e, err := p.implies()
		if err != nil {
			return "", err
		}
		if !p.accept(")") {
			return "", fmt.Errorf("expected )")
		}
		return e, nil
	case tok == "TRUE":
		return "true", nil
	case tok == "FALSE":
		return "false", nil
	case tok[0] == '"':
		return c.symbol(tok[1 : len(tok)-1]), nil
	case isNumber(tok):
		return tok, nil
	case unicode.IsLetter(rune(tok[0])) || tok[0] == '_':
		if text, ok := p.env[tok]; ok {
			return text, nil
		}
		if op, ok := c.ops[tok]; ok && p.peek() == "(" {
			p.pos++
			var args []string
			for !p.accept(")") {
				arg, err := p.implies()
				if err != nil {
					return "", err
				}
				args = append(args, arg)
				p.accept(",")
			}
			params := strings.Split(op.Params, ",")
			if len(params) != len(args) {
				return "", fmt.Errorf("operator %s takes %d arguments", tok, len(params))
			}
			env := map[string]string{}
			for i, name := range params {
				env[strings.TrimSpace(name)] = args[i]
			}
			return c.exprEnv(op.Expr, p.info, p.used, env)
		}
		if n, ok := c.constants[tok]; ok {
			if p.info == nil {
				return n, nil
			}
			if p.used != nil {
				p.used[tok] = true
			}
			return tok, nil
		}
		if p.info != nil {
			if p.info.owned[tok] {
				return tok, nil
			}
			if _, isVar := c.vars[tok]; isVar {
				return "", fmt.Errorf("it reads %s, which %s does not hold", tok, p.info.name)
			}
			return "", fmt.Errorf("it uses %s", tok)
		}
		// A system property: actor_state, actor_State, or an owned variable.
		for _, a := range c.p.Actors {
			if tok == a.Name+"_state" {
				return camel(a.Name) + ".state", nil
			}
			if rest, ok := strings.CutPrefix(tok, a.Name+"_"); ok {
				for _, s := range states(a) {
					if s == rest {
						return s, nil
					}
				}
			}
		}
		if owner, ok := c.owner[tok]; ok {
			return owner + "." + tok, nil
		}
		if c.dropped[tok] {
			return "", fmt.Errorf("it reads %s, which no machine holds now", tok)
		}
		return "", fmt.Errorf("it uses %s", tok)
	}
	return "", fmt.Errorf("it uses %q", tok)
}

// sent reports whether any actor's transition sends msg.
func (c *converter) sent(msg protocol.MsgType) bool {
	for _, a := range c.p.Actors {
		for _, t := range a.FlattenedTransitions() {
			for _, s := range t.Sends {
				if s.Msg == msg {
					return true
				}
			}
		}
	}
	return false
}
