// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package machgen

import (
	"fmt"
	"strings"
)

// Saturate each operation, before subsequent comparisons or arithmetic.
// Test before adding/subtracting so even signed C++ never overflows.
type limits struct{ lo, hi string }

var ranges = map[string]limits{
	"u8": {"0", "255"}, "u16": {"0", "65535"}, "u32": {"0", "4294967295"},
	"round": {"0", "18446744073709551615"}, "seq": {"-9223372036854775808", "9223372036854775807"},
	"int": {"-2147483648", "2147483647"},
}

func arithmeticName(op, typ string) string {
	if op == "+" {
		return "add_" + typ
	}
	return "sub_" + typ
}
func emitArithmetic(b *strings.Builder, p *Protocol, cpp bool) {
	used := map[string]bool{}
	for _, m := range p.machines() {
		for x, t := range m.arithmetic {
			used[arithmeticName(x.Op, t)] = true
		}
	}
	for _, t := range []string{"u8", "u16", "u32", "int", "seq", "round"} {
		for _, op := range []string{"+", "-"} {
			name := arithmeticName(op, t)
			if !used[name] {
				continue
			}
			lim := ranges[t]
			if cpp {
				fmt.Fprintf(b, "inline %[1]s %[2]s(%[1]s a, %[1]s b) {\n    constexpr auto hi = std::numeric_limits<%[1]s>::max();\n    constexpr auto lo = std::numeric_limits<%[1]s>::lowest();\n", varTypes[t], name)
			} else {
				fmt.Fprintf(b, "func %s(a,b %s)%s{\nconst lo=%s;const hi=%s\n", name, goTypes[t], goTypes[t], lim.lo, lim.hi)
			}
			if lim.lo == "0" {
				if op == "+" {
					b.WriteString("    if (a > hi - b) { return hi; }\n")
				} else {
					b.WriteString("    if (a < b) { return lo; }\n")
				}
			} else if op == "+" {
				b.WriteString("    if (b > 0 && a > hi - b) { return hi; }\n    if (b < 0 && a < lo - b) { return lo; }\n")
			} else {
				b.WriteString("    if (b > 0 && a < lo + b) { return lo; }\n    if (b < 0 && a > hi + b) { return hi; }\n")
			}
			fmt.Fprintf(b, "    return a %s b;\n}\n\n", op)
		}
	}
}
func (s cppScope) arithmeticExpr(x Binary, l, r string) string {
	if t := s.m.arithmetic[x]; !s.m.legacy && t != "" {
		return arithmeticName(x.Op, t) + "(" + l + ", " + r + ")"
	}
	return s.Binary(x.Op, l, r)
}
func (s tlaScope) arithmeticExpr(x Binary, l, r string) string {
	t := s.m.arithmetic[x]
	v := s.Binary(x.Op, l, r)
	if s.m.legacy || t == "" {
		return v
	}
	// TLC represents integers with a signed machine word. Avoid evaluating
	// large powers on the bounded path, while specifying full TLA+ semantics.
	bits := widths[t]
	hi := fmt.Sprintf("(2^%d - 1)", bits)
	lo := "0"
	if ranges[t].lo != "0" {
		lo = fmt.Sprintf("(0 - 2^%d)", bits)
	}
	if bits > 30 {
		return fmt.Sprintf("(LET z == %s IN IF z < 0 THEN %s ELSE IF z <= 2147483647 THEN z ELSE IF z > %s THEN %s ELSE z)", v, negative(t, lo), hi, hi)
	}
	return fmt.Sprintf("(LET z == %s IN IF z < 0 THEN 0 ELSE IF z > %s THEN %s ELSE z)", v, hi, hi)
}
func negative(t, lo string) string {
	if lo == "0" {
		return "0"
	}
	return "(IF z >= (0 - 2147483647) THEN z ELSE IF z < " + lo + " THEN " + lo + " ELSE z)"
}
