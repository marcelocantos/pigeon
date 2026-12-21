// Copyright 2026 The sqlpipe Authors
// SPDX-License-Identifier: Apache-2.0

package machgen

import (
	"fmt"
	"strings"
)

// cppScope prints expressions for the generated step function, where the
// machine's variables are fields of `v`, the event's facts are fields of
// `msg`, and externs are members of `fx`.
type cppScope struct {
	m *Machine
}

func (s cppScope) Name(ident string) (string, error) {
	switch {
	case ident == "state":
		return "state", nil
	case s.m.Vars.Has(ident):
		return "v." + ident, nil
	case s.m.hasState(ident):
		return "S::" + ident, nil
	case s.m.Constants.Has(ident):
		return s.m.Constants.Values[ident].Cpp, nil
	case s.m.hasSymbol(ident):
		return "Sym::" + ident, nil
	}
	return "", fmt.Errorf("unknown name %q", ident)
}

func (s cppScope) Call(ident string) (string, error) {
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
		if !s.m.legacy {
			return "read_" + ident + "()", nil
		}
		return "fx." + ident + "()", nil
	}
	return "", fmt.Errorf("unknown operator or extern %q", ident)
}

func (s cppScope) Msg(field string) (string, error) {
	if !s.m.Input.Has(field) {
		return "", fmt.Errorf("unknown input field msg.%s", field)
	}
	return "msg." + field, nil
}

func (cppScope) Not(x string) string { return "!(" + x + ")" }
func (s cppScope) Binary(op, l, r string) string {
	if s.m.fault == "cpp-le" && op == "<=" {
		op = "<"
	}
	return "(" + l + " " + op + " " + r + ")"
}
func (cppScope) Ternary(x Ternary, c, t, e string) string {
	return "(" + c + " ? " + t + " : " + e + ")"
}
func (cppScope) Bool(v bool) string { return fmt.Sprint(v) }

func (s cppScope) print(src string) (string, error) {
	e, err := s.m.expression(src)
	if err != nil {
		return "", err
	}
	return printExpr(e, s)
}

// stripOuterParens removes one pair of parentheses that encloses the whole
// expression, so `if ((a == b))` does not draw a compiler warning.
func stripOuterParens(s string) string {
	if len(s) < 2 || s[0] != '(' || s[len(s)-1] != ')' {
		return s
	}
	depth := 0
	for i, c := range s {
		switch c {
		case '(':
			depth++
		case ')':
			depth--
			if depth == 0 && i != len(s)-1 {
				return s
			}
		}
	}
	return s[1 : len(s)-1]
}

func camel(snake string) string {
	var b strings.Builder
	for _, part := range strings.Split(snake, "_") {
		if part == "" {
			continue
		}
		b.WriteString(strings.ToUpper(part[:1]) + part[1:])
	}
	return b.String()
}

func comment(b *strings.Builder, indent, text string) {
	if text == "" {
		return
	}
	const width = 76
	line := indent + "///"
	for _, word := range strings.Fields(text) {
		if len(line)+1+len(word) > width && line != indent+"///" {
			b.WriteString(line + "\n")
			line = indent + "///"
		}
		line += " " + word
	}
	b.WriteString(line + "\n")
}

// Command arguments are few and fixed in meaning, so their C++ types are
// named here rather than in every definition file.
var cmdArgTypes = map[string]string{
	"code": "ErrorCode",
	"text": "const char*", "bool": "bool", "u32": "std::uint32_t",
}

// Octal escapes always end after three digits, even before a hex digit.
func cppQuote(text string) string {
	var b strings.Builder
	b.WriteByte('"')
	for _, v := range []byte(text) {
		if v < 32 || v >= 127 {
			fmt.Fprintf(&b, "\\%03o", v)
		} else {
			if v == '"' || v == '\\' {
				b.WriteByte('\\')
			}
			b.WriteByte(v)
		}
	}
	b.WriteByte('"')
	return b.String()
}
func cmdArgValue(arg, value string) string {
	if arg == "code" {
		return "ErrorCode::" + value
	}
	return cppQuote(value)
}

