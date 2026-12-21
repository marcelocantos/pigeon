// Copyright 2026 The sqlpipe Authors
// SPDX-License-Identifier: Apache-2.0

package machgen

import (
	"fmt"
	"strings"
)

// The Go output is the same pure step function as the C++ output, from
// the same definition: enums, the variables, the facts, and
//
//	<Name>StepOf(state, v, event, msg, fx) <Name>Step
//
// with the message record, its codec and the step recorder beside it.
// The recorder writes a step exactly as the C++ recorder does, so the two
// languages can be compared byte for byte and either checked by TLC.

var goTypes = map[string]string{
	"seq":   "int64",
	"round": "uint64",
	"bool":  "bool",
	"u32":   "uint32",
	"int":   "int32", "u8": "uint8", "u16": "uint16",
	"sym": "Sym",
}

type goPrinter struct {
	m *Machine
	// next, when set, makes `next.<var>` mean the variable after the
	// step's updates (in a send).
	next bool
}

// expr prints an expression and says what type it has: a definition
// type, "bool", or "" for a number with no type of its own. Go has no
// conditional expression and no implicit conversions, so the printer
// has to know.
func (g goPrinter) expr(e Expr, want string) (string, string, error) {
	m := g.m
	switch e := e.(type) {
	case Num:
		return e.Text, "", nil
	case Bool:
		return fmt.Sprint(e.Value), "bool", nil
	case Name:
		switch {
		case e.Ident == "state":
			return "state", "state", nil
		case m.Vars.Has(e.Ident):
			return "v." + camel(e.Ident), m.Vars.Values[e.Ident].Type, nil
		case m.hasState(e.Ident):
			return m.Name + e.Ident, "state", nil
		case m.Constants.Has(e.Ident):
			return m.Constants.Values[e.Ident].Value(), "", nil
		case m.hasSymbol(e.Ident):
			return "Sym" + camel(e.Ident), "sym", nil
		}
		return "", "", fmt.Errorf("unknown name %q", e.Ident)
	case Call:
		if op, ok := m.Operators.Values[e.Ident]; ok {
			parsed, err := m.expression(op.Expr)
			if err != nil {
				return "", "", err
			}
			text, typ, err := g.expr(parsed, want)
			return "(" + text + ")", typ, err
		}
		if x, ok := m.Externs.Values[e.Ident]; ok {
			return "read" + camel(e.Ident) + "()", x.Type, nil
		}
		return "", "", fmt.Errorf("unknown operator or extern %q", e.Ident)
	case MsgRef:
		f, ok := m.Input.Values[e.Field]
		if !ok {
			return "", "", fmt.Errorf("unknown input field msg.%s", e.Field)
		}
		return "msg." + camel(e.Field), f.Type, nil
	case NextRef:
		if !g.next || !m.Vars.Has(e.Field) {
			return "", "", fmt.Errorf("next.%s is not meaningful here", e.Field)
		}
		return "step.Vars." + camel(e.Field), m.Vars.Values[e.Field].Type, nil
	case Not:
		x, _, err := g.expr(e.X, "bool")
		return "!(" + x + ")", "bool", err
	case Binary:
		sub := ""
		if e.Op == "+" || e.Op == "-" {
			sub = want
		}
		l, lt, err := g.expr(e.L, sub)
		if err != nil {
			return "", "", err
		}
		r, rt, err := g.expr(e.R, sub)
		if err != nil {
			return "", "", err
		}
		typ := "bool"
		if e.Op == "+" || e.Op == "-" {
			typ = lt
			if typ == "" {
				typ = rt
			}
		}
		if t := m.arithmetic[e]; t != "" {
			return arithmeticName(e.Op, t) + "(" + l + ", " + r + ")", t, nil
		}
		return "(" + l + " " + e.Op + " " + r + ")", typ, nil
	case Ternary:
		c, _, err := g.expr(e.Cond, "bool")
		if err != nil {
			return "", "", err
		}
		t, tt, err := g.expr(e.Then, want)
		if err != nil {
			return "", "", err
		}
		el, et, err := g.expr(e.Else, want)
		if err != nil {
			return "", "", err
		}
		typ := tt
		if typ == "" {
			typ = et
		}
		if typ == "" {
			typ = want
		}
		if typ == "" {
			typ = "int"
		}
		gotype := goTypes[typ]
		if typ == "state" {
			gotype = m.Name + "State"
		}
		return fmt.Sprintf("func() %s {\n\t\tif %s {\n\t\t\treturn %s\n\t\t}\n\t\treturn %s\n\t}()", gotype, c, t, el), typ, nil
	}
	return "", "", fmt.Errorf("unknown expression node %T", e)
}

// as prints an expression as a value of one definition type.
func (g goPrinter) as(src string, typ string) (string, error) {
	e, err := g.m.expression(src)
	if err != nil {
		return "", err
	}
	return g.asExpr(e, typ)
}

func (g goPrinter) asExpr(e Expr, typ string) (string, error) {
	text, got, err := g.expr(e, typ)
	if err != nil {
		return "", err
	}
	if got != "" && got != typ && typ != "bool" {
		return goTypes[typ] + "(" + text + ")", nil
	}
	return stripOuterParens(text), nil
}

func goEnum(b *strings.Builder, typ, prefix string, names []string, descs []string) {
	fmt.Fprintf(b, "type %s uint8\n\nconst (\n", typ)
	for i, name := range names {
		line := "\t" + prefix + name
		if i == 0 {
			line += " " + typ + " = iota"
		}
		if descs != nil && descs[i] != "" {
			line += " // " + descs[i]
		}
		b.WriteString(line + "\n")
	}
	b.WriteString(")\n\n")
}

