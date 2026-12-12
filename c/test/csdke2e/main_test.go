// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build csdke2e

package csdke2e

import (
	"fmt"
	"os"
	"testing"
	"time"

	"github.com/marcelocantos/pigeon/internal/proctree"
)

// survivorGrace is how long a process the tests started may take to end
// after the last test did.
const survivorGrace = 10 * time.Second

// TestMain fails the run when a process a test started (a relay, an SDK
// client, the wrapper that launched it or anything those started) is
// still alive after every test has ended (🎯T100). The survivors are
// named and then killed, so a failing run leaves nothing behind either.
func TestMain(m *testing.M) {
	code := m.Run()
	if left := proctree.Survivors(survivorGrace); len(left) > 0 {
		fmt.Fprintf(os.Stderr, "LEAK: %d process(es) started by this run outlived it:\n", len(left))
		for _, p := range left {
			fmt.Fprintf(os.Stderr, "  %s\n", p)
		}
		proctree.KillSurvivors()
		if code == 0 {
			code = 1
		}
	}
	os.Exit(code)
}
