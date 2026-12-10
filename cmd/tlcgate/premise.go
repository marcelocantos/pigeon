// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package main

import (
	"strings"
)

// A token of a TLA+ expression, with its byte span in the source text
// and whether it is the first token on its line.
type token struct {
	text       string
	start, end int
	col        int
	lineLead   bool
}

// tokenize splits comment-free TLA+ expression text into tokens. It
// knows enough of the grammar to find brackets, junctions, implications,
// quantifiers and colons; everything else is an opaque token.
func tokenize(src string) []token {
	var toks []token
	col, lineHasTok := 0, false
	add := func(start, end int) {
		toks = append(toks, token{text: src[start:end], start: start, end: end, col: col, lineLead: !lineHasTok})
		lineHasTok = true
	}
	multi := []string{"<=>", "|->", "..", "=>", "~>", "/\\", "\\/", "<<", ">>", "->", "<-", "==", "/=", "=<", ">=", "<=", "::", "[]", "<>"}
	for i := 0; i < len(src); {
		c := src[i]
		switch {
		case c == '\n':
			i++
			col, lineHasTok = 0, false
			continue
		case c == ' ' || c == '\t' || c == '\r':
			i++
			col++
			continue
		case c == '"':
			j := i + 1
			for j < len(src) && src[j] != '"' {
				if src[j] == '\\' {
					j++
				}
				j++
			}
			j = min(j+1, len(src))
			add(i, j)
			col += j - i
			i = j
			continue
		case isIdentByte(c):
			j := i
			for j < len(src) && isIdentByte(src[j]) {
				j++
			}
			add(i, j)
			col += j - i
			i = j
			continue
		case c == '\\' && i+1 < len(src) && (src[i+1] >= 'a' && src[i+1] <= 'z' || src[i+1] >= 'A' && src[i+1] <= 'Z'):
			j := i + 1
			for j < len(src) && isIdentByte(src[j]) {
				j++
			}
			add(i, j)
			col += j - i
			i = j
			continue
		}
		n := 1
		for _, m := range multi {
			if strings.HasPrefix(src[i:], m) {
				n = len(m)
				break
			}
		}
		// "[]" is the box operator only when nothing sits between the
		// brackets; "[ ]" never appears in these models.
		add(i, i+n)
		col += n
		i += n
	}
	return toks
}

func opens(t string) bool  { return t == "(" || t == "[" || t == "{" || t == "<<" }
func closes(t string) bool { return t == ")" || t == "]" || t == "}" || t == ">>" }

// matchClose returns the index of the token closing toks[i], or -1.
func matchClose(toks []token, i int) int {
	depth := 0
	for j := i; j < len(toks); j++ {
		if opens(toks[j].text) {
			depth++
		} else if closes(toks[j].text) {
			depth--
			if depth == 0 {
				return j
			}
		}
	}
	return -1
}

// depths returns the bracket depth at each token (before the token).
func depths(toks []token) []int {
	d := make([]int, len(toks))
	depth := 0
	for i, t := range toks {
		if closes(t.text) {
			depth--
		}
		d[i] = depth
		if opens(t.text) {
			depth++
		}
	}
	return d
}

// A premise: the conjunction of spans of the source, under a prefix of
// existential quantifier bounds (each the span between \A or \E and its
// colon).
type premise struct {
	bounds [][]token
	spans  [][]token
}

func hasImplication(toks []token) bool {
	for _, t := range toks {
		if t.text == "=>" || t.text == "~>" {
			return true
		}
	}
	return false
}

var blockers = map[string]bool{
	"IF": true, "LET": true, "CASE": true, "CHOOSE": true,
	"\\A": true, "\\E": true, "\\AA": true, "\\EE": true,
	"<=>": true, "\\equiv": true,
}

