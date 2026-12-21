// Copyright 2026 The sqlpipe Authors
// SPDX-License-Identifier: Apache-2.0

package machgen

import (
	"fmt"
	"strings"
	"unicode"
)

// A standalone header holds a protocol's machines with everything they
// need: the few types sqlpipe's amalgam otherwise supplies, the message
// record, its codec, and the step recorder. The machines themselves are
// printed by emitCpp, the same printer that writes sqlpipe's region.

func cppWireType(kind string) (width int, signed bool) {
	return wireKinds[kind], kind == "i64"
}

// standaloneMachine is the machine as the standalone header prints it:
// with a state enum of its own rather than one sqlpipe's API declares.
func standaloneMachine(m *Machine) *Machine {
	c := *m
	c.StateType = m.Name + "State"
	c.OwnStateType = true
	return &c
}

func isIdent(s string) bool {
	return s != "" && (unicode.IsLetter(rune(s[0])) || s[0] == '_')
}

func emitCppStandalone(p *Protocol, examples []wireExample) (map[string]string, error) {
	lower := strings.ToLower(p.Name)
	var b strings.Builder
	fmt.Fprintf(&b, "// Generated from %s by machgen. Do not edit: change the\n// description and regenerate.\n", baseName(p.Path))
	b.WriteString("#pragma once\n\n#include <array>\n#include <cstddef>\n#include <cstdint>\n#include <memory>\n#include <limits>\n#include <optional>\n#include <string>\n#include <vector>\n\n")
	fmt.Fprintf(&b, "namespace %s {\n\n", lower)
	b.WriteString("using Seq = std::int64_t;\nusing RoundId = std::uint64_t;\nenum class LogLevel : std::uint8_t { Debug, Info, Warn, Error };\n")

	emitArithmetic(&b, p, true)
	for _, m := range p.machines() {
		if len(m.Timers.Keys) > 0 {
			b.WriteString(`// One token per arm. Only the current callback may deliver the event.
struct Timer {
    using Token = std::shared_ptr<const bool>;
    Token current;
    Token arm() { return current = std::make_shared<const bool>(true); }
    void cancel() { current.reset(); }
    bool fire(const Token& token) {
        if (!current || current != token) return false;
        cancel();
        return true;
    }
};

`)
			break
		}
	}
	// Error codes the commands name, and constants a definition names
	// by a C++ identifier.
	var codes []string
	seenCode := map[string]bool{}
	seenConst := map[string]bool{}
	var consts []string
	var symbols []string
	for _, m := range p.machines() {
		for i := range m.Transitions {
			eachLeaf(&m.Transitions[i].Branch, func(br *Branch) {
				for _, e := range br.Emits {
					if code, ok := e.Args["code"]; ok && !seenCode[code] {
						seenCode[code] = true
						codes = append(codes, code)
					}
				}
			})
		}
		for _, name := range m.Constants.Keys {
			c := m.Constants.Values[name]
			if isIdent(c.Cpp) && !seenConst[c.Cpp] {
				seenConst[c.Cpp] = true
				consts = append(consts, fmt.Sprintf("inline constexpr std::uint32_t %s = %s;", c.Cpp, c.Value()))
			}
		}
		if len(symbols) == 0 {
			symbols = m.symbols()
		}
	}
	if len(codes) > 0 {
		fmt.Fprintf(&b, "enum class ErrorCode : std::uint8_t { None, %s };\n", strings.Join(codes, ", "))
		b.WriteString("inline const char* code_name(ErrorCode code) { switch (code) {\n")
		for _, c := range codes {
			fmt.Fprintf(&b, "case ErrorCode::%s: return %q;\n", c, c)
		}
		b.WriteString("default: return \"?\"; } }\n")
	}
	for _, c := range consts {
		b.WriteString(c + "\n")
	}
	if len(symbols) > 0 {
		fmt.Fprintf(&b, "enum class Sym : std::uint8_t { %s };\n", strings.Join(symbols, ", "))
		b.WriteString("inline const char* sym_name(Sym s) {\n    switch (s) {\n")
		for _, s := range symbols {
			fmt.Fprintf(&b, "    case Sym::%s: return %q;\n", s, s)
		}
		b.WriteString("    }\n    return \"?\";\n}\n")
	}
	b.WriteString("\nnamespace detail {\n")
	b.WriteString(`inline std::string trace_hex(const char* s) {
    const char* digits = "0123456789abcdef";
    std::string out(1, '"');
    if (s) for (; *s; ++s) {
        auto c = static_cast<unsigned char>(*s);
        out += digits[c >> 4];
        out += digits[c & 15];
    }
    return out + '"';
}
`)
	b.WriteString("/// Set to record every step as a TLA+ record (a test seam).\n")
	b.WriteString("inline void (*machine_trace)(const char* machine, const std::string& record) = nullptr;\n")
	b.WriteString("inline void trace_int(std::string& r, std::int64_t v) { r += std::to_string(v); }\n")
	b.WriteString("inline void trace_bool(std::string& r, bool v) { r += v ? \"TRUE\" : \"FALSE\"; }\n")
	b.WriteString("inline void trace_round(std::string& r, RoundId id) { r += std::to_string(id); }\n")
	if len(symbols) > 0 {
		b.WriteString("inline void trace_sym(std::string& r, Sym s) { r += '\"'; r += sym_name(s); r += '\"'; }\n")
	}
	b.WriteString("} // namespace detail\n\n")

	if len(p.Messages.Keys) > 0 {
		emitCppMessages(&b, p)
	}

	b.WriteString("namespace machine {\n\n")
	for _, m := range p.machines() {
		text, err := emitCpp(standaloneMachine(m))
		if err != nil {
			return nil, fmt.Errorf("%s: %w", m.Name, err)
		}
		b.WriteString(text + "\n")
		if m.hasMessages() {
			emitCppFromMessage(&b, m)
		}
	}
	fmt.Fprintf(&b, "} // namespace machine\n\n} // namespace %s\n", lower)

	return map[string]string{
		lower + ".hpp":         b.String(),
		lower + "_conform.cpp": emitCppConform(p, examples),
	}, nil
}