func goNames(b *strings.Builder, typ string, names []string) {
	fmt.Fprintf(b, "func (x %s) String() string {\n\tnames := [...]string{", typ)
	for i, name := range names {
		if i > 0 {
			b.WriteString(", ")
		}
		fmt.Fprintf(b, "%q", name)
	}
	b.WriteString("}\n\tif int(x) < len(names) {\n\t\treturn names[x]\n\t}\n\treturn \"?\"\n}\n\n")
}

func goComment(b *strings.Builder, indent, text string) {
	for _, line := range wrapWords(text, 74) {
		b.WriteString(indent + "// " + line + "\n")
	}
}

func goTraceValue(typ, expr string) string {
	switch typ {
	case "bool":
		return "traceBool(r, " + expr + ")"
	case "sym":
		return "r.WriteString(strconv.Quote(" + expr + ".String()))"
	case "round", "u32":
		return "r.WriteString(strconv.FormatUint(uint64(" + expr + "), 10))"
	}
	return "r.WriteString(strconv.FormatInt(int64(" + expr + "), 10))"
}

func emitGo(p *Protocol, examples []wireExample, importPath string) (map[string]string, error) {
	lower := strings.ToLower(p.Name)
	var b strings.Builder
	fmt.Fprintf(&b, "// Code generated from %s by machgen. DO NOT EDIT.\n\n", baseName(p.Path))
	if p.Desc != "" {
		goComment(&b, "", "Package "+lower+": "+p.Desc)
	} else {
		fmt.Fprintf(&b, "// Package %s holds the %s machines.\n", lower, p.Name)
	}
	fmt.Fprintf(&b, "package %s\n\nimport (\n\t\"strconv\"\n\t\"strings\"\n)\n\n", lower)
	b.WriteString("type LogLevel uint8\n\nconst (\n\tLogDebug LogLevel = iota\n\tLogInfo\n\tLogWarn\n\tLogError\n)\n\n")
	b.WriteString(`func traceHex(s string) string{
 const digits="0123456789abcdef"
 var b strings.Builder
 for _,c:=range []byte(s){b.WriteByte(digits[c>>4]);b.WriteByte(digits[c&15])}
 return b.String()
}
`)
	b.WriteString("func traceBool(r *strings.Builder, v bool) {\n\tif v {\n\t\tr.WriteString(\"TRUE\")\n\t} else {\n\t\tr.WriteString(\"FALSE\")\n\t}\n}\n\nvar _ = strconv.Quote\n\n")
	emitArithmetic(&b, p, false)
	for _, m := range p.machines() {
		if len(m.Timers.Keys) > 0 {
			b.WriteString(`// Timer belongs to the serial executor. Keep the token in the callback.
type Timer struct { current *bool }
func(t *Timer) Arm()*bool{t.current=new(bool);return t.current}
func(t *Timer) Cancel(){t.current=nil}
func(t *Timer) Fire(token *bool)bool{
 if token==nil||token!=t.current{return false}
 t.Cancel()
 return true
}
`)
			break
		}
	}
	symbols := p.machines()[0].symbols()
	if len(symbols) > 0 {
		var names []string
		for _, s := range symbols {
			names = append(names, camel(s))
		}
		b.WriteString("// Sym is a value compared only for equality.\n")
		goEnum(&b, "Sym", "Sym", names, nil)
		goNames(&b, "Sym", symbols)
	}
	if len(p.Messages.Keys) > 0 {
		emitGoMessages(&b, p)
	}
	for _, m := range p.machines() {
		if err := emitGoMachine(&b, m); err != nil {
			return nil, fmt.Errorf("%s: %w", m.Name, err)
		}
	}
	files := map[string]string{
		lower + ".go": b.String(),
	}
	if importPath != "" {
		files["conform/draw.go"] = emitGoConform(p, examples, importPath)
		files["conform/main.go"] = fmt.Sprintf(`// Code generated from %s by machgen. DO NOT EDIT.

// conform checks the codec against the wire examples, then writes random
// steps of every machine as the TLA+ module StepRecords.
//
//	conform <StepRecords.tla> <seed> <steps per machine>
package main

import (
	"fmt"
	"os"
	"strconv"

)

func main() {
	if len(os.Args) != 4 {
		fmt.Fprintln(os.Stderr, "usage: conform <StepRecords.tla> <seed> <steps>")
		os.Exit(2)
	}
	if bad := CheckWireExamples(); len(bad) > 0 {
		for _, line := range bad {
			fmt.Fprintln(os.Stderr, "wire:", line)
		}
		os.Exit(1)
	}
	seed, _ := strconv.ParseUint(os.Args[2], 10, 64)
	steps, _ := strconv.Atoi(os.Args[3])
	out, err := os.Create(os.Args[1])
	if err == nil {
		err = WriteStepRecords(out, seed, steps)
	}
	if err == nil {
		err = out.Close()
	}
	if err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
}
`, baseName(p.Path))
	}
	return files, nil
}

