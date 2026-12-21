// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Package difftest shows that a machine converted by pigeonconv behaves
// as pigeon's own generated Go machine does: from every state, with every
// value of its variables, on every event and every combination of guard
// facts, both must end in the same state with the same variables, having
// asked for the same actions and commands. The sends are compared with
// pigeon's transition table, since pigeon's generated machine does not
// send.
package difftest

import (
	"fmt"
	"reflect"
	"strconv"
	"strings"
	"testing"

	"github.com/marcelocantos/pigeon/protocol"
)

// Actor is one actor of a pigeon protocol and its converted machine.
type Actor struct {
	Proto *protocol.Protocol
	Name  string // pigeon's actor name
	// Old makes pigeon's generated machine (protocol.NewXMachine).
	Old func() any
	// StepOf is the converted machine's generated step function.
	StepOf any
	// Guards are the guards the converted machine now computes itself,
	// as an executor would have written them by hand for pigeon's.
	Guards map[string]func(vars map[string]int) bool
	// LeftToAction are the updates pigeon's generated Go leaves to an
	// action callback ("set by action"), as that callback would compute
	// them. The converted machine generates them.
	LeftToAction map[string]func(vars map[string]int) int
	// MaxInt bounds the integer variables tried.
	MaxInt int
}

func camel(s string) string {
	var b strings.Builder
	for _, part := range strings.Split(s, "_") {
		if part != "" {
			b.WriteString(strings.ToUpper(part[:1]) + part[1:])
		}
	}
	return b.String()
}

// enum maps the names of a generated enum type to its values.
func enum(t reflect.Type) (names []string, byName map[string]reflect.Value) {
	byName = map[string]reflect.Value{}
	for i := 0; i < 256; i++ {
		v := reflect.New(t).Elem()
		v.SetUint(uint64(i))
		name := v.MethodByName("String").Call(nil)[0].String()
		if name == "?" {
			break
		}
		names = append(names, name)
		byName[name] = v
	}
	return
}

func simpleUpdate(varName, expr string) bool {
	expr = strings.TrimSpace(expr)
	if expr == "TRUE" || expr == "FALSE" || strings.HasPrefix(expr, "\"") {
		return true
	}
	if _, err := strconv.Atoi(expr); err == nil {
		return true
	}
	for _, op := range []string{" + ", " - "} {
		if rest, ok := strings.CutPrefix(expr, varName+op); ok {
			if _, err := strconv.Atoi(strings.TrimSpace(rest)); err == nil {
				return true
			}
		}
	}
	return false
}

func eventName(t protocol.Transition) string {
	if t.On.Kind == protocol.TriggerRecv {
		return "recv_" + string(t.On.Msg)
	}
	return t.On.Desc
}