// Each step reaches at most one leaf. Its commands determine the storage
// required even when an effect's outcome consults another effect.
func inlineCommandCapacity(transitions []Transition) int {
	var branchCapacity func(Branch) int
	branchCapacity = func(branch Branch) int {
		capacity := len(branch.Emits)
		for _, outcomes := range branch.Outcomes.Values {
			for _, sub := range outcomes {
				capacity = max(capacity, branchCapacity(sub))
			}
		}
		return capacity
	}
	capacity := 0
	for _, transition := range transitions {
		capacity = max(capacity, branchCapacity(transition.Branch))
	}
	return capacity
}

// emitCpp writes one machine: its enums, variable and input structs, and
// the step function.
func (m *Machine) cppType(t string) string {
	if m.legacy && t == "int" {
		return "int"
	}
	return varTypes[t]
}
func emitCpp(m *Machine) (string, error) {
	var b strings.Builder
	scope := cppScope{m}
	n := m.Name
	lower := strings.ToLower(n)

	fmt.Fprintf(&b, "// %s session machine. Generated from machines/%s.yaml.\n\n", n, lower)

	if m.OwnStateType {
		fmt.Fprintf(&b, "enum class %s : std::uint8_t { %s };\n\n", m.StateType, strings.Join(m.States, ", "))
	}
	fmt.Fprintf(&b, "inline constexpr auto %s_initial_state = %s::%s;\n\n", lower, m.StateType, m.Initial)

	fmt.Fprintf(&b, "enum class %sEvent : std::uint8_t {\n", n)
	for _, e := range m.Events.Keys {
		fmt.Fprintf(&b, "    %s,  ///< %s\n", e, m.Events.Values[e].Desc)
	}
	b.WriteString("};\n\n")

	fmt.Fprintf(&b, "/// Which transition a step took. `none` means the event had no\n"+
		"/// transition and was dropped.\n")
	fmt.Fprintf(&b, "enum class %sTransition : std::uint8_t {\n    none,\n", n)
	for _, t := range m.Transitions {
		fmt.Fprintf(&b, "    %s,\n", t.Name)
	}
	b.WriteString("};\n\n")
	fmt.Fprintf(&b, "inline const char* transition_name(%sTransition t) {\n    switch (t) {\n", n)
	fmt.Fprintf(&b, "    case %sTransition::none: return \"none\";\n", n)
	for _, t := range m.Transitions {
		fmt.Fprintf(&b, "    case %sTransition::%s: return %q;\n", n, t.Name, t.Name)
	}
	b.WriteString("    }\n    return \"?\";\n}\n\n")

	fmt.Fprintf(&b, "/// The %s machine's variables.\n", n)
	fmt.Fprintf(&b, "struct %sVars {\n", n)
	for _, name := range m.Vars.Keys {
		v := m.Vars.Values[name]
		init, err := cppScope{m}.print(v.Initial)
		if err != nil {
			return "", fmt.Errorf("var %s initial: %w", name, err)
		}
		comment(&b, "    ", v.Desc)
		fmt.Fprintf(&b, "    %s %s = %s;\n", m.cppType(v.Type), name, init)
	}
	b.WriteString("};\n\n")

	for _, name := range m.Derived.Keys {
		d := m.Derived.Values[name]
		text, err := scope.print(d.Expr)
		if err != nil {
			return "", fmt.Errorf("derived %s: %w", name, err)
		}
		comment(&b, "", d.Desc)
		fmt.Fprintf(&b, "inline %s %s_%s(const %sVars& v) {\n    return %s;\n}\n\n",
			varTypes[d.Type], lower, name, n, stripOuterParens(text))
	}

	fmt.Fprintf(&b, "/// Facts about an event that the %s machine's guards read.\n", n)
	fmt.Fprintf(&b, "struct %sInput {\n", n)
	for _, name := range m.Input.Keys {
		f := m.Input.Values[name]
		fmt.Fprintf(&b, "    %s %s{};  ///< %s\n", varTypes[f.Type], name, f.Desc)
	}
	b.WriteString("};\n\n")

	for _, name := range m.Effects.Keys {
		e := m.Effects.Values[name]
		comment(&b, "", e.Desc)
		fmt.Fprintf(&b, "enum class %s%sOutcome : std::uint8_t { %s };\n\n",
			n, camel(name), strings.Join(e.Outcomes, ", "))
	}

	fmt.Fprintf(&b, "enum class %sCmdKind : std::uint8_t {\n", n)
	for _, name := range m.Commands.Keys {
		fmt.Fprintf(&b, "    %s,  ///< %s\n", name, m.Commands.Values[name].Desc)
	}
	b.WriteString("};\n\n")

	var argNames []string
	seenArg := map[string]bool{}
	for _, name := range m.Commands.Keys {
		for _, a := range m.Commands.Values[name].Args.Keys {
			if _, ok := cmdArgTypes[m.arguments[a]]; !ok {
				return "", fmt.Errorf("command %s: argument %q has no C++ type in machgen", name, a)
			}
			if !seenArg[a] {
				seenArg[a] = true
				argNames = append(argNames, a)
			}
		}
	}
	fmt.Fprintf(&b, "/// A command the executor must carry out after a step.\n")
	fmt.Fprintf(&b, "struct %sCmd {\n    %sCmdKind kind;\n", n, n)
	for _, a := range argNames {
		fmt.Fprintf(&b, "    %s %s{};\n", cmdArgTypes[m.arguments[a]], a)
	}
	b.WriteString("};\n\n")

	fmt.Fprintf(&b, "/// The result of one step: where the machine goes and what the executor\n"+
		"/// must do. Nothing is committed until the executor has run `cmds`.\n")
	fmt.Fprintf(&b, "struct %sStep {\n", n)
	fmt.Fprintf(&b, "    %s next{};\n    %sVars vars;\n", m.StateType, n)
	fmt.Fprintf(&b, "    %sTransition transition = %sTransition::none;\n", n, n)
	if m.InlineCommands {
		fmt.Fprintf(&b, "    std::array<%sCmd, %d> cmds{};\n    std::size_t cmd_count = 0;\n",
			n, inlineCommandCapacity(m.Transitions))
	} else {
		fmt.Fprintf(&b, "    std::vector<%sCmd> cmds;\n", n)
	}
	if m.hasMessages() {
		b.WriteString("    std::vector<Msg> sends;\n")
	}
	b.WriteString("    LogLevel log_level = LogLevel::Debug;\n    const char* log = nullptr;\n};\n\n")

	fmt.Fprintf(&b, "/// One step of the %s machine. `fx` supplies the effects and externs the\n"+
		"/// definition names; everything else is decided here.\n", n)
	b.WriteString("template <class Fx>\n")
	fmt.Fprintf(&b, "%sStep %s_step(%s state, const %sVars& v, %sEvent event,\n", n, lower, m.StateType, n, n)
	fmt.Fprintf(&b, "%sconst %sInput& msg, Fx& fx) {\n", strings.Repeat(" ", len(n)+len(lower)+11), n)
	fmt.Fprintf(&b, "    using S = %s;\n", m.StateType)
	fmt.Fprintf(&b, "    %sStep step;\n    step.next = state;\n    step.vars = v;\n", n)
	b.WriteString("    (void)msg; (void)fx;\n")
	if !m.legacy {
		for _, k := range m.Externs.Keys {
			fmt.Fprintf(&b, "    std::optional<%s> saved_%s;\n    auto read_%s = [&]() { if (!saved_%s) saved_%s = fx.%s(); return *saved_%s; };\n", varTypes[m.Externs.Values[k].Type], k, k, k, k, k, k)
		}
	}
	b.WriteString("    switch (event) {\n")

	// leaf writes the end of a step: target state, updates, commands, log.
	leaf := func(t Transition, br Branch, indent string) error {
		fmt.Fprintf(&b, "%sstep.transition = %sTransition::%s;\n", indent, n, t.Name)
		if br.To != "same" {
			fmt.Fprintf(&b, "%sstep.next = S::%s;\n", indent, br.To)
		}
		// Every right-hand side reads the variables as they were before
		// the step (`v`), so the order of updates does not matter.
		for _, name := range br.Updates.Keys {
			text, err := scope.print(br.Updates.Values[name])
			if err != nil {
				return fmt.Errorf("transition %s update %s: %w", t.Name, name, err)
			}
			fmt.Fprintf(&b, "%sstep.vars.%s = %s;\n", indent, name, text)
		}
		for _, e := range br.Emits {
			if m.InlineCommands {
				fmt.Fprintf(&b, "%sstep.cmds[step.cmd_count++] = {%sCmdKind::%s", indent, n, e.Command)
			} else {
				fmt.Fprintf(&b, "%sstep.cmds.push_back({%sCmdKind::%s", indent, n, e.Command)
			}
			// Arguments in struct order; unset ones stay value-initialised.
			last := -1
			for i, a := range argNames {
				if _, ok := e.Args[a]; ok {
					last = i
				}
			}
			for i := 0; i <= last; i++ {
				if value, ok := e.Args[argNames[i]]; ok {
					typ := m.arguments[argNames[i]]
					if typ == "text" || typ == "code" {
						value = cmdArgValue(typ, value)
					} else {
						var err error
						value, err = scope.print(value)
						if err != nil {
							return err
						}
					}
					fmt.Fprintf(&b, ", %s", value)
				} else {
					b.WriteString(", {}")
				}
			}
			if m.InlineCommands {
				b.WriteString("};\n")
			} else {
				b.WriteString("});\n")
			}
		}
		for _, send := range br.Sends {
			fields := send.layout
			fmt.Fprintf(&b, "%sstep.sends.push_back(Msg{MsgType::%s", indent, send.Msg)
			for _, f := range fields {
				text, err := printExpr(f.Expr, cppSendScope{scope})
				if err != nil {
					return fmt.Errorf("transition %s send %s.%s: %w", t.Name, send.Msg, f.Name, err)
				}
				fmt.Fprintf(&b, ", static_cast<%s>(%s)", varTypes[f.Type], stripOuterParens(text))
			}
			b.WriteString("});\n")
		}
		if br.Log != nil {
			fmt.Fprintf(&b, "%sstep.log_level = LogLevel::%s;\n", indent, br.Log.Level)
			fmt.Fprintf(&b, "%sstep.log = %s;\n", indent, cppQuote(br.Log.Text))
		}
		fmt.Fprintf(&b, "%sreturn step;\n", indent)
		return nil
	}

	// node writes one node of a decision tree: a leaf, or an effect call
	// and, per outcome, its branches in order.
	var node func(t Transition, br Branch, indent string) error
	node = func(t Transition, br Branch, indent string) error {
		if br.Effect == "" {
			return leaf(t, br, indent)
		}
		outcome := n + camel(br.Effect) + "Outcome"
		fmt.Fprintf(&b, "%sswitch (fx.%s()) {\n", indent, br.Effect)
		for _, key := range br.Outcomes.Keys {
			fmt.Fprintf(&b, "%scase %s::%s:\n", indent, outcome, key)
			for _, sub := range br.Outcomes.Values[key] {
				in := indent + "    "
				if sub.Guard != "" {
					text, err := scope.print(sub.Guard)
					if err != nil {
						return fmt.Errorf("transition %s guard: %w", t.Name, err)
					}
					fmt.Fprintf(&b, "%sif (%s) {\n", in, stripOuterParens(text))
				} else {
					fmt.Fprintf(&b, "%s{\n", in)
				}
				if err := node(t, sub, in+"    "); err != nil {
					return err
				}
				fmt.Fprintf(&b, "%s}\n", in)
			}
			fmt.Fprintf(&b, "%s    break;\n", indent)
		}
		fmt.Fprintf(&b, "%s}\n", indent)
		return nil
	}

	for _, event := range m.Events.Keys {
		fmt.Fprintf(&b, "    case %sEvent::%s:\n", n, event)
		for _, t := range m.Transitions {
			if t.On != event {
				continue
			}
			var conds []string
			if !t.From.Any {
				var states []string
				for _, s := range t.From.States {
					states = append(states, "state == S::"+s)
				}
				conds = append(conds, "("+strings.Join(states, " || ")+")")
			}
			if t.Guard != "" {
				text, err := scope.print(t.Guard)
				if err != nil {
					return "", fmt.Errorf("transition %s guard: %w", t.Name, err)
				}
				conds = append(conds, text)
			}
			if len(conds) > 0 {
				cond := strings.Join(conds, " && ")
				if len(conds) == 1 {
					cond = stripOuterParens(cond)
				}
				fmt.Fprintf(&b, "        if (%s) {\n", cond)
			} else {
				b.WriteString("        {\n")
			}
			if err := node(t, t.Branch, "            "); err != nil {
				return "", err
			}
			b.WriteString("        }\n")
		}
		b.WriteString("        break;\n")
	}
	b.WriteString("    }\n    return step;\n}\n\n")
	emitCppTrace(&b, m)
	return b.String(), nil
}

