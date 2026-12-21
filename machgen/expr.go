// Copyright 2026 The sqlpipe Authors
// SPDX-License-Identifier: Apache-2.0

package machgen

import (
	"fmt"
	"strings"
	"unicode"
)

// Guards and updates are written once, in a small expression form, and
// printed as C++ for the shipped code and as TLA+ for the model. That is
// what keeps the two from disagreeing about when a transition fires.
//
//	expr    := or ('?' expr ':' expr)?
//	or      := and ('||' and)*
//	and     := cmp ('&&' cmp)*
//	cmp     := sum (('==' | '!=' | '<' | '<=' | '>' | '>=') sum)?
//	sum     := unary (('+' | '-') unary)*
//	unary   := '!' unary | primary
//	primary := number | 'true' | 'false' | name | name '(' ')'
//	         | 'msg' '.' name | 'next' '.' name | '(' expr ')'
//
// `next.<name>` is the machine after a step, and is only meaningful in a
// step property.

type Expr interface{}

type (
	Num     struct{ Text string }
	Bool    struct{ Value bool }
	Name    struct{ Ident string }
	Call    struct{ Ident string }
	MsgRef  struct{ Field string }
	NextRef struct{ Field string }
	// Qual is `Role.name` in a system expression: a role's state or one
	// of its variables.
	Qual   struct{ Role, Field string }
	Not    struct{ X Expr }
	Binary struct {
		Op   string
		L, R Expr
	}
	Ternary struct{ Cond, Then, Else Expr }
)

type exprParser struct {
	toks  []string
	pos   int
	depth int
}

// maxExprDepth bounds how deeply an expression nests, so that a runaway
// description is refused instead of exhausting the stack.
const maxExprDepth = 200

func tokenizeExpr(src string) ([]string, error) {
	var toks []string
	for i := 0; i < len(src); {
		c := rune(src[i])
		switch {
		case unicode.IsSpace(c):
			i++
		case unicode.IsDigit(c):
			j := i
			for j < len(src) && unicode.IsDigit(rune(src[j])) {
				j++
			}
			toks = append(toks, src[i:j])
			i = j
		case unicode.IsLetter(c) || c == '_':
			j := i
			for j < len(src) && (unicode.IsLetter(rune(src[j])) || unicode.IsDigit(rune(src[j])) || src[j] == '_') {
				j++
			}
			toks = append(toks, src[i:j])
			i = j
		default:
			two := ""
			if i+1 < len(src) {
				two = src[i : i+2]
			}
			switch two {
			case "==", "!=", "<=", ">=", "&&", "||":
				toks = append(toks, two)
				i += 2
				continue
			}
			if strings.ContainsRune("<>!+-?:().", c) {
				toks = append(toks, string(c))
				i++
				continue
			}
			return nil, fmt.Errorf("unexpected %q in %q", string(c), src)
		}
	}
	return toks, nil
}

func parseExpr(src string) (Expr, error) {
	toks, err := tokenizeExpr(src)
	if err != nil {
		return nil, err
	}
	p := &exprParser{toks: toks}
	e, err := p.expr()
	if err != nil {
		return nil, fmt.Errorf("%w in %q", err, src)
	}
	if p.pos != len(p.toks) {
		return nil, fmt.Errorf("unexpected %q in %q", p.toks[p.pos], src)
	}
	return e, nil
}

func (p *exprParser) peek() string {
	if p.pos < len(p.toks) {
		return p.toks[p.pos]
	}
	return ""
}

func (p *exprParser) accept(tok string) bool {
	if p.peek() == tok {
		p.pos++
		return true
	}
	return false
}

func (p *exprParser) expr() (Expr, error) {
	if p.depth++; p.depth > maxExprDepth {
		return nil, fmt.Errorf("expression nests deeper than %d levels", maxExprDepth)
	}
	defer func() { p.depth-- }()
	cond, err := p.binary(0)
	if err != nil {
		return nil, err
	}
	if !p.accept("?") {
		return cond, nil
	}
	then, err := p.expr()
	if err != nil {
		return nil, err
	}
	if !p.accept(":") {
		return nil, fmt.Errorf("expected ':'")
	}
	els, err := p.expr()
	if err != nil {
		return nil, err
	}
	return Ternary{cond, then, els}, nil
}

// Binary operators by precedence, loosest first. Comparison does not chain.
var binaryLevels = [][]string{
	{"||"},
	{"&&"},
	{"==", "!=", "<", "<=", ">", ">="},
	{"+", "-"},
}

func (p *exprParser) binary(level int) (Expr, error) {
	if level == len(binaryLevels) {
		return p.unary()
	}
	left, err := p.binary(level + 1)
	if err != nil {
		return nil, err
	}
	for {
		op := ""
		for _, candidate := range binaryLevels[level] {
			if p.peek() == candidate {
				op = candidate
			}
		}
		if op == "" {
			return left, nil
		}
		p.pos++
		right, err := p.binary(level + 1)
		if err != nil {
			return nil, err
		}
		left = Binary{op, left, right}
		if level == 2 {
			return left, nil
		}
	}
}

