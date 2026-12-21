// Copyright 2026 The sqlpipe Authors
// SPDX-License-Identifier: Apache-2.0

package machgen

import (
	"encoding/hex"
	"fmt"
	"slices"
	"strings"
)

// The wire format a description states: one byte for the message's tag,
// one for the version it is written at (when the protocol has versions),
// then each field in order, fixed width, little-endian. A field marked
// `since: N` is absent below version N. Nothing may follow the last field.
//
// machgen prints an encoder and a decoder in each language, and, with an
// encoder of its own (below), an example of every message at every
// version. The printed codecs are tested against the examples, so three
// implementations must agree, and the examples are what a later release
// is tested against to show it still reads the old versions.

// wireExample is one message at one version, with the bytes it must be.
type wireExample struct {
	Msg    string
	Proto  int // 0 when the protocol has no versions
	Fields []string
	Values map[string]int64 // every field of the flat record; absent ones 0
	Hex    string
}

func sampleValue(kind string, i int) int64 {
	switch kind {
	case "bool":
		return 1
	case "u8":
		return int64(0xA0 + i)
	case "u16":
		return int64(0x0102 + i)
	case "u32":
		return int64(0x01020304 + i)
	case "u64":
		return int64(0x0102030405060708 + int64(i))
	}
	return -int64(2 + i) // i64
}

func putLE(out []byte, value int64, width int) []byte {
	for i := 0; i < width; i++ {
		out = append(out, byte(uint64(value)>>(8*i)))
	}
	return out
}

func wireExamples(p *Protocol) ([]wireExample, error) {
	if !p.hasWire() {
		return nil, nil
	}
	versions := []int{0}
	if p.Versions != nil {
		versions = nil
		for v := p.Versions.Base; v <= p.Versions.Current; v++ {
			versions = append(versions, v)
		}
	}
	var out []wireExample
	for _, name := range p.Messages.Keys {
		msg := p.Messages.Values[name]
		for _, v := range versions {
			if v < msg.Since {
				continue
			}
			ex := wireExample{Msg: name, Proto: v, Fields: p.msgFields(), Values: map[string]int64{}}
			bytes := []byte{byte(msg.Tag)}
			if p.Versions != nil {
				bytes = append(bytes, byte(v))
				ex.Values["proto"] = int64(v)
			}
			for i, f := range msg.Fields.Keys {
				field := msg.Fields.Values[f]
				if v < field.Since {
					continue
				}
				value := sampleValue(field.Wire, i)
				ex.Values[f] = value
				bytes = putLE(bytes, value, wireKinds[field.Wire])
			}
			ex.Hex = hex.EncodeToString(bytes)
			out = append(out, ex)
		}
	}
	return out, nil
}

func examplesJSON(examples []wireExample) string {
	var b strings.Builder
	b.WriteString("[\n")
	for i, ex := range examples {
		var fields []string
		for _, f := range ex.Fields {
			fields = append(fields, fmt.Sprintf("%q: %d", f, ex.Values[f]))
		}
		sep := ","
		if i == len(examples)-1 {
			sep = ""
		}
		fmt.Fprintf(&b, "  {\"message\": %q, \"version\": %d, \"hex\": %q, \"fields\": {%s}}%s\n",
			ex.Msg, ex.Proto, ex.Hex, strings.Join(fields, ", "), sep)
	}
	b.WriteString("]\n")
	return b.String()
}

// randomDomain is the values a random step draws for a value of a
// definition type, as numbers: the same small sets the any-environment
// model tries (anyDomain), so that every comparison a definition makes
// is drawn on both sides. Symbols are drawn by index.
func (m *Machine) randomDomain(typ string, nonzero bool) []int64 {
	switch typ {
	case "bool":
		return []int64{0, 1}
	case "sym":
		var out []int64
		for i := range m.symbols() {
			out = append(out, int64(i))
		}
		return out
	case "u8":
		if m.proto != nil && m.proto.Versions != nil && len(m.domains[typ]) == 0 {
			v := m.proto.Versions
			var out []int64
			for i := v.Base; i <= v.Current; i++ {
				out = append(out, int64(i))
			}
			return out
		}
	}
	out := []int64{0, 1, 2}
	if typ == "seq" {
		out = append(out, -1)
	}
	if typ == "u32" || typ == "int" || typ == "u8" && m.proto != nil && m.proto.Versions != nil {
		for _, k := range m.Constants.Keys {
			if typ != "u8" && m.proto != nil && m.proto.Versions != nil && (k == "base_version" || k == "current_version") {
				continue
			}
			var n int64
			fmt.Sscan(m.Constants.Values[k].Value(), &n)
			out = append(out, n, n+1)
		}
	}
	for _, n := range m.domains[typ] {
		out = append(out, n)
		if n > 0 {
			out = append(out, n-1)
		}
		if n < 2147483647 {
			out = append(out, n+1)
		}
	}
	slices.Sort(out)
	return slices.DeleteFunc(slices.Compact(out), func(n int64) bool { return n == 0 && nonzero || n > int64(1<<widths[typ]-1) && typ != "round" })
}

func (m *Machine) bound(typ string) int {
	limit := 3
	for _, n := range m.randomDomain(typ, false) {
		limit = max(limit, int(n))
	}
	return limit
}