// emitCppMessages writes the flat message record, its TLA+ form and the
// codec.
func emitCppMessages(b *strings.Builder, p *Protocol) {
	fields := p.msgFields()
	any := p.machines()[0]
	b.WriteString("/// Which message a record is.\nenum class MsgType : std::uint8_t {\n    none,\n")
	for _, name := range p.Messages.Keys {
		msg := p.Messages.Values[name]
		fmt.Fprintf(b, "    %s,  ///< %s to %s: %s\n", name, msg.From, msg.To, msg.Desc)
	}
	b.WriteString("};\n\ninline const char* msg_name(MsgType t) {\n    switch (t) {\n    case MsgType::none: return \"none\";\n")
	for _, name := range p.Messages.Keys {
		fmt.Fprintf(b, "    case MsgType::%s: return %q;\n", name, name)
	}
	b.WriteString("    }\n    return \"?\";\n}\n\n")
	b.WriteString("/// A message: one record with every field any message has. The fields a\n/// message does not define, or that its version does not carry, are zero.\n")
	b.WriteString("struct Msg {\n    MsgType type = MsgType::none;\n")
	for _, f := range fields {
		fmt.Fprintf(b, "    %s %s{};\n", varTypes[p.fieldType(f)], f)
	}
	b.WriteString("    bool operator==(const Msg&) const = default;\n};\n\n")

	b.WriteString("inline void trace_msg(std::string& r, const Msg& m) {\n    r += \"[type |-> \\\"\"; r += msg_name(m.type); r += \"\\\"\";\n")
	for _, f := range fields {
		fmt.Fprintf(b, "    r += \", %s |-> \"; %s\n", f, traceValue(p.fieldType(f), "m."+f))
	}
	b.WriteString("    r += \"]\";\n}\n\n")

	if !p.hasWire() {
		return
	}
	b.WriteString("namespace detail {\ninline void put_le(std::vector<std::uint8_t>& out, std::uint64_t v, int width) {\n")
	if p.fault == "cpp-wire-endian" {
		b.WriteString("    for (int i = width - 1; i >= 0; --i) out.push_back(static_cast<std::uint8_t>(v >> (8 * i)));\n")
	} else {
		b.WriteString("    for (int i = 0; i < width; ++i) out.push_back(static_cast<std::uint8_t>(v >> (8 * i)));\n")
	}
	b.WriteString("}\ninline bool get_le(const std::uint8_t* d, std::size_t n, std::size_t& at, int width, std::uint64_t& v) {\n")
	b.WriteString("    if (n - at < static_cast<std::size_t>(width)) return false;\n    v = 0;\n")
	b.WriteString("    for (int i = 0; i < width; ++i) v |= static_cast<std::uint64_t>(d[at + i]) << (8 * i);\n")
	b.WriteString("    at += width;\n    return true;\n}\n} // namespace detail\n\n")

	versioned := p.Versions != nil
	if versioned {
		fmt.Fprintf(b, "// Read the stable envelope before decoding a future body.\ninline bool newer_offer(const std::uint8_t* d, std::size_t n, std::uint8_t tag) { return n >= 2 && d[0] == tag && d[1] > %d; }\n\n", p.Versions.Current)
	}
	b.WriteString("/// The bytes of a message at the version it names. False when the\n/// message does not exist at that version.\n")
	b.WriteString("inline bool encode(const Msg& m, std::vector<std::uint8_t>& out) {\n    out.clear();\n")
	if versioned {
		fmt.Fprintf(b, "    if (m.proto < %d || m.proto > %d) return false;\n", p.Versions.Base, p.Versions.Current)
	}
	b.WriteString("    switch (m.type) {\n")
	for _, name := range p.Messages.Keys {
		msg := p.Messages.Values[name]
		fmt.Fprintf(b, "    case MsgType::%s:\n", name)
		if versioned && msg.Since > 0 {
			fmt.Fprintf(b, "        if (m.proto < %d) return false;\n", msg.Since)
		}
		fmt.Fprintf(b, "        out.push_back(%d);\n", msg.Tag)
		if versioned {
			b.WriteString("        out.push_back(static_cast<std::uint8_t>(m.proto));\n")
		}
		for _, f := range msg.Fields.Keys {
			field := msg.Fields.Values[f]
			width, _ := cppWireType(field.Wire)
			line := fmt.Sprintf("detail::put_le(out, static_cast<std::uint64_t>(m.%s), %d);", f, width)
			if versioned && field.Since > 0 {
				line = fmt.Sprintf("if (m.proto >= %d) %s", field.Since, line)
			}
			b.WriteString("        " + line + "\n")
		}
		b.WriteString("        return true;\n")
	}
	b.WriteString("    default:\n        return false;\n    }\n}\n\n")

	b.WriteString("/// The message some bytes are, or nothing: an unknown tag or version, a\n/// short message, or bytes after its last field.\n")
	b.WriteString("inline std::optional<Msg> decode(const std::uint8_t* d, std::size_t n) {\n")
	head := 1
	if versioned {
		head = 2 // tag and version
	}
	fmt.Fprintf(b, "    if (n < %d) return std::nullopt;\n    Msg m;\n    std::size_t at = %d;\n    std::uint64_t x = 0;\n    (void)x;\n", head, head)
	if versioned {
		fmt.Fprintf(b, "    m.proto = d[1];\n    if (m.proto < %d || m.proto > %d) return std::nullopt;\n", p.Versions.Base, p.Versions.Current)
	}
	b.WriteString("    switch (d[0]) {\n")
	for _, name := range p.Messages.Keys {
		msg := p.Messages.Values[name]
		fmt.Fprintf(b, "    case %d:\n        m.type = MsgType::%s;\n", msg.Tag, name)
		if versioned && msg.Since > 0 {
			fmt.Fprintf(b, "        if (m.proto < %d) return std::nullopt;\n", msg.Since)
		}
		for _, f := range msg.Fields.Keys {
			field := msg.Fields.Values[f]
			width, signed := cppWireType(field.Wire)
			typ := varTypes[field.Type]
			value := fmt.Sprintf("static_cast<%s>(x)", typ)
			switch {
			case field.Type == "bool":
				value = "x != 0"
			case signed:
				value = fmt.Sprintf("static_cast<%s>(static_cast<std::int64_t>(x))", typ)
			}
			line := fmt.Sprintf("if (!detail::get_le(d, n, at, %d, x)) return std::nullopt;\n            m.%s = %s;", width, f, value)
			if field.Type == "bool" {
				line = strings.Replace(line, "x))", "x) || x > 1)", 1)
			}
			if versioned && field.Since > 0 {
				fmt.Fprintf(b, "        if (m.proto >= %d) {\n            %s\n        }\n", field.Since, line)
			} else {
				fmt.Fprintf(b, "        {\n            %s\n        }\n", line)
			}
		}
		b.WriteString("        break;\n")
	}
	b.WriteString("    default:\n        return std::nullopt;\n    }\n    if (at != n) return std::nullopt;\n    return m;\n}\n\n")
	_ = any
}