func emitGoMessages(b *strings.Builder, p *Protocol) {
	fields := p.msgFields()
	var names, descs []string
	names = append(names, "None")
	descs = append(descs, "")
	plain := []string{"none"}
	for _, name := range p.Messages.Keys {
		msg := p.Messages.Values[name]
		names = append(names, camel(name))
		descs = append(descs, fmt.Sprintf("%s to %s: %s", msg.From, msg.To, msg.Desc))
		plain = append(plain, name)
	}
	b.WriteString("// MsgType says which message a record is.\n")
	goEnum(b, "MsgType", "Msg", names, descs)
	goNames(b, "MsgType", plain)
	b.WriteString("// Msg is a message: one record with every field any message has. The\n// fields a message does not define, or that its version does not carry,\n// are zero.\ntype Msg struct {\n\tType MsgType\n")
	for _, f := range fields {
		fmt.Fprintf(b, "\t%s %s\n", camel(f), goTypes[p.fieldType(f)])
	}
	b.WriteString("}\n\nfunc (m Msg) trace(r *strings.Builder) {\n\tr.WriteString(`[type |-> \"` + m.Type.String() + `\"`)\n")
	for _, f := range fields {
		fmt.Fprintf(b, "\tr.WriteString(\", %s |-> \")\n\t%s\n", f, goTraceValue(p.fieldType(f), "m."+camel(f)))
	}
	b.WriteString("\tr.WriteString(\"]\")\n}\n\n")

	if !p.hasWire() {
		return
	}
	b.WriteString("func putLE(out []byte, v uint64, width int) []byte {\n\tfor i := 0; i < width; i++ {\n\t\tout = append(out, byte(v>>(8*i)))\n\t}\n\treturn out\n}\n\n")
	b.WriteString("func getLE(d []byte, at *int, width int) (uint64, bool) {\n\tif len(d)-*at < width {\n\t\treturn 0, false\n\t}\n\tvar v uint64\n\tfor i := 0; i < width; i++ {\n\t\tv |= uint64(d[*at+i]) << (8 * i)\n\t}\n\t*at += width\n\treturn v, true\n}\n\n")

	versioned := p.Versions != nil
	if versioned {
		fmt.Fprintf(b, "// NewerOffer recognises the stable envelope before decoding a future body.\nfunc NewerOffer(d []byte, tag byte) bool {return len(d)>=2 && d[0]==tag && d[1]>%d}\n", p.Versions.Current)
	}
	b.WriteString("// Encode gives the bytes of a message at the version it names. It is\n// false when the message does not exist at that version.\nfunc Encode(m Msg) ([]byte, bool) {\n")
	if versioned {
		fmt.Fprintf(b, "\tif m.Proto < %d || m.Proto > %d {\n\t\treturn nil, false\n\t}\n", p.Versions.Base, p.Versions.Current)
	}
	b.WriteString("\tvar out []byte\n\tswitch m.Type {\n")
	for _, name := range p.Messages.Keys {
		msg := p.Messages.Values[name]
		fmt.Fprintf(b, "\tcase Msg%s:\n", camel(name))
		if versioned && msg.Since > 0 {
			fmt.Fprintf(b, "\t\tif m.Proto < %d {\n\t\t\treturn nil, false\n\t\t}\n", msg.Since)
		}
		fmt.Fprintf(b, "\t\tout = append(out, %d)\n", msg.Tag)
		if versioned {
			b.WriteString("\t\tout = append(out, byte(m.Proto))\n")
		}
		for _, f := range msg.Fields.Keys {
			field := msg.Fields.Values[f]
			value := "uint64(m." + camel(f) + ")"
			if field.Type == "bool" {
				value = "boolBit(m." + camel(f) + ")"
			}
			line := fmt.Sprintf("out = putLE(out, %s, %d)", value, wireKinds[field.Wire])
			if versioned && field.Since > 0 && p.fault != "go-wire-since" {
				fmt.Fprintf(b, "\t\tif m.Proto >= %d {\n\t\t\t%s\n\t\t}\n", field.Since, line)
			} else {
				b.WriteString("\t\t" + line + "\n")
			}
		}
		b.WriteString("\t\treturn out, true\n")
	}
	b.WriteString("\t}\n\treturn nil, false\n}\n\nfunc boolBit(v bool) uint64 {\n\tif v {\n\t\treturn 1\n\t}\n\treturn 0\n}\n\n")

	b.WriteString("// Decode gives the message some bytes are. It is false for an unknown\n// tag or version, a short message, and bytes after the last field.\nfunc Decode(d []byte) (Msg, bool) {\n\tvar m Msg\n")
	head := 1
	if versioned {
		head = 2
	}
	fmt.Fprintf(b, "\tif len(d) < %d {\n\t\treturn m, false\n\t}\n\tat := %d\n", head, head)
	if versioned {
		fmt.Fprintf(b, "\tm.Proto = d[1]\n\tif m.Proto < %d || m.Proto > %d {\n\t\treturn m, false\n\t}\n", p.Versions.Base, p.Versions.Current)
	}
	b.WriteString("\tswitch d[0] {\n")
	for _, name := range p.Messages.Keys {
		msg := p.Messages.Values[name]
		fmt.Fprintf(b, "\tcase %d:\n\t\tm.Type = Msg%s\n", msg.Tag, camel(name))
		if versioned && msg.Since > 0 {
			fmt.Fprintf(b, "\t\tif m.Proto < %d {\n\t\t\treturn m, false\n\t\t}\n", msg.Since)
		}
		for _, f := range msg.Fields.Keys {
			field := msg.Fields.Values[f]
			value := goTypes[field.Type] + "(x)"
			switch {
			case field.Type == "bool":
				value = "x != 0"
			case field.Wire == "i64":
				value = goTypes[field.Type] + "(int64(x))"
			}
			if field.Type == "bool" {
				value = "x != 0"
			}
			body := fmt.Sprintf("x, ok := getLE(d, &at, %d)\n\t\t\tif !ok {\n\t\t\t\treturn m, false\n\t\t\t}\n\t\t\tm.%s = %s", wireKinds[field.Wire], camel(f), value)
			if field.Type == "bool" {
				body = strings.Replace(body, "if !ok", "if !ok || x > 1", 1)
			}
			if versioned && field.Since > 0 {
				fmt.Fprintf(b, "\t\tif m.Proto >= %d {\n\t\t\t%s\n\t\t}\n", field.Since, body)
			} else {
				fmt.Fprintf(b, "\t\t{\n\t\t\t%s\n\t\t}\n", body)
			}
		}
	}
	b.WriteString("\tdefault:\n\t\treturn m, false\n\t}\n\tif at != len(d) {\n\t\treturn m, false\n\t}\n\treturn m, true\n}\n\n")
}