func (p *exprParser) unary() (Expr, error) {
	if p.accept("!") {
		if p.depth++; p.depth > maxExprDepth {
			return nil, fmt.Errorf("expression nests deeper than %d levels", maxExprDepth)
		}
		defer func() { p.depth-- }()
		x, err := p.unary()
		if err != nil {
			return nil, err
		}
		return Not{x}, nil
	}
	return p.primary()
}

func (p *exprParser) primary() (Expr, error) {
	tok := p.peek()
	if tok == "" {
		return nil, fmt.Errorf("unexpected end")
	}
	p.pos++
	switch {
	case tok == "(":
		e, err := p.expr()
		if err != nil {
			return nil, err
		}
		if !p.accept(")") {
			return nil, fmt.Errorf("expected ')'")
		}
		return e, nil
	case tok == "true" || tok == "false":
		return Bool{tok == "true"}, nil
	case unicode.IsDigit(rune(tok[0])):
		return Num{tok}, nil
	case tok == "msg":
		if !p.accept(".") {
			return nil, fmt.Errorf("expected '.' after msg")
		}
		field := p.peek()
		if !identifier.MatchString(field) {
			return nil, fmt.Errorf("expected field name after '.'")
		}
		p.pos++
		return MsgRef{field}, nil
	case tok == "next":
		if !p.accept(".") {
			return nil, fmt.Errorf("expected '.' after next")
		}
		field := p.peek()
		if !identifier.MatchString(field) {
			return nil, fmt.Errorf("expected field name after '.'")
		}
		p.pos++
		return NextRef{field}, nil
	case unicode.IsLetter(rune(tok[0])) || tok[0] == '_':
		if p.accept("(") {
			if !p.accept(")") {
				return nil, fmt.Errorf("%s() takes no arguments", tok)
			}
			return Call{tok}, nil
		}
		if p.accept(".") {
			field := p.peek()
			if !identifier.MatchString(field) {
				return nil, fmt.Errorf("expected field name after '.'")
			}
			p.pos++
			return Qual{tok, field}, nil
		}
		return Name{tok}, nil
	}
	return nil, fmt.Errorf("unexpected %q", tok)
}

// Scope is what an expression's names mean in one target language.
type Scope interface {
	Name(ident string) (string, error) // var, `state`, state name, constant
	Call(ident string) (string, error) // operator (inlined) or extern
	Msg(field string) (string, error)
	Not(x string) string
	Binary(op, l, r string) string
	Ternary(x Ternary, c, t, e string) string
	Bool(v bool) string
}

func printExpr(e Expr, s Scope) (string, error) {
	switch e := e.(type) {
	case Num:
		return e.Text, nil
	case Bool:
		return s.Bool(e.Value), nil
	case Name:
		return s.Name(e.Ident)
	case Call:
		return s.Call(e.Ident)
	case MsgRef:
		return s.Msg(e.Field)
	case Qual:
		sys, ok := s.(interface {
			Qual(string, string) (string, error)
		})
		if !ok {
			return "", fmt.Errorf("%s.%s is only meaningful in a system expression", e.Role, e.Field)
		}
		return sys.Qual(e.Role, e.Field)
	case NextRef:
		after, ok := s.(interface{ Next(string) (string, error) })
		if !ok {
			return "", fmt.Errorf("next.%s is only meaningful in a step property", e.Field)
		}
		return after.Next(e.Field)
	case Not:
		x, err := printExpr(e.X, s)
		if err != nil {
			return "", err
		}
		return s.Not(x), nil
	case Binary:
		l, err := printExpr(e.L, s)
		if err != nil {
			return "", err
		}
		r, err := printExpr(e.R, s)
		if err != nil {
			return "", err
		}
		if scope, ok := s.(interface {
			orderedOperands(Binary, string, string) (string, bool)
		}); ok {
			if text, ordered := scope.orderedOperands(e, l, r); ordered {
				return text, nil
			}
		}
		if e.Op == "+" || e.Op == "-" {
			if a, ok := s.(interface {
				arithmeticExpr(Binary, string, string) string
			}); ok {
				return a.arithmeticExpr(e, l, r), nil
			}
		}
		return s.Binary(e.Op, l, r), nil
	case Ternary:
		c, err := printExpr(e.Cond, s)
		if err != nil {
			return "", err
		}
		t, err := printExpr(e.Then, s)
		if err != nil {
			return "", err
		}
		el, err := printExpr(e.Else, s)
		if err != nil {
			return "", err
		}
		return s.Ternary(e, c, t, el), nil
	}
	return "", fmt.Errorf("unknown expression node %T", e)
}