// Run compares the two machines everywhere and returns how many steps it
// compared and how many of them made an update pigeon leaves to an action.
func Run(t *testing.T, a Actor) (steps, leftToAction int) {
	t.Helper()
	var actor protocol.Actor
	for _, x := range a.Proto.Actors {
		if x.Name == a.Name {
			actor = x
		}
	}
	table := actor.FlattenedTransitions()
	step := reflect.ValueOf(a.StepOf)
	stateT, varsT, eventT, inputT, fxT := step.Type().In(0), step.Type().In(1), step.Type().In(2), step.Type().In(3), step.Type().In(4)
	stateNames, stateByName := enum(stateT)
	eventNames, eventByName := enum(eventT)

	// The values each variable takes: integers up to MaxInt, and for a
	// symbol the values pigeon's table gives it.
	type variable struct {
		name   string
		isInt  bool
		values []string
	}
	initial := map[string]string{}
	for _, v := range a.Proto.Vars {
		initial[v.Name] = strings.Trim(v.Initial, "\"")
	}
	var vars []variable
	for i := 0; i < varsT.NumField(); i++ {
		field := varsT.Field(i)
		var name string
		for _, v := range a.Proto.Vars {
			if camel(v.Name) == field.Name {
				name = v.Name
			}
		}
		if name == "" {
			t.Fatalf("%s: variable %s is not one of pigeon's", a.Name, field.Name)
		}
		v := variable{name: name, isInt: field.Type.Kind() == reflect.Int32}
		if v.isInt {
			for n := 0; n <= a.MaxInt; n++ {
				v.values = append(v.values, strconv.Itoa(n))
			}
		} else {
			seen := map[string]bool{initial[name]: true}
			v.values = []string{initial[name]}
			for _, tr := range table {
				for _, u := range tr.Updates {
					lit := strings.Trim(u.Expr, "\"")
					if u.Var == name && strings.HasPrefix(u.Expr, "\"") && !seen[lit] {
						seen[lit] = true
						v.values = append(v.values, lit)
					}
				}
			}
		}
		vars = append(vars, v)
	}
	kept := map[string]bool{}
	for _, v := range vars {
		kept[v.name] = true
	}
	var facts []string
	for i := 0; i < inputT.NumField(); i++ {
		for _, g := range a.Proto.Guards {
			if camel(string(g.ID)) == inputT.Field(i).Name {
				facts = append(facts, string(g.ID))
			}
		}
	}
	if len(facts) != inputT.NumField() {
		t.Fatalf("%s: the converted machine reads facts that are not pigeon's guards", a.Name)
	}

	choice := make([]int, len(vars))
	for {
		values := map[string]string{}
		ints := map[string]int{}
		for i, v := range vars {
			values[v.name] = v.values[choice[i]]
			if v.isInt {
				ints[v.name] = choice[i]
			}
		}
		for _, state := range stateNames {
			for _, event := range eventNames {
				for bits := 0; bits < 1<<len(facts); bits++ {
					fact := map[string]bool{}
					for i, f := range facts {
						fact[f] = bits&(1<<i) != 0
					}
					guard := func(id protocol.GuardID) bool {
						if id == "" {
							return true
						}
						if v, ok := fact[string(id)]; ok {
							return v
						}
						fn, ok := a.Guards[string(id)]
						if !ok {
							t.Fatalf("%s: no hand-written guard %s given to the test", a.Name, id)
						}
						return fn(ints)
					}

					// pigeon's machine.
					old := reflect.ValueOf(a.Old()).Elem()
					old.FieldByName("State").SetString(state)
					for _, v := range vars {
						f := old.FieldByName(camel(v.name))
						if v.isInt {
							f.SetInt(int64(ints[v.name]))
						} else {
							f.SetString(values[v.name])
						}
					}
					guards := old.FieldByName("Guards")
					for _, g := range a.Proto.Guards {
						id := g.ID
						guards.SetMapIndex(reflect.ValueOf(id), reflect.ValueOf(func() bool { return guard(id) }))
					}
					var asked []string
					actions := old.FieldByName("Actions")
					for _, tr := range table {
						if id := tr.Do; id != "" {
							actions.SetMapIndex(reflect.ValueOf(id), reflect.ValueOf(func() error {
								asked = append(asked, string(id))
								return nil
							}))
						}
					}
					out := old.Addr().MethodByName("HandleEvent").Call([]reflect.Value{reflect.ValueOf(protocol.EventID(event))})
					if !out[1].IsNil() {
						t.Fatalf("%s: pigeon's machine failed: %v", a.Name, out[1].Interface())
					}
					for i := 0; i < out[0].Len(); i++ {
						asked = append(asked, out[0].Index(i).String())
					}
					// The transition pigeon's table takes, for its sends and for
					// the updates its generated Go leaves to an action.
					var sends []string
					for _, tr := range table {
						if string(tr.From) == state && eventName(tr) == event && guard(tr.Guard) {
							for _, s := range tr.Sends {
								sends = append(sends, string(s.Msg))
							}
							for _, u := range tr.Updates {
								if !kept[u.Var] {
									// A variable the conversion leaves with the executor.
									continue
								}
								if !simpleUpdate(u.Var, u.Expr) {
									fn, ok := a.LeftToAction[u.Var]
									if !ok {
										t.Fatalf("%s: pigeon leaves the update of %s (%s) to an action, and the test was given none", a.Name, u.Var, u.Expr)
									}
									old.FieldByName(camel(u.Var)).SetInt(int64(fn(ints)))
									leftToAction++
								}
							}
							break
						}
					}

					// The converted machine.
					v := reflect.New(varsT).Elem()
					for _, x := range vars {
						f := v.FieldByName(camel(x.name))
						if x.isInt {
							f.SetInt(int64(ints[x.name]))
						} else {
							_, syms := enum(f.Type())
							sym, ok := syms[values[x.name]]
							if !ok {
								sym = syms["is_"+values[x.name]]
							}
							f.Set(sym)
						}
					}
					in := reflect.New(inputT).Elem()
					for _, f := range facts {
						in.FieldByName(camel(f)).SetBool(fact[f])
					}
					got := step.Call([]reflect.Value{stateByName[state], v, eventByName[event], in, reflect.Zero(fxT)})[0]

					where := fmt.Sprintf("%s in %s with %v on %s, facts %v", a.Name, state, values, event, fact)
					if next := got.FieldByName("Next").MethodByName("String").Call(nil)[0].String(); next != old.FieldByName("State").String() {
						t.Fatalf("%s: pigeon goes to %s, the converted machine to %s", where, old.FieldByName("State").String(), next)
					}
					for _, x := range vars {
						f := got.FieldByName("Vars").FieldByName(camel(x.name))
						want := old.FieldByName(camel(x.name))
						if x.isInt {
							if f.Int() != want.Int() {
								t.Fatalf("%s: %s is %d in pigeon's machine and %d in the converted one", where, x.name, want.Int(), f.Int())
							}
						} else if name := strings.TrimPrefix(f.MethodByName("String").Call(nil)[0].String(), "is_"); name != want.String() {
							t.Fatalf("%s: %s is %q in pigeon's machine and %q in the converted one", where, x.name, want.String(), name)
						}
					}
					var cmds, sent []string
					for i := 0; i < got.FieldByName("Cmds").Len(); i++ {
						cmds = append(cmds, got.FieldByName("Cmds").Index(i).FieldByName("Kind").MethodByName("String").Call(nil)[0].String())
					}
					if f := got.FieldByName("Sends"); f.IsValid() {
						for i := 0; i < f.Len(); i++ {
							sent = append(sent, f.Index(i).FieldByName("Type").MethodByName("String").Call(nil)[0].String())
						}
					}
					if fmt.Sprint(cmds) != fmt.Sprint(asked) {
						t.Fatalf("%s: pigeon asks for %v, the converted machine for %v", where, asked, cmds)
					}
					if fmt.Sprint(sent) != fmt.Sprint(sends) {
						t.Fatalf("%s: pigeon's table sends %v, the converted machine %v", where, sends, sent)
					}
					steps++
				}
			}
		}
		// Next combination of variable values.
		i := 0
		for ; i < len(vars); i++ {
			choice[i]++
			if choice[i] < len(vars[i].values) {
				break
			}
			choice[i] = 0
		}
		if i == len(vars) {
			break
		}
	}
	return steps, leftToAction
}
