// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package machgen

import (
	"fmt"
	"slices"
	"strings"
)

// Arguments follow command order and declaration order. Text is UTF-8
// encoded as hex so TLA+ never interprets host-language escape sequences.
func (m *Machine) observations(br Branch) (string, error) {
	args := []string{}
	for _, e := range br.Emits {
		for _, a := range m.Commands.Values[e.Command].Args.Keys {
			v := e.Args[a]
			switch m.arguments[a] {
			case "code", "text":
				v = fmt.Sprintf("\"%x\"", v)
			default:
				var err error
				v, err = newTLAScope(m).print(v)
				if err != nil {
					return "", err
				}
			}
			args = append(args, v)
		}
	}
	log := "<<>>"
	if br.Log != nil {
		log = fmt.Sprintf("<<%d, \"%x\">>", slices.Index([]string{"Debug", "Info", "Warn", "Error"}, br.Log.Level), br.Log.Text)
	}
	return ", args |-> <<" + strings.Join(args, ", ") + ">>, log |-> " + log, nil
}

func goObservations(b *strings.Builder, m *Machine) {
	b.WriteString(`
 r.WriteString(">>, ran |-> <<"+strings.Join(fx.Ran,", ")+">>, calls |-> <<"+strings.Join(fx.Calls,", ")+">>, args |-> <<")
 var args []string
`)
	if len(m.arguments) > 0 {
		b.WriteString("for _,c:=range step.Cmds{switch c.Kind{\n")
		for _, k := range m.Commands.Keys {
			fmt.Fprintf(b, "case %sCmd%s:\n", m.Name, camel(k))
			for _, a := range m.Commands.Values[k].Args.Keys {
				v := "c." + camel(a)
				switch m.arguments[a] {
				case "code", "text":
					v = "strconv.Quote(traceHex(" + v + "))"
				case "bool":
					v = "strings.ToUpper(strconv.FormatBool(" + v + "))"
				default:
					v = "strconv.FormatUint(uint64(" + v + "),10)"
				}
				fmt.Fprintf(b, "args=append(args,%s)\n", v)
			}
		}
		b.WriteString("}}\n")
	}
	b.WriteString(`
 r.WriteString(strings.Join(args,", ")+">>, log |-> <<")
 if step.Logged{r.WriteString(strconv.Itoa(int(step.LogLevel))+", "+strconv.Quote(traceHex(step.Log)))}
`)
}

func cppObservations(b *strings.Builder, m *Machine) {
	b.WriteString(`
    r += ">>, ran |-> <<" + fx.ran + ">>, calls |-> <<" + fx.calls + ">>, args |-> <<";
`)
	if len(m.arguments) > 0 {
		count := "step.cmds.size()"
		if m.InlineCommands {
			count = "step.cmd_count"
		}
		fmt.Fprintf(b, "    bool first = true;\n    for (std::size_t i = 0; i < %s; ++i) {\n        auto& c = step.cmds[i];\n        switch (c.kind) {\n", count)
		for _, k := range m.Commands.Keys {
			fmt.Fprintf(b, "        case %sCmdKind::%s:\n", m.Name, k)
			for _, a := range m.Commands.Values[k].Args.Keys {
				b.WriteString("            if (!first) r += \", \";\n            first = false;\n")
				v := "c." + a
				switch m.arguments[a] {
				case "code":
					v = "detail::trace_hex(code_name(" + v + "))"
				case "text":
					v = "detail::trace_hex(" + v + ")"
				case "bool":
					v = "(" + v + " ? \"TRUE\" : \"FALSE\")"
				default:
					v = "std::to_string(" + v + ")"
				}
				fmt.Fprintf(b, "            r += %s;\n", v)
			}
			b.WriteString("            break;\n")
		}
		b.WriteString("        }\n    }\n")
	}
	b.WriteString(`
    r += ">>, log |-> <<";
    if (step.log) r += std::to_string(static_cast<int>(step.log_level)) + ", " + detail::trace_hex(step.log);
`)
}

// Every emitted packet must survive the wire and map to the right receiver.
func receiveChecks(b *strings.Builder, p *Protocol, cpp bool) {
	if !p.hasWire() {
		return
	}
	if cpp {
		b.WriteString(`
        for (auto& sent : step.sends) {
            std::vector<std::uint8_t> bytes;
            if (!encode(sent, bytes)) wire_failure("cannot encode send");
            auto d = decode(bytes.data(), bytes.size());
            if (!d || *d != sent) wire_failure("wire mismatch");
            switch (d->type) {
`)
	} else {
		b.WriteString(`
 for _,sent:=range step.Sends {
 data,ok:=Encode(sent);if !ok{wireFailure("cannot encode send")}
 d,ok:=Decode(data);if !ok||d!=sent{wireFailure("wire mismatch")}
 switch d.Type {
`)
	}
	for _, key := range p.Messages.Keys {
		msg := p.Messages.Values[key]
		n := msg.To
		if cpp {
			fmt.Fprintf(b, `            case MsgType::%s: {
                %sEvent ev;
                %sInput in;
                if (!%s_from_message(*d, ev, in) || ev != %sEvent::recv_%s) wire_failure("wrong event");
`, key, n, n, strings.ToLower(n), n, key)
		} else {
			fmt.Fprintf(b, "case Msg%s: ev,in,ok:=%sFromMessage(d); _=in; if !ok||ev!=%sEv%s{wireFailure(\"wrong event\")}\n", camel(key), n, n, camel("recv_"+key))
		}
		for _, f := range p.msgFields() {
			if f != "proto" {
				if !p.Machines.Values[n].Input.Has("has_" + f) {
					continue
				}
				want := fmt.Sprint(msg.Fields.Has(f))
				if since := msg.Fields.Values[f].Since; since > 0 {
					proto := "sent.Proto"
					if cpp {
						proto = "sent.proto"
					}
					want = fmt.Sprintf("(%s >= %d)", proto, since)
				}
				if cpp {
					fmt.Fprintf(b, "                if (in.has_%s != %s) wire_failure(\"wrong presence: %s\");\n", f, want, f)
				} else {
					fmt.Fprintf(b, "if in.Has%s!=%s{wireFailure(\"wrong presence: %s\")}\n", camel(f), want, f)
				}
			}
			if cpp {
				fmt.Fprintf(b, "                if (in.%s != sent.%s) wire_failure(\"wrong field\");\n", f, f)
			} else {
				fmt.Fprintf(b, "if in.%s!=sent.%s{wireFailure(\"wrong field\")}\n", camel(f), camel(f))
			}
		}
		if cpp {
			b.WriteString("                break;\n            }\n")
		}
	}
	if cpp {
		b.WriteString("            default: wire_failure(\"wrong type\");\n            }\n        }\n")
	} else {
		b.WriteString("default:wireFailure(\"wrong type\")\n}}\n")
	}
}