// emitCppFromMessage writes what a received message is to one machine:
// the event and the facts. Hand-written, this is where a field is left
// out or read from the wrong message.
func emitCppFromMessage(b *strings.Builder, m *Machine) {
	n := m.Name
	lower := strings.ToLower(n)
	p := m.proto
	fmt.Fprintf(b, "/// The event and facts a received message is to the %s machine. False\n/// for a message that is not sent to it.\n", n)
	fmt.Fprintf(b, "inline bool %s_from_message(const Msg& m, %sEvent& event, %sInput& in) {\n    in = {};\n    switch (m.type) {\n", lower, n, n)
	for _, name := range p.Messages.Keys {
		msg := p.Messages.Values[name]
		if msg.To != n {
			continue
		}
		fmt.Fprintf(b, "    case MsgType::%s:\n        event = %sEvent::recv_%s;\n", name, n, name)
		fields := msg.Fields.Keys
		if p.Versions != nil {
			fields = append([]string{"proto"}, fields...)
		}
		for _, f := range fields {
			if f != "proto" {
				test := "true"
				if since := msg.Fields.Values[f].Since; since > 0 {
					test = fmt.Sprintf("m.proto >= %d", since)
				}
				fmt.Fprintf(b, "        in.has_%s = %s;\n        if (in.has_%s) ", f, test, f)
			}
			fmt.Fprintf(b, "        in.%s = m.%s;\n", f, f)
		}
		b.WriteString("        return true;\n")
	}
	b.WriteString("    default:\n        return false;\n    }\n}\n\n")
}

