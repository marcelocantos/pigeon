// Code generated from pairingceremony.yaml by machgen. DO NOT EDIT.

// conform checks the codec against the wire examples, then writes random
// steps of every machine as the TLA+ module StepRecords.
//
//	conform <StepRecords.tla> <seed> <steps per machine>
package main

import (
	"fmt"
	"os"
	"strconv"

	gen "github.com/marcelocantos/pigeon/machgen/examples/pairingceremony/gen/go/pairingceremony"
)

func main() {
	if len(os.Args) != 4 {
		fmt.Fprintln(os.Stderr, "usage: conform <StepRecords.tla> <seed> <steps>")
		os.Exit(2)
	}
	if bad := gen.CheckWireExamples(); len(bad) > 0 {
		for _, line := range bad {
			fmt.Fprintln(os.Stderr, "wire:", line)
		}
		os.Exit(1)
	}
	seed, _ := strconv.ParseUint(os.Args[2], 10, 64)
	steps, _ := strconv.Atoi(os.Args[3])
	out, err := os.Create(os.Args[1])
	if err == nil {
		err = gen.WriteStepRecords(out, seed, steps)
	}
	if err == nil {
		err = out.Close()
	}
	if err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
}