// traceValue appends one value of a definition type to `r` as TLA+ text.
func traceValue(typ, expr string) string {
	switch typ {
	case "bool":
		return "detail::trace_bool(r, " + expr + ");"
	case "round":
		return "detail::trace_round(r, " + expr + ");"
	case "sym":
		return "detail::trace_sym(r, " + expr + ");"
	}
	return "detail::trace_int(r, static_cast<std::int64_t>(" + expr + "));"
}

// emitCppTrace writes what lets a step be recorded as a TLA+ record and
// checked against the TLA+ operator generated from the same definition
// (formal/StepTrace.tla, scripts/check-traces.sh): names for the enums, a
// wrapper around the executor's `fx` that remembers each outcome and
// extern value the step consulted, and <name>_step_traced, which the
// executor calls in place of <name>_step. With no trace sink set it is
// the plain step.
func emitCppTrace(b *strings.Builder, m *Machine) {
	n := m.Name
	lower := strings.ToLower(n)

	fmt.Fprintf(b, "inline const char* %s_state_name(%s s) {\n    switch (s) {\n", lower, m.StateType)
	for _, s := range m.States {
		fmt.Fprintf(b, "    case %s::%s: return %q;\n", m.StateType, s, s)
	}
	b.WriteString("    }\n    return \"?\";\n}\n\n")

	fmt.Fprintf(b, "inline const char* event_name(%sEvent e) {\n    switch (e) {\n", n)
	for _, e := range m.Events.Keys {
		fmt.Fprintf(b, "    case %sEvent::%s: return %q;\n", n, e, e)
	}
	b.WriteString("    }\n    return \"?\";\n}\n\n")

	fmt.Fprintf(b, "inline const char* cmd_name(%sCmdKind k) {\n    switch (k) {\n", n)
	for _, c := range m.Commands.Keys {
		fmt.Fprintf(b, "    case %sCmdKind::%s: return %q;\n", n, c, c)
	}
	b.WriteString("    }\n    return \"?\";\n}\n\n")

	for _, name := range m.Effects.Keys {
		outcome := n + camel(name) + "Outcome"
		fmt.Fprintf(b, "inline const char* outcome_name(%s o) {\n    switch (o) {\n", outcome)
		for _, o := range m.Effects.Values[name].Outcomes {
			fmt.Fprintf(b, "    case %s::%s: return %q;\n", outcome, o, o)
		}
		b.WriteString("    }\n    return \"?\";\n}\n\n")
	}

	fmt.Fprintf(b, "/// `fx` for a recorded step: passes every call through and keeps what it\n"+
		"/// returned. An effect the step did not consult stays \"-\", an extern 0.\n")
	fmt.Fprintf(b, "template <class Fx>\nstruct %sTraced {\n    Fx& fx;\n", n)
	if !m.legacy {
		b.WriteString("    std::string ran{}, calls{};\n")
	}
	for _, name := range m.Effects.Keys {
		fmt.Fprintf(b, "    const char* %s_seen = \"-\";\n", name)
	}
	for _, name := range m.Externs.Keys {
		fmt.Fprintf(b, "    %s %s_seen{};\n", varTypes[m.Externs.Values[name].Type], name)
	}
	for _, name := range m.Effects.Keys {
		record := ""
		if !m.legacy {
			record = fmt.Sprintf("        if (!ran.empty()) ran += \", \";\n        ran += %s;\n        if (!calls.empty()) calls += \", \";\n        calls += %s;\n", cppQuote(fmt.Sprintf("%q", name)), cppQuote(fmt.Sprintf("%q", name)))
		}
		fmt.Fprintf(b, "    %s%sOutcome %s() {\n%s        auto o = fx.%s();\n        %s_seen = outcome_name(o);\n        return o;\n    }\n",
			n, camel(name), name, record, name, name)
	}
	for _, name := range m.Externs.Keys {
		record := ""
		if !m.legacy {
			record = fmt.Sprintf("if (!calls.empty()) calls += \", \"; calls += %s; ", cppQuote(fmt.Sprintf("%q", name)))
		}
		fmt.Fprintf(b, "    %s %s() { %sreturn %s_seen = fx.%s(); }\n",
			varTypes[m.Externs.Values[name].Type], name, record, name, name)
	}
	b.WriteString("};\n\n")

	fmt.Fprintf(b, "inline void %s_trace_vars(std::string& r, const %sVars& v) {\n    r += \"[\";\n", lower, n)
	for i, name := range m.Vars.Keys {
		sep := ""
		if i > 0 {
			sep = ", "
		}
		fmt.Fprintf(b, "    r += \"%s%s |-> \"; %s\n", sep, name, traceValue(m.Vars.Values[name].Type, "v."+name))
	}
	if len(m.Vars.Keys) == 0 {
		b.WriteString("    (void)v;\n    r += \"key \\\\in {} |-> key\";\n")
	}
	b.WriteString("    r += \"]\";\n}\n\n")

	fmt.Fprintf(b, "/// One step as a TLA+ record: what went in, what the effects and externs\n"+
		"/// returned, and what came out.\n")
	fmt.Fprintf(b, "template <class Fx>\nstd::string %s_trace_record(%s state, const %sVars& v, %sEvent event,\n", lower, m.StateType, n, n)
	fmt.Fprintf(b, "        const %sInput& msg, const %sTraced<Fx>& fx, const %sStep& step) {\n", n, n, n)
	fmt.Fprintf(b, "    std::string r = \"[state |-> \\\"\";\n    r += %s_state_name(state);\n", lower)
	fmt.Fprintf(b, "    r += \"\\\", v |-> \"; %s_trace_vars(r, v);\n", lower)
	b.WriteString("    r += \", event |-> \\\"\"; r += event_name(event);\n    r += \"\\\", msg |-> [\";\n")
	for i, name := range m.Input.Keys {
		sep := ""
		if i > 0 {
			sep = ", "
		}
		fmt.Fprintf(b, "    r += \"%s%s |-> \"; %s\n", sep, name, traceValue(m.Input.Values[name].Type, "msg."+name))
	}
	if len(m.Input.Keys) == 0 {
		b.WriteString("    (void)msg;\n    r += \"key \\\\in {} |-> key\";\n")
	}
	b.WriteString("    r += \"], fx |-> [\";\n")
	first := true
	for _, name := range m.Effects.Keys {
		sep := ""
		if !first {
			sep = ", "
		}
		first = false
		fmt.Fprintf(b, "    r += \"%s%s |-> \\\"\"; r += fx.%s_seen; r += \"\\\"\";\n", sep, name, name)
	}
	for _, name := range m.Externs.Keys {
		sep := ""
		if !first {
			sep = ", "
		}
		first = false
		fmt.Fprintf(b, "    r += \"%s%s |-> \"; %s\n", sep, name, traceValue(m.Externs.Values[name].Type, "fx."+name+"_seen"))
	}
	if first {
		b.WriteString("    (void)fx;\n    r += \"key \\\\in {} |-> key\";\n")
	}
	fmt.Fprintf(b, "    r += \"], next |-> \\\"\"; r += %s_state_name(step.next);\n", lower)
	fmt.Fprintf(b, "    r += \"\\\", vars |-> \"; %s_trace_vars(r, step.vars);\n", lower)
	b.WriteString("    r += \", cmds |-> <<\";\n")
	count := "step.cmds.size()"
	if m.InlineCommands {
		count = "step.cmd_count"
	}
	fmt.Fprintf(b, "    for (std::size_t i = 0; i < %s; ++i) {\n", count)
	b.WriteString("        r += i ? \", \\\"\" : \"\\\"\"; r += cmd_name(step.cmds[i].kind); r += \"\\\"\";\n    }\n")
	if m.hasMessages() {
		b.WriteString("    r += \">>, sends |-> <<\";\n")
		b.WriteString("    for (std::size_t i = 0; i < step.sends.size(); ++i) {\n        if (i) r += \", \";\n        trace_msg(r, step.sends[i]);\n    }\n")
	}
	if !m.legacy {
		cppObservations(b, m)
	}
	b.WriteString("    r += \">>, transition |-> \\\"\"; r += transition_name(step.transition);\n")
	b.WriteString("    r += \"\\\"]\";\n    return r;\n}\n\n")

	fmt.Fprintf(b, "/// %s_step, recorded when a trace sink is set (a test seam).\n", lower)
	fmt.Fprintf(b, "template <class Fx>\n%sStep %s_step_traced(%s state, const %sVars& v, %sEvent event,\n", n, lower, m.StateType, n, n)
	fmt.Fprintf(b, "        const %sInput& msg, Fx& fx) {\n", n)
	fmt.Fprintf(b, "    if (!detail::machine_trace) return %s_step(state, v, event, msg, fx);\n", lower)
	fmt.Fprintf(b, "    %sTraced<Fx> traced{fx};\n", n)
	fmt.Fprintf(b, "    auto step = %s_step(state, v, event, msg, traced);\n", lower)
	fmt.Fprintf(b, "    detail::machine_trace(%q, %s_trace_record(state, v, event, msg, traced, step));\n", n, lower)
	b.WriteString("    return step;\n}\n")
}

// cppSendScope prints a send's field values: `next.<var>` is the variable
// after the step's updates, which the leaf has already written.
type cppSendScope struct{ cppScope }

func (s cppSendScope) Next(field string) (string, error) {
	if !s.m.Vars.Has(field) {
		return "", fmt.Errorf("unknown next.%s", field)
	}
	return "step.vars." + field, nil
}

// C++ does not specify which function argument is evaluated first.
// Sequence two supplier reads explicitly, as in Go. && and || already
// evaluate left to right, including short circuiting.
func (s cppScope) orderedOperands(x Binary, l, r string) (string, bool) {
	if s.m.legacy || !s.m.ordered[x] {
		return "", false
	}
	return "([&]() { auto lhs = " + l + "; auto rhs = " + r + "; return " + s.arithmeticExpr(x, "lhs", "rhs") + "; }())", true
}
