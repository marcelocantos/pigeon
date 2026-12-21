// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// machgen generates a protocol's code, model, tests and documentation
// from one description. See machgen/README.md.
//
//	machgen [--root <sqlpipe>] [--check]          sqlpipe's machines/*.yaml, as tools/machgen did
//	machgen gen --spec f.yaml --out dir [--go-import path] [--check] [--fault name]
//	machgen models --spec f.yaml [--jar tla2tools.jar]        TLC on every model it generates
//	machgen mutants --spec f.yaml [--jar tla2tools.jar] [--jobs n]
//	machgen convert-pigeon --in protocol/x.yaml --out x.yaml
package main

import (
	"flag"
	"fmt"
	"os"
	"strings"

	"github.com/marcelocantos/pigeon/machgen"
	"github.com/marcelocantos/pigeon/machgen/pigeonconv"
	"github.com/marcelocantos/pigeon/protocol"
)

func main() {
	if err := run(os.Args[1:]); err != nil {
		fmt.Fprintln(os.Stderr, "machgen:", err)
		os.Exit(1)
	}
}

func run(args []string) error {
	if len(args) > 0 && args[0] == "gen" {
		fs := flag.NewFlagSet("gen", flag.ExitOnError)
		spec := fs.String("spec", "", "description file")
		out := fs.String("out", "", "output directory")
		goImport := fs.String("go-import", "", "import path of the generated Go package")
		check := fs.Bool("check", false, "write nothing; fail if any output is out of date")
		fault := fs.String("fault", "", "seed a named fault in a generator (for testing the tests)")
		fs.Parse(args[1:])
		if fs.NArg() > 0 {
			return fmt.Errorf("gen takes no positional arguments (got %q): use --spec for the description", fs.Arg(0))
		}
		if *spec == "" {
			return fmt.Errorf("gen requires --spec description.yaml")
		}
		if *out == "" {
			return fmt.Errorf("gen requires --out directory")
		}
		p, err := machgen.LoadProtocol(*spec)
		if err != nil {
			return err
		}
		files, err := machgen.Generate(p, machgen.Options{GoImport: *goImport, Fault: *fault})
		if err != nil {
			return err
		}
		return machgen.WriteOrCheck(*out, files, *check)
	}
	if len(args) > 0 && args[0] == "convert-pigeon" {
		fs := flag.NewFlagSet("convert-pigeon", flag.ExitOnError)
		in := fs.String("in", "", "a protocol written for pigeon's protogen")
		out := fs.String("out", "", "the machgen description to write (its notes go beside it)")
		fs.Parse(args[1:])
		if !strings.HasSuffix(*out, ".yaml") {
			return fmt.Errorf("specify --out file.yaml")
		}
		p, err := protocol.LoadYAML(*in)
		if err != nil {
			return err
		}
		res, err := pigeonconv.Convert(p)
		if err != nil {
			return err
		}
		notes := ""
		for _, n := range res.Notes {
			notes += "- " + n + "\n"
		}
		if err := os.WriteFile(*out, []byte(res.YAML), 0o644); err != nil {
			return err
		}
		return os.WriteFile((*out)[:len(*out)-len(".yaml")]+".notes.md", []byte("# Notes of the conversion from pigeon's "+*in+"\n\n"+notes), 0o644)
	}
	if len(args) > 0 && args[0] == "models" {
		fs := flag.NewFlagSet("models", flag.ExitOnError)
		spec := fs.String("spec", "", "description file")
		jar := fs.String("jar", os.Getenv("TLA2TOOLS"), "tla2tools.jar")
		fs.Parse(args[1:])
		return machgen.RunModels(*spec, *jar, os.Stdout)
	}
	if len(args) > 0 && args[0] == "mutants" {
		fs := flag.NewFlagSet("mutants", flag.ExitOnError)
		spec := fs.String("spec", "", "description file")
		jar := fs.String("jar", os.Getenv("TLA2TOOLS"), "tla2tools.jar")
		jobs := fs.Int("jobs", 4, "TLC runs at once")
		fs.Parse(args[1:])
		return machgen.RunMutants(*spec, *jar, *jobs, os.Stdout)
	}
	check := false
	for len(args) > 0 {
		switch {
		case args[0] == "--check":
			check = true
		case args[0] == "--root" && len(args) > 1:
			if err := os.Chdir(args[1]); err != nil {
				return err
			}
			args = args[1:]
		default:
			return fmt.Errorf("usage: machgen [--root <repo>] [--check] | gen ... | mutants ...")
		}
		args = args[1:]
	}
	return machgen.RunSqlpipe(check)
}
