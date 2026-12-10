// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package main

import (
	"fmt"
	"regexp"
	"strings"
)

// stripComments blanks TLA+ comments (\* to end of line, and nested
// (* ... *) blocks) with spaces, keeping every newline and column so that
// junction-list alignment survives. String literals are left alone.
func stripComments(src string) string {
	b := []byte(src)
	out := make([]byte, len(b))
	copy(out, b)
	depth := 0
	inString := false
	for i := 0; i < len(b); i++ {
		c := b[i]
		if depth > 0 {
			switch {
			case c == '(' && i+1 < len(b) && b[i+1] == '*':
				depth++
				out[i], out[i+1] = ' ', ' '
				i++
			case c == '*' && i+1 < len(b) && b[i+1] == ')':
				depth--
				out[i], out[i+1] = ' ', ' '
				i++
			case c != '\n':
				out[i] = ' '
			}
			continue
		}
		if inString {
			if c == '\\' && i+1 < len(b) {
				i++
			} else if c == '"' {
				inString = false
			}
			continue
		}
		switch {
		case c == '"':
			inString = true
		case c == '(' && i+1 < len(b) && b[i+1] == '*':
			depth = 1
			out[i], out[i+1] = ' ', ' '
			i++
		case c == '\\' && i+1 < len(b) && b[i+1] == '*':
			for i < len(b) && b[i] != '\n' {
				out[i] = ' '
				i++
			}
			i--
		}
	}
	return string(out)
}

// module is the part of a TLA+ module the gate reads: its parameterless
// top-level definitions and its declared variables.
type module struct {
	name string
	// defs maps a parameterless definition's name to its body. The body
	// keeps the definition's lines with the "Name ==" prefix blanked, so
	// columns match the source.
	defs     map[string]string
	defOrder []string
	vars     []string
}

var (
	moduleHeader = regexp.MustCompile(`^-{4,}\s*MODULE\s+([A-Za-z0-9_]+)\s*-{4,}`)
	defHeader    = regexp.MustCompile(`^([A-Za-z_][A-Za-z0-9_]*)\s*(\(|==)`)
	identRe      = regexp.MustCompile(`^[A-Za-z_][A-Za-z0-9_]*`)
)

// parseModule reads the top-level structure of a TLA+ module. It relies
// on the layout every model here uses: each top-level definition and
// declaration starts in column 0 and its continuation lines are indented.
func parseModule(src string) (*module, error) {
	lines := strings.Split(stripComments(src), "\n")
	m := &module{defs: map[string]string{}}
	for i := 0; i < len(lines); i++ {
		line := lines[i]
		if m.name == "" {
			if mm := moduleHeader.FindStringSubmatch(line); mm != nil {
				m.name = mm[1]
			}
			continue
		}
		if line == "" || line[0] == ' ' || line[0] == '\t' {
			continue
		}
		if strings.HasPrefix(line, "====") {
			break
		}
		// Gather this item's continuation lines.
		j := i + 1
		for j < len(lines) && (lines[j] == "" || lines[j][0] == ' ' || lines[j][0] == '\t') {
			j++
		}
		item := lines[i:j]
		i = j - 1
		word := identRe.FindString(line)
		if word == "VARIABLE" || word == "VARIABLES" {
			text := strings.Join(item, "\n")[len(word):]
			for _, f := range strings.Split(text, ",") {
				v := strings.TrimSpace(f)
				if !identRe.MatchString(v) || identRe.FindString(v) != v {
					return nil, fmt.Errorf("cannot read VARIABLES declaration near %q", v)
				}
				m.vars = append(m.vars, v)
			}
			continue
		}
		dm := defHeader.FindStringSubmatchIndex(line)
		if dm == nil || line[dm[4]:dm[5]] != "==" {
			continue // parameterised definition, keyword, or other item
		}
		name := line[dm[2]:dm[3]]
		first := strings.Repeat(" ", dm[5]) + line[dm[5]:]
		body := strings.Join(append([]string{first}, item[1:]...), "\n")
		if _, dup := m.defs[name]; dup {
			return nil, fmt.Errorf("definition %s appears twice", name)
		}
		m.defs[name] = strings.TrimRight(body, " \t\n")
		m.defOrder = append(m.defOrder, name)
	}
	if m.name == "" {
		return nil, fmt.Errorf("no MODULE header")
	}
	return m, nil
}