func emitGoMachine(b *strings.Builder, m *Machine) error {
	n := m.Name
	g := goPrinter{m: m}
	fmt.Fprintf(b, "// ── %s ──\n\n", n)
	if m.Desc != "" {
		goComment(b, "", m.Desc)
	}
	goEnum(b, n+"State", n, m.States, nil)
	goNames(b, n+"State", m.States)
	fmt.Fprintf(b, "const %sInitialState = %s%s\n\n", n, n, m.Initial)

	var names, descs []string
	for _, e := range m.Events.Keys {
		names = append(names, camel(e))
		descs = append(descs, m.Events.Values[e].Desc)
	}
	goEnum(b, n+"Event", n+"Ev", names, descs)
	goNames(b, n+"Event", m.Events.Keys)

	names, plain := []string{"None"}, []string{"none"}
	for _, t := range m.Transitions {
		names = append(names, camel(t.Name))
		plain = append(plain, t.Name)
	}
	fmt.Fprintf(b, "// %sTransition says which transition a step took. None means the event\n// had no transition and was dropped.\n", n)
	goEnum(b, n+"Transition", n+"Tr", names, nil)
	goNames(b, n+"Transition", plain)

	fmt.Fprintf(b, "// %sVars are the %s machine's variables.\ntype %sVars struct {\n", n, n, n)
	for _, name := range m.Vars.Keys {
		v := m.Vars.Values[name]
		goComment(b, "\t", v.Desc)
		fmt.Fprintf(b, "\t%s %s\n", camel(name), goTypes[v.Type])
	}
	fmt.Fprintf(b, "}\n\nfunc %sInitialVars() %sVars {\n\treturn %sVars{\n", n, n, n)
	for _, name := range m.Vars.Keys {
		text, err := g.as(m.Vars.Values[name].Initial, m.Vars.Values[name].Type)
		if err != nil {
			return fmt.Errorf("var %s initial: %w", name, err)
		}
		fmt.Fprintf(b, "\t\t%s: %s,\n", camel(name), text)
	}
	b.WriteString("\t}\n}\n\n")

	for _, name := range m.Derived.Keys {
		d := m.Derived.Values[name]
		text, err := g.as(d.Expr, d.Type)
		if err != nil {
			return fmt.Errorf("derived %s: %w", name, err)
		}
		goComment(b, "", d.Desc)
		fmt.Fprintf(b, "func %s%s(v %sVars) %s {\n\treturn %s\n}\n\n", n, camel(name), n, goTypes[d.Type], text)
	}

	fmt.Fprintf(b, "// %sInput is the facts about an event that the machine's guards read.\ntype %sInput struct {\n", n, n)
	for _, name := range m.Input.Keys {
		f := m.Input.Values[name]
		fmt.Fprintf(b, "\t%s %s // %s\n", camel(name), goTypes[f.Type], f.Desc)
	}
	b.WriteString("}\n\n")

	for _, name := range m.Effects.Keys {
		e := m.Effects.Values[name]
		var outs []string
		for _, o := range e.Outcomes {
			outs = append(outs, camel(o))
		}
		goComment(b, "", e.Desc)
		goEnum(b, n+camel(name)+"Outcome", n+camel(name), outs, nil)
		goNames(b, n+camel(name)+"Outcome", e.Outcomes)
	}

	names, descs = nil, nil
	for _, c := range m.Commands.Keys {
		names = append(names, camel(c))
		descs = append(descs, m.Commands.Values[c].Desc)
	}
	if len(names) > 0 {
		goEnum(b, n+"CmdKind", n+"Cmd", names, descs)
	} else {
		fmt.Fprintf(b, "type %sCmdKind uint8\n\n", n)
	}
	goNames(b, n+"CmdKind", m.Commands.Keys)
	var argNames []string
	seenArg := map[string]bool{}
	for _, name := range m.Commands.Keys {
		for _, a := range m.Commands.Values[name].Args.Keys {
			if !seenArg[a] {
				seenArg[a] = true
				argNames = append(argNames, a)
			}
		}
	}
	fmt.Fprintf(b, "// %sCmd is a command the executor must carry out after a step.\ntype %sCmd struct {\n\tKind %sCmdKind\n", n, n, n)
	for _, a := range argNames {
		typ := goTypes[m.arguments[a]]
		if typ == "" {
			typ = "string"
		}
		fmt.Fprintf(b, "\t%s %s\n", camel(a), typ)
	}
	b.WriteString("}\n\n")

	fmt.Fprintf(b, "// %sStep is the result of one step: where the machine goes and what the\n// executor must do.\ntype %sStep struct {\n\tNext       %sState\n\tVars       %sVars\n\tTransition %sTransition\n\tCmds       []%sCmd\n", n, n, n, n, n, n)
	if m.hasMessages() {
		b.WriteString("\tSends      []Msg\n")
	}
	b.WriteString("\tLogged bool\n\tLogLevel   LogLevel\n\tLog        string\n}\n\n")

	fmt.Fprintf(b, "// %sFx supplies the effects and externs the definition names.\ntype %sFx interface {\n", n, n)
	for _, name := range m.Effects.Keys {
		fmt.Fprintf(b, "\t%s() %s%sOutcome\n", camel(name), n, camel(name))
	}
	for _, name := range m.Externs.Keys {
		fmt.Fprintf(b, "\t%s() %s\n", camel(name), goTypes[m.Externs.Values[name].Type])
	}
	b.WriteString("}\n\n")

	fmt.Fprintf(b, "// %sStepOf is one step of the %s machine. Everything but the effects and\n// externs is decided here.\n", n, n)
	fmt.Fprintf(b, "func %sStepOf(state %sState, v %sVars, event %sEvent, msg %sInput, fx %sFx) %sStep {\n", n, n, n, n, n, n, n)
	fmt.Fprintf(b, "\tstep := %sStep{Next: state, Vars: v}\n", n)
	for _, k := range m.Externs.Keys {
		key := camel(k)
		typ := goTypes[m.Externs.Values[k].Type]
		fmt.Fprintf(b, "var saved%[1]s %[2]s\nvar have%[1]s bool\nread%[1]s:=func()%[2]s{if !have%[1]s{saved%[1]s=fx.%[1]s(); have%[1]s=true}; return saved%[1]s}\n_ = read%[1]s\n", key, typ)
	}
	b.WriteString("switch event {\n")

	leaf := func(t Transition, br Branch, indent string) error {
		fmt.Fprintf(b, "%sstep.Transition = %sTr%s\n", indent, n, camel(t.Name))
		if br.To != "same" {
			fmt.Fprintf(b, "%sstep.Next = %s%s\n", indent, n, br.To)
		}
		for i, name := range br.Updates.Keys {
			if m.fault == "go-drop-update" && i == 0 {
				continue
			}
			text, err := g.as(br.Updates.Values[name], m.Vars.Values[name].Type)
			if err != nil {
				return fmt.Errorf("transition %s update %s: %w", t.Name, name, err)
			}
			fmt.Fprintf(b, "%sstep.Vars.%s = %s\n", indent, camel(name), text)
		}
		for _, e := range br.Emits {
			fmt.Fprintf(b, "%sstep.Cmds = append(step.Cmds, %sCmd{Kind: %sCmd%s", indent, n, n, camel(e.Command))
			for _, a := range argNames {
				if value, ok := e.Args[a]; ok {
					if typ := m.arguments[a]; typ == "text" || typ == "code" {
						fmt.Fprintf(b, ", %s: %q", camel(a), value)
					} else {
						text, err := g.as(value, typ)
						if err != nil {
							return err
						}
						fmt.Fprintf(b, ", %s: %s", camel(a), text)
					}
				}
			}
			b.WriteString("})\n")
		}
		for _, send := range br.Sends {
			fields, err := m.sendFields(send)
			if err != nil {
				return fmt.Errorf("transition %s send %s: %w", t.Name, send.Msg, err)
			}
			fmt.Fprintf(b, "%sstep.Sends = append(step.Sends, Msg{Type: Msg%s", indent, camel(send.Msg))
			for _, f := range fields {
				text, err := goPrinter{m: m, next: true}.asExpr(f.Expr, f.Type)
				if err != nil {
					return fmt.Errorf("transition %s send %s.%s: %w", t.Name, send.Msg, f.Name, err)
				}
				fmt.Fprintf(b, ", %s: %s", camel(f.Name), text)
			}
			b.WriteString("})\n")
		}
		if br.Log != nil {
			fmt.Fprintf(b, "%sstep.Logged=true\n", indent)
			fmt.Fprintf(b, "%sstep.LogLevel = Log%s\n%sstep.Log = %q\n", indent, br.Log.Level, indent, br.Log.Text)
		}
		fmt.Fprintf(b, "%sreturn step\n", indent)
		return nil
	}
	var node func(t Transition, br Branch, indent string) error
	node = func(t Transition, br Branch, indent string) error {
		if br.Effect == "" {
			return leaf(t, br, indent)
		}
		fmt.Fprintf(b, "%sswitch fx.%s() {\n", indent, camel(br.Effect))
		for _, key := range br.Outcomes.Keys {
			fmt.Fprintf(b, "%scase %s%s%s:\n", indent, n, camel(br.Effect), camel(key))
			for _, sub := range br.Outcomes.Values[key] {
				in := indent + "\t"
				if sub.Guard != "" {
					text, err := g.as(sub.Guard, "bool")
					if err != nil {
						return fmt.Errorf("transition %s guard: %w", t.Name, err)
					}
					fmt.Fprintf(b, "%sif %s {\n", in, text)
				} else {
					fmt.Fprintf(b, "%s{\n", in)
				}
				if err := node(t, sub, in+"\t"); err != nil {
					return err
				}
				fmt.Fprintf(b, "%s}\n", in)
			}
		}
		fmt.Fprintf(b, "%s}\n", indent)
		return nil
	}
	for _, event := range m.Events.Keys {
		fmt.Fprintf(b, "\tcase %sEv%s:\n", n, camel(event))
		for _, t := range m.Transitions {
			if t.On != event {
				continue
			}
			var conds []string
			if !t.From.Any {
				var states []string
				for _, s := range t.From.States {
					states = append(states, "state == "+n+s)
				}
				conds = append(conds, "("+strings.Join(states, " || ")+")")
			}
			if t.Guard != "" {
				text, err := g.as(t.Guard, "bool")
				if err != nil {
					return fmt.Errorf("transition %s guard: %w", t.Name, err)
				}
				conds = append(conds, "("+text+")")
			}
			if len(conds) > 0 {
				cond := strings.Join(conds, " && ")
				if len(conds) == 1 {
					cond = stripOuterParens(cond)
				}
				fmt.Fprintf(b, "\t\tif %s {\n", cond)
			} else {
				b.WriteString("\t\t{\n")
			}
			if err := node(t, t.Branch, "\t\t\t"); err != nil {
				return err
			}
			b.WriteString("\t\t}\n")
		}
	}
	b.WriteString("\t}\n\treturn step\n}\n\n")

	// The recorder.
	fmt.Fprintf(b, "// %sTraced is an Fx for a recorded step: it passes every call through\n// and keeps what it returned. An effect the step did not consult stays\n// \"-\", an extern zero.\ntype %sTraced struct {\n\tFx %sFx\nRan,Calls []string\n", n, n, n)
	for _, name := range m.Effects.Keys {
		fmt.Fprintf(b, "\t%sSeen string\n", camel(name))
	}
	for _, name := range m.Externs.Keys {
		fmt.Fprintf(b, "\t%sSeen %s\n", camel(name), goTypes[m.Externs.Values[name].Type])
	}
	b.WriteString("}\n\n")
	for _, name := range m.Effects.Keys {
		fmt.Fprintf(b, "func (t *%sTraced) %s() %s%sOutcome {\nt.Ran=append(t.Ran,strconv.Quote(%q))\nt.Calls=append(t.Calls,strconv.Quote(%q))\n\to := t.Fx.%s()\n\tt.%sSeen = o.String()\n\treturn o\n}\n\n", n, camel(name), n, camel(name), name, name, camel(name), camel(name))
	}
	for _, name := range m.Externs.Keys {
		fmt.Fprintf(b, "func (t *%sTraced) %s() %s {\nt.Calls=append(t.Calls,strconv.Quote(%q))\n\tt.%sSeen = t.Fx.%s()\n\treturn t.%sSeen\n}\n\n", n, camel(name), goTypes[m.Externs.Values[name].Type], name, camel(name), camel(name), camel(name))
	}
	fmt.Fprintf(b, "func trace%sVars(r *strings.Builder, v %sVars) {\n\tr.WriteString(\"[\")\n", n, n)
	for i, name := range m.Vars.Keys {
		sep := ""
		if i > 0 {
			sep = ", "
		}
		fmt.Fprintf(b, "\tr.WriteString(\"%s%s |-> \")\n\t%s\n", sep, name, goTraceValue(m.Vars.Values[name].Type, "v."+camel(name)))
	}
	if len(m.Vars.Keys) == 0 {
		b.WriteString("\t_ = v\n\tr.WriteString(`key \\in {} |-> key`)\n")
	}
	b.WriteString("\tr.WriteString(\"]\")\n}\n\n")

	fmt.Fprintf(b, "// %sTraceRecord is one step as a TLA+ record: what went in, what the\n// effects and externs returned, and what came out.\n", n)
	fmt.Fprintf(b, "func %sTraceRecord(state %sState, v %sVars, event %sEvent, msg %sInput, fx *%sTraced, step %sStep) string {\n", n, n, n, n, n, n, n)
	b.WriteString("\tr := &strings.Builder{}\n\tr.WriteString(`[state |-> \"` + state.String() + `\", v |-> `)\n")
	fmt.Fprintf(b, "\ttrace%sVars(r, v)\n\tr.WriteString(`, event |-> \"` + event.String() + `\", msg |-> [`)\n", n)
	for i, name := range m.Input.Keys {
		sep := ""
		if i > 0 {
			sep = ", "
		}
		fmt.Fprintf(b, "\tr.WriteString(\"%s%s |-> \")\n\t%s\n", sep, name, goTraceValue(m.Input.Values[name].Type, "msg."+camel(name)))
	}
	if len(m.Input.Keys) == 0 {
		b.WriteString("\t_ = msg\n\tr.WriteString(`key \\in {} |-> key`)\n")
	}
	b.WriteString("\tr.WriteString(\"], fx |-> [\")\n")
	first := true
	for _, name := range m.Effects.Keys {
		sep := ""
		if !first {
			sep = ", "
		}
		first = false
		fmt.Fprintf(b, "\tseen%s := fx.%sSeen\n\tif seen%s == \"\" {\n\t\tseen%s = \"-\"\n\t}\n\tr.WriteString(`%s%s |-> \"` + seen%s + `\"`)\n", camel(name), camel(name), camel(name), camel(name), sep, name, camel(name))
	}
	for _, name := range m.Externs.Keys {
		sep := ""
		if !first {
			sep = ", "
		}
		first = false
		fmt.Fprintf(b, "\tr.WriteString(\"%s%s |-> \")\n\t%s\n", sep, name, goTraceValue(m.Externs.Values[name].Type, "fx."+camel(name)+"Seen"))
	}
	if first {
		b.WriteString("\t_ = fx\n\tr.WriteString(`key \\in {} |-> key`)\n")
	}
	fmt.Fprintf(b, "\tr.WriteString(`], next |-> \"` + step.Next.String() + `\", vars |-> `)\n\ttrace%sVars(r, step.Vars)\n", n)
	b.WriteString("\tr.WriteString(\", cmds |-> <<\")\n\tfor i, c := range step.Cmds {\n\t\tif i > 0 {\n\t\t\tr.WriteString(\", \")\n\t\t}\n\t\tr.WriteString(strconv.Quote(c.Kind.String()))\n\t}\n")
	if m.hasMessages() {
		b.WriteString("\tr.WriteString(\">>, sends |-> <<\")\n\tfor i, s := range step.Sends {\n\t\tif i > 0 {\n\t\t\tr.WriteString(\", \")\n\t\t}\n\t\ts.trace(r)\n\t}\n")
	}
	goObservations(b, m)
	b.WriteString("\tr.WriteString(`>>, transition |-> \"` + step.Transition.String() + `\"]`)\n\treturn r.String()\n}\n\n")

	if m.hasMessages() {
		p := m.proto
		fmt.Fprintf(b, "// %sFromMessage gives the event and facts a received message is to the\n// %s machine. It is false for a message that is not sent to it.\n", n, n)
		fmt.Fprintf(b, "func %sFromMessage(m Msg) (%sEvent, %sInput, bool) {\n\tvar in %sInput\n\tswitch m.Type {\n", n, n, n, n)
		for _, name := range p.Messages.Keys {
			msg := p.Messages.Values[name]
			if msg.To != n {
				continue
			}
			fmt.Fprintf(b, "\tcase Msg%s:\n", camel(name))
			fields := msg.Fields.Keys
			if p.Versions != nil {
				fields = append([]string{"proto"}, fields...)
			}
			for _, f := range fields {
				if f == "proto" {
					b.WriteString("in.Proto=m.Proto\n")
					continue
				}
				test := "true"
				if since := msg.Fields.Values[f].Since; since > 0 {
					test = fmt.Sprintf("m.Proto >= %d", since)
				}
				fmt.Fprintf(b, "in.Has%[1]s=%[2]s\nif in.Has%[1]s { in.%[1]s=m.%[1]s }\n", camel(f), test)
			}
			fmt.Fprintf(b, "\t\treturn %sEv%s, in, true\n", n, camel("recv_"+name))
		}
		b.WriteString("\t}\n\treturn 0, in, false\n}\n\n")
	}
	return nil
}

