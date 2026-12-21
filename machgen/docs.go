// Copyright 2026 The sqlpipe Authors
// SPDX-License-Identifier: Apache-2.0

package machgen

import (
	"fmt"
	"strings"
)

// emitDocs writes the protocol as a page a person reads: what is sent,
// what each side does, and what is checked. It is printed from the
// description, so it cannot fall behind the code.
func emitDocs(p *Protocol, examples []wireExample) string {
	var b strings.Builder
	fmt.Fprintf(&b, "# %s\n\n> Generated from `%s` by machgen. Do not edit.\n\n", p.Name, baseName(p.Path))
	if p.Desc != "" {
		b.WriteString(strings.Join(wrapWords(p.Desc, 76), "\n") + "\n\n")
	}
	if v := p.Versions; v != nil {
		fmt.Fprintf(&b, "Wire versions %d to %d. Every message says the version it is written at.\n\n", v.Base, v.Current)
	}
	if len(p.Messages.Keys) > 0 {
		b.WriteString("## Messages\n\n| Message | Tag | From | To | Fields (wire, since) | What it says |\n|---|---|---|---|---|---|\n")
		for _, name := range p.Messages.Keys {
			msg := p.Messages.Values[name]
			var fields []string
			for _, f := range msg.Fields.Keys {
				field := msg.Fields.Values[f]
				text := fmt.Sprintf("`%s` %s", f, field.Wire)
				if field.Since > 0 {
					text += fmt.Sprintf(", since %d", field.Since)
				}
				fields = append(fields, text)
			}
			since := ""
			if msg.Since > 0 {
				since = fmt.Sprintf(" (since %d)", msg.Since)
			}
			fmt.Fprintf(&b, "| `%s`%s | %d | %s | %s | %s | %s |\n", name, since, msg.Tag, msg.From, msg.To, strings.Join(fields, "; "), msg.Desc)
		}
		if p.hasWire() {
			b.WriteString("\nOne byte of tag")
			if p.Versions != nil {
				b.WriteString(", one of version")
			}
			b.WriteString(", then the fields in order, little-endian.\n\n### Examples\n\n| Message | Version | Bytes |\n|---|---|---|\n")
			for _, ex := range examples {
				fmt.Fprintf(&b, "| `%s` | %d | `%s` |\n", ex.Msg, ex.Proto, ex.Hex)
			}
			b.WriteString("\n")
		} else {
			b.WriteString("\nTransport and encoding are external.\n\n")
		}
	}
	for _, m := range p.machines() {
		fmt.Fprintf(&b, "## %s\n\n", m.Name)
		if m.Desc != "" {
			b.WriteString(strings.Join(wrapWords(m.Desc, 76), "\n") + "\n\n")
		}
		fmt.Fprintf(&b, "States: %s. Starts in %s.\n\n", strings.Join(m.States, ", "), m.Initial)
		if len(m.Vars.Keys) > 0 {
			b.WriteString("| Variable | Type | Starts | Meaning |\n|---|---|---|---|\n")
			for _, name := range m.Vars.Keys {
				v := m.Vars.Values[name]
				fmt.Fprintf(&b, "| `%s` | %s | `%s` | %s |\n", name, v.Type, v.Initial, v.Desc)
			}
			b.WriteString("\n")
		}
		b.WriteString("For each event the transitions are tried in this order and the first that fits is taken.\n\n")
		b.WriteString("| Event | Transition | From | When | To | Does |\n|---|---|---|---|---|---|\n")
		for _, event := range m.Events.Keys {
			for _, t := range m.Transitions {
				if t.On != event {
					continue
				}
				from := "any"
				if !t.From.Any {
					from = strings.Join(t.From.States, ", ")
				}
				when := ""
				if t.Guard != "" {
					when = "`" + strings.ReplaceAll(t.Guard, "|", "\\|") + "`"
				}
				var tos, does []string
				tr := t
				eachLeaf(&tr.Branch, func(br *Branch) {
					tos = appendNew(tos, br.To)
					for _, name := range br.Updates.Keys {
						does = appendNew(does, fmt.Sprintf("`%s = %s`", name, strings.ReplaceAll(br.Updates.Values[name], "|", "\\|")))
					}
					for _, s := range br.Sends {
						does = appendNew(does, "send `"+s.Msg+"`")
					}
					for _, e := range br.Emits {
						does = appendNew(does, e.Command)
					}
				})
				if t.Effect != "" {
					does = append([]string{"by outcome of " + t.Effect}, does...)
				}
				fmt.Fprintf(&b, "| `%s` | `%s` | %s | %s | %s | %s |\n", event, t.Name, from, when, strings.Join(tos, " / "), strings.Join(does, "; "))
			}
		}
		b.WriteString("\n")
		if len(m.Properties) > 0 {
			b.WriteString("Checked against any peer and any executor:\n\n")
			for _, prop := range m.Properties {
				fmt.Fprintf(&b, "- **%s** (%s): %s\n", prop.Name, prop.Kind, prop.Desc)
			}
			b.WriteString("\n")
		}
	}
	if s := p.System; s != nil {
		b.WriteString("## The system\n\n")
		fmt.Fprintf(&b, "Messages arrive in any order. Up to %d may be lost and up to %d repeated.", s.Network.Lose, s.Network.Duplicate)
		if s.Network.Capacity > 0 {
			fmt.Fprintf(&b, " The model follows up to %d in flight at once.", s.Network.Capacity)
		}
		b.WriteString("\n\n")
		b.WriteString("| The world | Does | When | How often |\n|---|---|---|---|\n")
		for _, name := range s.Environment.Keys {
			e := s.Environment.Values[name]
			often := fmt.Sprintf("up to %d times", e.Budget)
			if e.Free {
				often = "unlimited"
			} else if e.Owed {
				often = "owed while enabled"
			}
			does := fmt.Sprintf("`%s` on %s", e.Event, e.To)
			if e.Clears {
				does += ", and every message in flight is lost"
			}
			when := ""
			if e.When != "" {
				when = "`" + strings.ReplaceAll(e.When, "|", "\\|") + "`"
			}
			fmt.Fprintf(&b, "| %s | %s | %s | %s |\n", name, does, when, often)
		}
		b.WriteString("\nChecked of the whole system:\n\n")
		for _, prop := range s.Properties {
			fmt.Fprintf(&b, "- **%s**: %s\n", prop.Name, prop.Desc)
		}
	}
	b.WriteString("\n## Exploration limits\n\n")
	for _, m := range p.machines() {
		fmt.Fprintf(&b, "\n**%s**\n", m.Name)
		for _, t := range []string{"int", "seq", "round", "u8", "u16", "u32"} {
			fmt.Fprintf(&b, "\n- %s inputs use %s. Numeric state is bounded to ±%d in the individual model.\n", t, m.anyDomain(t, false), m.bound(t))
		}
	}
	if s := p.System; s != nil {
		fmt.Fprintf(&b, "\nThe system follows at most %d messages in flight. Larger histories are excluded. Patient timers require an empty network. Weak fairness applies to the aggregate step only. An owed event prevents quiet but can starve. The system uses the individual limits unless overridden below.\n", s.Network.Capacity)
		for _, k := range s.Bounds.Keys {
			fmt.Fprintf(&b, "\n- %s safety limit %d.\n", k, s.Bounds.Values[k])
		}
		for _, prop := range s.Properties {
			for _, k := range prop.Within.Keys {
				fmt.Fprintf(&b, "- %s must settle within %d. Exploration allows one extra step to detect a breach.\n", k, prop.Within.Values[k])
			}
		}
	}
	return b.String()
}

func appendNew(list []string, s string) []string {
	for _, x := range list {
		if x == s {
			return list
		}
	}
	return append(list, s)
}
