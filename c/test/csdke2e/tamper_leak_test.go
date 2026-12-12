// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build csdke2e && pigeon_tamper

package csdke2e

import (
	"os"
	"os/exec"
	"strings"
	"syscall"
	"testing"
	"time"

	"github.com/marcelocantos/pigeon/internal/proctree"
)

// leakInnerEnv marks the inner run of TestTamperProcessClientsLeaveNothing,
// which is this test binary again.
const leakInnerEnv = "TAMPER_LEAK_INNER"

// TestTamperProcessClientsLeaveNothing runs one chunk of
// TestTamperProcessClients for each process client in a second copy of
// this test binary, kills that binary with SIGKILL once its client is
// running, and requires every process it started (the relay, the bridge,
// the wrapper and the client under it) to be gone ten seconds later
// (🎯T100). A killed test binary runs no teardown: what ends the tree is
// the harness's watchdog and each client's own check for its harness.
func TestTamperProcessClientsLeaveNothing(t *testing.T) {
	if os.Getenv(leakInnerEnv) != "" {
		t.Skip("the inner run does not run itself")
	}
	want := map[string]bool{}
	for _, n := range strings.Split(os.Getenv("TAMPER_CLIENTS"), ",") {
		if n != "" {
			want[n] = true
		}
	}
	// What a client's own process looks like in ps, under its wrapper.
	clients := []struct{ name, needs, process string }{
		{"typescript", "TAMPER_WEB_FIXTURE", "tamper_client.ts"},
		{"swift", "TAMPER_SWIFT_CLIENT", "tamper-client-swift"},
		{"kotlin", "TAMPER_JDK", "Gradle Test Executor"},
	}
	for _, c := range clients {
		if len(want) > 0 && !want[c.name] {
			continue
		}
		t.Run(c.name, func(t *testing.T) {
			t.Parallel()
			if os.Getenv(c.needs) == "" {
				t.Skipf("%s client not run: %s is not set", c.name, c.needs)
			}
			inner := exec.Command(os.Args[0], "-test.run", "^TestTamperProcessClients$/^"+c.name+"-go$/^chunk00$", "-test.timeout", "20m", "-test.v")
			inner.Env = append(os.Environ(), leakInnerEnv+"=1", "TAMPER_CLIENTS="+c.name)
			logf, err := os.Create(t.TempDir() + "/inner.log")
			if err != nil {
				t.Fatal(err)
			}
			defer logf.Close()
			inner.Stdout, inner.Stderr = logf, logf
			p, err := proctree.Start(inner)
			if err != nil {
				t.Fatal(err)
			}
			defer p.KillTree()
			innerLog := func() string {
				b, _ := os.ReadFile(logf.Name())
				return string(b)
			}

			// The client itself is up, not only its wrapper.
			deadline := time.Now().Add(10 * time.Minute)
			for {
				tree, err := p.Tree()
				if err != nil {
					t.Fatal(err)
				}
				up := false
				for _, proc := range tree {
					up = up || strings.Contains(proc.Command, c.process)
				}
				if up {
					break
				}
				select {
				case <-p.Exited():
					t.Fatalf("the inner run ended before its %s client was seen:\n%s", c.name, innerLog())
				default:
				}
				if time.Now().After(deadline) {
					t.Fatalf("no %s client process within 10 minutes; the tree is %v\n%s", c.name, tree, innerLog())
				}
				time.Sleep(100 * time.Millisecond)
			}

			// The test binary alone, not its group: nothing here may be
			// what ends the tree.
			if err := syscall.Kill(inner.Process.Pid, syscall.SIGKILL); err != nil {
				t.Fatal(err)
			}
			<-p.Exited()
			deadline = time.Now().Add(survivorGrace)
			for {
				tree, err := p.Tree()
				if err != nil {
					t.Fatal(err)
				}
				if len(tree) == 0 {
					return
				}
				if time.Now().After(deadline) {
					t.Fatalf("%v after the test binary was killed, %d of its processes are alive:\n%v", survivorGrace, len(tree), tree)
				}
				time.Sleep(100 * time.Millisecond)
			}
		})
	}
}