func goInts(values []int64) string {
	var out []string
	for _, v := range values {
		out = append(out, fmt.Sprint(v))
	}
	return strings.Join(out, ", ")
}

func goDraw(typ string, domain []int64) string {
	if typ == "bool" {
		return fmt.Sprintf("rng.draw(%s) != 0", goInts(domain))
	}
	return fmt.Sprintf("%s(rng.draw(%s))", goTypes[typ], goInts(domain))
}

// emitGoConform writes the Go half of what holds the outputs to the
// description: the wire examples, and the same random steps the C++
// program records.
func emitGoConform(p *Protocol, examples []wireExample, importPath string) string {
	var b strings.Builder
	fmt.Fprintf(&b, "// Code generated from %s by machgen. DO NOT EDIT.\n\npackage main\n\nimport . %q\n", baseName(p.Path), importPath)
	b.WriteString("import (\n\t\"bytes\"\n\t\"encoding/hex\"\n\t\"fmt\"\n\t\"io\"\n\t\"sort\"\n)\n\nvar _ = bytes.Equal\nvar _ = hex.DecodeString\n\n")
	b.WriteString("// conformRng is the generator the C++ program uses, drawn in the same\n// order: the two must write the same file.\ntype conformRng struct{ x uint64 }\n\n")
	b.WriteString("func (r *conformRng) pick(n uint64) uint64 {\n\tr.x = r.x*6364136223846793005 + 1442695040888963407\n\treturn (r.x >> 33) % n\n}\n\n")
	b.WriteString("func (r *conformRng) draw(d ...int64) int64 { return d[r.pick(uint64(len(d)))] }\n\n")
	for _, m := range p.machines() {
		n := m.Name
		fmt.Fprintf(&b, "type %sRandFx struct {\n", lowerFirst(n))
		for _, name := range m.Effects.Keys {
			fmt.Fprintf(&b, "\t%sV %s%sOutcome\n", lowerFirst(camel(name)), n, camel(name))
		}
		for _, name := range m.Externs.Keys {
			fmt.Fprintf(&b, "\t%sV %s\n", lowerFirst(camel(name)), goTypes[m.Externs.Values[name].Type])
		}
		b.WriteString("}\n\n")
		for _, name := range m.Effects.Keys {
			fmt.Fprintf(&b, "func (f *%sRandFx) %s() %s%sOutcome { return f.%sV }\n", lowerFirst(n), camel(name), n, camel(name), lowerFirst(camel(name)))
		}
		for _, name := range m.Externs.Keys {
			fmt.Fprintf(&b, "func (f *%sRandFx) %s() %s { return f.%sV }\n", lowerFirst(n), camel(name), goTypes[m.Externs.Values[name].Type], lowerFirst(camel(name)))
		}
		fmt.Fprintf(&b, "\nfunc %sRecords(rng *conformRng, steps int) []string {\n\tseen := map[string]bool{}\n\tfor i := 0; i < steps; i++ {\n", lowerFirst(n))
		fmt.Fprintf(&b, "\t\tstate := %sState(rng.pick(%d))\n\t\tvar v %sVars\n", n, len(m.States), n)
		for _, name := range m.Vars.Keys {
			fmt.Fprintf(&b, "\t\tv.%s = %s\n", camel(name), goDraw(m.Vars.Values[name].Type, m.randomDomain(m.Vars.Values[name].Type, false)))
		}
		fmt.Fprintf(&b, "if i==0{state=%sInitialState; v=%sInitialVars()}\n", n, n)
		fmt.Fprintf(&b, "\t\tevent := %sEvent(rng.pick(%d))\n\t\tvar msg %sInput\n", n, len(m.Events.Keys), n)
		for _, name := range m.Input.Keys {
			fmt.Fprintf(&b, "\t\tmsg.%s = %s\n", camel(name), goDraw(m.Input.Values[name].Type, m.randomDomain(m.Input.Values[name].Type, false)))
		}
		fmt.Fprintf(&b, "\t\tfx := &%sRandFx{}\n", lowerFirst(n))
		for _, name := range m.Effects.Keys {
			fmt.Fprintf(&b, "\t\tfx.%sV = %s%sOutcome(rng.pick(%d))\n", lowerFirst(camel(name)), n, camel(name), len(m.Effects.Values[name].Outcomes))
		}
		for _, name := range m.Externs.Keys {
			x := m.Externs.Values[name]
			if x.Mirrors != "" {
				fmt.Fprintf(&b, "\t\tfx.%sV = v.%s\n", lowerFirst(camel(name)), camel(x.Mirrors))
			} else {
				fmt.Fprintf(&b, "\t\tfx.%sV = %s\n", lowerFirst(camel(name)), goDraw(x.Type, m.randomDomain(x.Type, x.Nonzero)))
			}
		}
		fmt.Fprintf(&b, "\t\ttraced := &%sTraced{Fx: fx}\n\t\tstep := %sStepOf(state, v, event, msg, traced)\n", n, n)
		receiveChecks(&b, p, false)
		fmt.Fprintf(&b, "\t\tseen[%sTraceRecord(state, v, event, msg, traced, step)] = true\n\t}\n", n)
		b.WriteString("\tout := make([]string, 0, len(seen))\n\tfor r := range seen {\n\t\tout = append(out, r)\n\t}\n\tsort.Strings(out)\n\treturn out\n}\n\n")
	}
	b.WriteString("// WriteStepRecords writes random steps of every machine as the TLA+\n// module StepRecords, for TLC to compare with the generated operators.\n")
	b.WriteString("func WriteStepRecords(w io.Writer, seed uint64, steps int) error {\n\trng := &conformRng{x: seed}\n\tfmt.Fprint(w, \"---- MODULE StepRecords ----\\nEXTENDS Integers\\n\")\n")
	for _, m := range p.machines() {
		fmt.Fprintf(&b, "\tfmt.Fprint(w, \"%sRecords == <<\\n\")\n\tfor i, r := range %sRecords(rng, steps) {\n\t\tlead := \"  \"\n\t\tif i > 0 {\n\t\t\tlead = \", \"\n\t\t}\n\t\tfmt.Fprint(w, lead, r, \"\\n\")\n\t}\n\tfmt.Fprint(w, \">>\\n\")\n", m.Name, lowerFirst(m.Name))
	}
	b.WriteString("\t_, err := fmt.Fprint(w, \"====\\n\")\n\treturn err\n}\n\n")

	b.WriteString("// CheckWireExamples holds the codec to the examples machgen wrote with\n// an encoder of its own. It returns what is wrong, or nothing.\nfunc CheckWireExamples() []string {\n\tvar bad []string\n")
	if len(examples) > 0 {
		b.WriteString("\texamples := []struct {\n\t\tname string\n\t\tmsg  Msg\n\t\thex  string\n\t}{\n")
		for _, ex := range examples {
			init := []string{"Type: Msg" + camel(ex.Msg)}
			for _, f := range ex.Fields {
				typ := p.fieldType(f)
				if typ == "bool" {
					init = append(init, fmt.Sprintf("%s: %v", camel(f), ex.Values[f] != 0))
				} else {
					init = append(init, fmt.Sprintf("%s: %d", camel(f), ex.Values[f]))
				}
			}
			fmt.Fprintf(&b, "\t\t{\"%s at version %d\", Msg{%s}, %q},\n", ex.Msg, ex.Proto, strings.Join(init, ", "), ex.Hex)
		}
		b.WriteString("\t}\n\tfor _, e := range examples {\n\t\twant, _ := hex.DecodeString(e.hex)\n")
		b.WriteString("\t\tif got, ok := Encode(e.msg); !ok || !bytes.Equal(got, want) {\n\t\t\tbad = append(bad, e.name+\" does not encode to its example\")\n\t\t}\n")
		b.WriteString("\t\tif back, ok := Decode(want); !ok || back != e.msg {\n\t\t\tbad = append(bad, e.name+\"'s example does not decode to it\")\n\t\t}\n")
		b.WriteString("\t\tif _, ok := Decode(want[:len(want)-1]); ok {\n\t\t\tbad = append(bad, e.name+\" decodes with its last byte missing\")\n\t\t}\n")
		b.WriteString("\t\tif _, ok := Decode(append(append([]byte{}, want...), 0)); ok {\n\t\t\tbad = append(bad, e.name+\" decodes with a byte after it\")\n\t\t}\n\t}\n")
	}
	b.WriteString("\treturn bad\n}\n")
	return b.String()
}

func lowerFirst(s string) string {
	if s == "" {
		return s
	}
	return strings.ToLower(s[:1]) + s[1:]
}