func cppInts(values []int64) string {
	var out []string
	for _, v := range values {
		out = append(out, fmt.Sprintf("%dLL", v))
	}
	return "{" + strings.Join(out, ", ") + "}"
}

func cppDraw(typ string, domain []int64) string {
	if typ == "bool" {
		return fmt.Sprintf("draw(rng, %s) != 0", cppInts(domain))
	}
	return fmt.Sprintf("static_cast<%s>(draw(rng, %s))", varTypes[typ], cppInts(domain))
}

// emitCppConform writes the program that holds the C++ output to the
// description without anyone reading it: the wire examples, and random
// steps recorded for TLC to compare with the generated TLA+ operator.
func emitCppConform(p *Protocol, examples []wireExample) string {
	lower := strings.ToLower(p.Name)
	var b strings.Builder
	fmt.Fprintf(&b, "// Generated from %s by machgen. Do not edit.\n//\n", baseName(p.Path))
	b.WriteString("// usage: conform <StepRecords.tla> <seed> <steps per machine>\n")
	b.WriteString("// Checks the codec against the wire examples, then writes random steps of\n// every machine as the TLA+ module StepRecords.\n")
	fmt.Fprintf(&b, "#include \"%s.hpp\"\n\n#include <cstdio>\n#include <cstdlib>\n#include <fstream>\n#include <initializer_list>\n#include <set>\n\n", lower)
	fmt.Fprintf(&b, "using namespace %s;\nusing namespace %s::machine;\n\nnamespace {\n\n", lower, lower)
	b.WriteString("// The same generator, and the same draws in the same order, as the Go\n// program: the two must write the same file.\n")
	b.WriteString("struct Rng {\n    std::uint64_t x;\n    std::uint64_t next() {\n        x = x * 6364136223846793005ULL + 1442695040888963407ULL;\n        return x >> 33;\n    }\n    std::uint64_t pick(std::uint64_t n) { return next() % n; }\n};\n\n")
	b.WriteString("[[maybe_unused]] std::int64_t draw(Rng& rng, std::initializer_list<std::int64_t> d) {\n    return d.begin()[rng.pick(d.size())];\n}\n\n")

	for _, m0 := range p.machines() {
		m := standaloneMachine(m0)
		n := m.Name
		low := strings.ToLower(n)
		fmt.Fprintf(&b, "struct %sRandFx {\n", n)
		for _, name := range m.Effects.Keys {
			fmt.Fprintf(&b, "    %s%sOutcome %s_v{};\n    %s%sOutcome %s() { return %s_v; }\n", n, camel(name), name, n, camel(name), name, name)
		}
		for _, name := range m.Externs.Keys {
			typ := varTypes[m.Externs.Values[name].Type]
			fmt.Fprintf(&b, "    %s %s_v{};\n    %s %s() { return %s_v; }\n", typ, name, typ, name, name)
		}
		b.WriteString("};\n\n")
		fmt.Fprintf(&b, "void %s_records(Rng& rng, int steps, std::set<std::string>& out) {\n    for (int i = 0; i < steps; ++i) {\n", low)
		fmt.Fprintf(&b, "        auto state = static_cast<%s>(rng.pick(%d));\n        %sVars v;\n", m.StateType, len(m.States), n)
		for _, name := range m.Vars.Keys {
			fmt.Fprintf(&b, "        v.%s = %s;\n", name, cppDraw(m.Vars.Values[name].Type, m.randomDomain(m.Vars.Values[name].Type, false)))
		}
		fmt.Fprintf(&b, "        if (!i) { state = %s_initial_state; v = {}; }\n", low)
		fmt.Fprintf(&b, "        auto event = static_cast<%sEvent>(rng.pick(%d));\n        %sInput msg;\n", n, len(m.Events.Keys), n)
		for _, name := range m.Input.Keys {
			fmt.Fprintf(&b, "        msg.%s = %s;\n", name, cppDraw(m.Input.Values[name].Type, m.randomDomain(m.Input.Values[name].Type, false)))
		}
		fmt.Fprintf(&b, "        %sRandFx fx;\n", n)
		for _, name := range m.Effects.Keys {
			fmt.Fprintf(&b, "        fx.%s_v = static_cast<%s%sOutcome>(rng.pick(%d));\n", name, n, camel(name), len(m.Effects.Values[name].Outcomes))
		}
		for _, name := range m.Externs.Keys {
			x := m.Externs.Values[name]
			if x.Mirrors != "" {
				fmt.Fprintf(&b, "        fx.%s_v = v.%s;\n", name, x.Mirrors)
			} else {
				fmt.Fprintf(&b, "        fx.%s_v = %s;\n", name, cppDraw(x.Type, m.randomDomain(x.Type, x.Nonzero)))
			}
		}
		fmt.Fprintf(&b, "        %sTraced<%sRandFx> traced{fx};\n", n, n)
		fmt.Fprintf(&b, "        auto step = %s_step(state, v, event, msg, traced);\n", low)
		receiveChecks(&b, p, true)
		fmt.Fprintf(&b, "        out.insert(%s_trace_record(state, v, event, msg, traced, step));\n    }\n}\n\n", low)
	}

	b.WriteString("int wire_examples() {\n    int bad = 0;\n")
	if len(examples) > 0 {
		b.WriteString("    struct Example { const char* name; Msg msg; std::vector<std::uint8_t> bytes; };\n    const Example examples[] = {\n")
		for _, ex := range examples {
			var init []string
			init = append(init, "MsgType::"+ex.Msg)
			for _, f := range ex.Fields {
				typ := p.fieldType(f)
				if typ == "bool" {
					init = append(init, fmt.Sprint(ex.Values[f] != 0))
				} else {
					init = append(init, fmt.Sprintf("static_cast<%s>(%dLL)", varTypes[typ], ex.Values[f]))
				}
			}
			var bytes []string
			for i := 0; i+1 < len(ex.Hex); i += 2 {
				bytes = append(bytes, "0x"+ex.Hex[i:i+2])
			}
			fmt.Fprintf(&b, "        {\"%s at version %d\", Msg{%s}, {%s}},\n", ex.Msg, ex.Proto, strings.Join(init, ", "), strings.Join(bytes, ", "))
		}
		b.WriteString("    };\n    for (const auto& e : examples) {\n        std::vector<std::uint8_t> out;\n")
		b.WriteString("        if (!encode(e.msg, out) || out != e.bytes) { std::fprintf(stderr, \"wire: %s does not encode to its example\\n\", e.name); ++bad; }\n")
		b.WriteString("        auto back = decode(e.bytes.data(), e.bytes.size());\n")
		b.WriteString("        if (!back || !(*back == e.msg)) { std::fprintf(stderr, \"wire: %s's example does not decode to it\\n\", e.name); ++bad; }\n")
		b.WriteString("        if (decode(e.bytes.data(), e.bytes.size() - 1)) { std::fprintf(stderr, \"wire: %s decodes with its last byte missing\\n\", e.name); ++bad; }\n")
		b.WriteString("        auto longer = e.bytes;\n        longer.push_back(0);\n")
		b.WriteString("        if (decode(longer.data(), longer.size())) { std::fprintf(stderr, \"wire: %s decodes with a byte after it\\n\", e.name); ++bad; }\n    }\n")
	}
	b.WriteString("    return bad;\n}\n\n} // namespace\n\n")

	b.WriteString("int main(int argc, char** argv) {\n    if (argc != 4) {\n        std::fprintf(stderr, \"usage: conform <StepRecords.tla> <seed> <steps>\\n\");\n        return 2;\n    }\n")
	b.WriteString("    if (int bad = wire_examples()) {\n        std::fprintf(stderr, \"wire: %d failures\\n\", bad);\n        return 1;\n    }\n")
	b.WriteString("    Rng rng{std::strtoull(argv[2], nullptr, 10)};\n    int steps = std::atoi(argv[3]);\n    std::ofstream out(argv[1]);\n    out << \"---- MODULE StepRecords ----\\nEXTENDS Integers\\n\";\n")
	for _, m := range p.machines() {
		low := strings.ToLower(m.Name)
		fmt.Fprintf(&b, "    {\n        std::set<std::string> records;\n        %s_records(rng, steps, records);\n        out << \"%sRecords == <<\\n\";\n        bool first = true;\n", low, m.Name)
		b.WriteString("        for (const auto& r : records) {\n            out << (first ? \"  \" : \", \") << r << \"\\n\";\n            first = false;\n        }\n        out << \">>\\n\";\n    }\n")
	}
	b.WriteString("    out << \"====\\n\";\n    return out.good() ? 0 : 1;\n}\n")
	return b.String()
}