// premises returns the premises of the implications in a conditional
// invariant: for A => B the premise is A; for \A x \in S : A => B it is
// \E x \in S : A; for a conjunction it is each conjunct's. ok is false
// when the expression holds an implication whose premise cannot be read
// off its syntax; such an invariant must declare Premise_<Name> itself.
func premises(toks []token) (ps []premise, ok bool) {
	if !hasImplication(toks) {
		return nil, true
	}
	for len(toks) > 0 && toks[0].text == "(" && matchClose(toks, 0) == len(toks)-1 {
		toks = toks[1 : len(toks)-1]
	}
	if len(toks) == 0 {
		return nil, false
	}
	if toks[0].text == "[]" {
		return premises(toks[1:])
	}
	d := depths(toks)
	if toks[0].text == "\\A" || toks[0].text == "\\E" {
		for i := 1; i < len(toks); i++ {
			if d[i] == 0 && toks[i].text == ":" {
				bound := toks[1:i]
				if len(bound) == 0 {
					return nil, false
				}
				inner, ok := premises(toks[i+1:])
				if !ok {
					return nil, false
				}
				for _, p := range inner {
					p.bounds = append([][]token{bound}, p.bounds...)
					ps = append(ps, p)
				}
				return ps, true
			}
		}
		return nil, false
	}
	if (toks[0].text == "/\\" || toks[0].text == "\\/") && toks[0].lineLead {
		if toks[0].text == "\\/" {
			return nil, false
		}
		var item []token
		flush := func() bool {
			if len(item) == 0 {
				return true
			}
			inner, ok := premises(item)
			ps = append(ps, inner...)
			item = nil
			return ok
		}
		for i := 1; i < len(toks); i++ {
			t := toks[i]
			if d[i] == 0 && t.lineLead && t.col == toks[0].col && t.text == "/\\" {
				if !flush() {
					return nil, false
				}
				continue
			}
			if t.lineLead && t.col <= toks[0].col {
				return nil, false
			}
			item = append(item, t)
		}
		if !flush() {
			return nil, false
		}
		return ps, true
	}
	for i, t := range toks {
		if d[i] != 0 {
			continue
		}
		if blockers[t.text] || ((t.text == "/\\" || t.text == "\\/") && t.lineLead) {
			return nil, false
		}
		if t.text == "~>" {
			return []premise{{spans: [][]token{toks[:i]}}}, true
		}
		if t.text == "=>" {
			left := toks[:i]
			inner, ok := premises(toks[i+1:])
			if !ok {
				return nil, false
			}
			ps = []premise{{spans: [][]token{left}}}
			for _, p := range inner {
				p.spans = append([][]token{left}, p.spans...)
				ps = append(ps, p)
			}
			return ps, true
		}
	}
	// No top-level implication: a conjunction of conditionals.
	var cuts []int
	for i, t := range toks {
		if d[i] != 0 {
			continue
		}
		if t.text == "\\/" {
			return nil, false
		}
		if t.text == "/\\" {
			cuts = append(cuts, i)
		}
	}
	if len(cuts) == 0 {
		return nil, false
	}
	prev := 0
	for _, c := range append(cuts, len(toks)) {
		inner, ok := premises(toks[prev:c])
		if !ok {
			return nil, false
		}
		ps = append(ps, inner...)
		prev = c + 1
	}
	return ps, true
}

// spanText is the source text of a token span on one line. Joining the
// source (rather than the tokens) keeps multi-character operators such as
// "..", "\\o" and "@@" intact.
func spanText(src string, toks []token) string {
	return strings.Join(strings.Fields(src[toks[0].start:toks[len(toks)-1].end]), " ")
}

// render writes a premise as a TLA+ expression. Spans that hold a
// junction list keep their source layout, which only works for a premise
// that is that single span; anything else is reported as unrenderable.
func (p premise) render(src string) (string, bool) {
	var parts []string
	for _, s := range p.spans {
		if len(s) == 0 {
			return "", false
		}
		for _, t := range s[1:] {
			if (t.text == "/\\" || t.text == "\\/") && t.lineLead {
				if len(p.spans) != 1 || len(p.bounds) != 0 {
					return "", false
				}
				first := s[0]
				return "\n" + strings.Repeat(" ", first.col) + src[first.start:s[len(s)-1].end], true
			}
		}
		parts = append(parts, "("+spanText(src, s)+")")
	}
	out := strings.Join(parts, " /\\ ")
	for i := len(p.bounds) - 1; i >= 0; i-- {
		out = "\\E " + spanText(src, p.bounds[i]) + " : " + out
	}
	return out, true
}
