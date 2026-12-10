// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Command cgostamp writes the C-source stamp header into every cgo
// package that compiles the C core from outside its own directory, so
// Go's build cache cannot serve a stale core (see internal/cgostamp).
// `make amalgamate` runs it from the repository root after dist/ is
// rebuilt. With -check it writes nothing and fails if a stamp is stale.
package main

import (
	"flag"
	"fmt"
	"os"

	"github.com/marcelocantos/pigeon/internal/cgostamp"
)

func main() {
	check := flag.Bool("check", false, "write nothing; exit 1 if a stamp is missing or stale")
	root := flag.String("root", ".", "repository root")
	flag.Parse()

	if *check {
		stale, err := cgostamp.Stale(*root)
		if err != nil {
			fmt.Fprintln(os.Stderr, err)
			os.Exit(2)
		}
		for _, f := range stale {
			fmt.Fprintf(os.Stderr, "cgostamp: %s is missing or stale; run `make amalgamate`\n", f)
		}
		if len(stale) > 0 {
			os.Exit(1)
		}
		return
	}

	changed, err := cgostamp.Write(*root)
	if err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(2)
	}
	for _, f := range changed {
		fmt.Println("wrote", f)
	}
}
