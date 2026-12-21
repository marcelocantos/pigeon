// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package machgen

import (
	"bytes"
	"fmt"
	"io"
	"reflect"
	"strings"

	"gopkg.in/yaml.v3"
)

// KnownFields does not survive Node.Decode inside a custom unmarshaler.
// Walk the same schema before decoding, including ordered maps and the
// scalar/list shorthand forms. Keep the tree for semantic diagnostics.
func schema(n *yaml.Node, t reflect.Type, where string) error {
	fail := func(msg string) error { return fmt.Errorf("line %d: %s: %s", n.Line, where, msg) }
	if n.Tag == "!!null" || n.Kind == yaml.AliasNode {
		return fail("supply a value, not null or an alias")
	}
	if n.Kind == yaml.ScalarNode && n.Tag == "!!binary" {
		return fail("use text, not binary data")
	}
	if t.Kind() == reflect.Pointer {
		t = t.Elem()
	}
	switch t.Name() {
	case "Send", "Emit":
		if n.Kind == yaml.ScalarNode {
			return nil
		}
		t = reflect.TypeFor[map[string]map[string]string]()
	case "From":
		if n.Kind == yaml.ScalarNode {
			return nil
		}
		t = reflect.TypeFor[[]string]()
	case "Branches":
		if n.Kind == yaml.MappingNode {
			t = reflect.TypeFor[Branch]()
		}
	case "Arguments":
		if n.Kind == yaml.SequenceNode {
			t = reflect.TypeFor[[]string]()
		} else {
			t = reflect.TypeFor[map[string]string]()
		}
	}
	if strings.HasPrefix(t.Name(), "Ordered[") {
		f, _ := t.FieldByName("Values")
		t = f.Type
	}
	switch t.Kind() {
	case reflect.Slice:
		if n.Kind != yaml.SequenceNode {
			return fail("use a list")
		}
		for i, v := range n.Content {
			if err := schema(v, t.Elem(), fmt.Sprintf("%s[%d]", where, i)); err != nil {
				return err
			}
		}
	case reflect.Map, reflect.Struct:
		if n.Kind != yaml.MappingNode {
			return fail("use a mapping")
		}
		fields := map[string]reflect.Type{}
		if t.Kind() == reflect.Struct {
			for _, f := range reflect.VisibleFields(t) {
				key, _, _ := strings.Cut(f.Tag.Get("yaml"), ",")
				if key != "" && key != "-" {
					fields[key] = f.Type
				}
			}
		}
		seen := map[string]bool{}
		for i := 0; i < len(n.Content); i += 2 {
			k, v := n.Content[i], n.Content[i+1]
			if k.Kind != yaml.ScalarNode || k.Value == "" || seen[k.Value] {
				return fmt.Errorf("line %d: %s: use a unique non-empty key (%q)", k.Line, where, k.Value)
			}
			seen[k.Value] = true
			typ := fields[k.Value]
			if t.Kind() == reflect.Map {
				typ = t.Elem()
			}
			if typ == nil {
				return fmt.Errorf("line %d: %s: unknown key %q, remove or correct it", k.Line, where, k.Value)
			}
			if t.Kind() == reflect.Struct && k.Value == "guard" && strings.TrimSpace(v.Value) == "" && v.Kind == yaml.ScalarNode {
				return fmt.Errorf("line %d: %s: supply a guard expression or remove the guard", v.Line, where)
			}
			if k.Value == "desc" && t.Kind() == reflect.Struct {
				v.Value = strings.ReplaceAll(strings.Join(strings.Fields(v.Value), " "), "\\", "/")
			}
			if err := schema(v, typ, where+"."+k.Value); err != nil {
				return err
			}
		}
	default:
		if n.Kind != yaml.ScalarNode {
			return fail("use a scalar value")
		}
		if t.Kind() == reflect.Bool && n.Tag != "!!bool" {
			return fail("use true or false")
		}
		if t.Kind() == reflect.Int {
			var value int
			if n.Tag != "!!int" || n.Decode(&value) != nil {
				return fail("use an integer")
			}
		}
	}
	return nil
}

func child(n *yaml.Node, key string) *yaml.Node {
	if n != nil && n.Kind == yaml.MappingNode {
		for i := 0; i < len(n.Content); i += 2 {
			if n.Content[i].Value == key {
				return n.Content[i+1]
			}
		}
	}
	return nil
}

func located(n *yaml.Node, err error) error {
	message := err.Error()
	for _, entry := range []struct{ prefix, group string }{{"machine ", "machines"}, {"message ", "messages"}, {"transition ", "transitions"}, {"operator ", "operators"}, {"var ", "vars"}, {"input ", "input"}, {"effect ", "effects"}, {"environment ", "environment"}, {"property ", "properties"}} {
		_, rest, ok := strings.Cut(message, entry.prefix)
		if !ok {
			continue
		}
		key, _, _ := strings.Cut(rest, ":")
		key, _, _ = strings.Cut(key, " ")
		group := child(n, entry.group)
		if group == nil {
			group = child(child(n, "system"), entry.group)
		}
		if group == nil {
			continue
		}
		if v := child(group, key); v != nil {
			n = v
		} else if group.Kind == yaml.SequenceNode {
			for _, v := range group.Content {
				if name := child(v, "name"); name != nil && name.Value == key {
					n = v
					break
				}
			}
		}
	}
	for _, key := range []string{"versions", "machines", "guard", "sends", "updates", "initial", "outcomes", "fields", "expr", "symbols", "timers", "name"} {
		if v := child(n, key); v != nil && strings.Contains(message, key) {
			n = v
			break
		}
	}
	return fmt.Errorf("line %d: %w", n.Line, err)
}

func ParseProtocol(path string, data []byte) (p *Protocol, err error) {
	defer func() {
		if err != nil {
			err = fmt.Errorf("%s: %s", path, strings.Split(strings.TrimPrefix(err.Error(), "yaml: unmarshal errors:\n  "), "\n")[0])
		}
	}()
	d := yaml.NewDecoder(bytes.NewReader(data))
	var doc, extra yaml.Node
	if err = d.Decode(&doc); err != nil {
		if strings.HasPrefix(err.Error(), "yaml: line ") {
			return nil, fmt.Errorf("%s", strings.TrimPrefix(err.Error(), "yaml: "))
		}
		return nil, fmt.Errorf("line 1: supply one YAML description (%w)", err)
	}
	if err = d.Decode(&extra); err != io.EOF {
		return nil, fmt.Errorf("line %d: use one YAML document", max(1, extra.Line))
	}
	root := doc.Content[0]
	if child(root, "machines") == nil {
		var m Machine
		if err = schema(root, reflect.TypeFor[Machine](), "machine"); err != nil {
			return nil, err
		}
		if err = root.Decode(&m); err != nil {
			return nil, err
		}
		p = &Protocol{Name: m.Name, Path: path, Alone: true}
		p.Machines.Set(m.Name, &m)
	} else {
		if err = schema(root, reflect.TypeFor[Protocol](), "protocol"); err != nil {
			return nil, err
		}
		p = &Protocol{Path: path}
		if err = root.Decode(p); err != nil {
			return nil, err
		}
	}
	if err = p.finish(); err != nil {
		return nil, located(root, err)
	}
	return p, nil
}