// cfgKeywords are the section keywords of a TLC configuration file.
var cfgKeywords = map[string]bool{
	"CONSTANT": true, "CONSTANTS": true, "INIT": true, "NEXT": true,
	"SPECIFICATION": true, "INVARIANT": true, "INVARIANTS": true,
	"PROPERTY": true, "PROPERTIES": true, "CONSTRAINT": true,
	"CONSTRAINTS": true, "ACTION_CONSTRAINT": true, "ACTION_CONSTRAINTS": true,
	"SYMMETRY": true, "VIEW": true, "CHECK_DEADLOCK": true,
	"POSTCONDITION": true, "ALIAS": true,
}

type cfgSection struct {
	keyword string
	text    string // the section's text, keyword included, comments blanked
}

// tlcConfig is a parsed TLC .cfg file.
type tlcConfig struct {
	sections []cfgSection
	// outOfScope maps a witness name to the reason the cfg gives for
	// leaving it unreachable.
	outOfScope map[string]string
}

var outOfScopeRe = regexp.MustCompile(`^\s*\\\*\s*tlcgate:\s*out-of-scope\s+(\S+)\s+(.*\S)\s*$`)

func parseConfig(src string) (*tlcConfig, error) {
	c := &tlcConfig{outOfScope: map[string]string{}}
	for _, line := range strings.Split(src, "\n") {
		if strings.Contains(line, "tlcgate:") {
			mm := outOfScopeRe.FindStringSubmatch(line)
			if mm == nil {
				return nil, fmt.Errorf("malformed tlcgate directive %q (want: \\* tlcgate: out-of-scope <witness> <reason>)", strings.TrimSpace(line))
			}
			if len(mm[2]) < 10 {
				return nil, fmt.Errorf("out-of-scope %s needs a reason, not %q", mm[1], mm[2])
			}
			c.outOfScope[mm[1]] = mm[2]
		}
	}
	text := stripComments(src)
	// Find keyword positions outside string literals.
	type pos struct {
		kw    string
		start int
	}
	var kws []pos
	inString := false
	for i := 0; i < len(text); i++ {
		ch := text[i]
		if inString {
			if ch == '"' {
				inString = false
			}
			continue
		}
		if ch == '"' {
			inString = true
			continue
		}
		if (ch >= 'A' && ch <= 'Z') && (i == 0 || !isIdentByte(text[i-1])) {
			w := identRe.FindString(text[i:])
			if cfgKeywords[w] {
				kws = append(kws, pos{w, i})
			}
			i += len(w) - 1
		}
	}
	if len(kws) == 0 {
		return nil, fmt.Errorf("no sections")
	}
	if strings.TrimSpace(text[:kws[0].start]) != "" {
		return nil, fmt.Errorf("text before the first section: %q", strings.TrimSpace(text[:kws[0].start]))
	}
	for k, p := range kws {
		end := len(text)
		if k+1 < len(kws) {
			end = kws[k+1].start
		}
		c.sections = append(c.sections, cfgSection{p.kw, text[p.start:end]})
	}
	return c, nil
}

func isIdentByte(b byte) bool {
	return b == '_' || (b >= '0' && b <= '9') || (b >= 'A' && b <= 'Z') || (b >= 'a' && b <= 'z')
}

// names returns the identifiers listed in the sections with the given
// keywords (e.g. INVARIANT and INVARIANTS).
func (c *tlcConfig) names(keywords ...string) []string {
	var out []string
	for _, s := range c.sections {
		for _, k := range keywords {
			if s.keyword == k {
				out = append(out, strings.Fields(s.text[len(k):])...)
			}
		}
	}
	return out
}

func (c *tlcConfig) invariants() []string { return c.names("INVARIANT", "INVARIANTS") }
func (c *tlcConfig) properties() []string { return c.names("PROPERTY", "PROPERTIES") }

// without returns the cfg text with the sections for the given keywords
// removed.
func (c *tlcConfig) without(keywords ...string) string {
	drop := map[string]bool{}
	for _, k := range keywords {
		drop[k] = true
	}
	var b strings.Builder
	for _, s := range c.sections {
		if drop[s.keyword] {
			continue
		}
		b.WriteString(strings.TrimRight(s.text, " \t\n"))
		b.WriteString("\n")
	}
	return b.String()
}
