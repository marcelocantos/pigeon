// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build csdke2e && pigeon_tamper

package csdke2e

import (
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"sync"
	"syscall"
	"testing"
	"time"

	"github.com/marcelocantos/pigeon/internal/proctree"
	"github.com/marcelocantos/pigeon/internal/proctree/pstest"
)

// leakInnerEnv marks the inner run of TestTamperProcessClientsLeaveNothing,
// which is this test binary again.
const leakInnerEnv = "TAMPER_LEAK_INNER"

// psEvery is how often the independent count samples ps.
const psEvery = 100 * time.Millisecond

// buildStall is how long the build case's -toolexec wrapper sleeps before
// each tool.
const buildStall = 2 * time.Minute

// toolexecMark names the build case's wrapper, so ps shows it.
const toolexecMark = "pigeon-leak-toolexec"

// TestTamperProcessClientsLeaveNothing runs one chunk of
// TestTamperProcessClients in a second copy of this test binary, kills
// that binary with SIGKILL at a chosen moment, and requires every process
// it started to be gone ten seconds later (🎯T100). A killed test binary
// runs no teardown: what ends the tree is the watchdog and each process's
// own check for its harness.
//
// The count is pstest's, not proctree's: ps, parent pids and the groups
// the tree's members lead, sampled from the moment the binary starts.
//
//   - typescript, kotlin: killed once the client itself has written "pub",
//     so the process that polls for its next scenario exists (not only its
//     npx or gradlew wrapper).
//   - swift: killed while a "run" client (one scenario's process) is
//     alive; the "init" client that writes "pub" exits at once.
//   - build: killed while the tamper relay is being built, so the go
//     command and the tools it runs must end too. Every tool runs under
//     a -toolexec wrapper that first sleeps for buildStall, longer than
//     survivorGrace, so a build nothing ends is still there to count.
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
	cases := []struct {
		name, client, needs string
		build               bool
		ready               func(tmp string, w *pstest.Watch) bool
	}{
		{name: "typescript", client: "typescript", needs: "TAMPER_WEB_FIXTURE", ready: clientWrotePub},
		{name: "swift", client: "swift", needs: "TAMPER_SWIFT_CLIENT", ready: swiftRunAlive},
		{name: "kotlin", client: "kotlin", needs: "TAMPER_JDK", ready: clientWrotePub},
		{name: "build", client: "typescript", build: true, ready: func(_ string, w *pstest.Watch) bool {
			for _, e := range w.Seen() {
				if strings.Contains(e.Command, toolexecMark) {
					return true // a tool, under the go command
				}
			}
			return false
		}},
	}
	for _, c := range cases {
		if len(want) > 0 && !want[c.client] {
			continue
		}
		t.Run(c.name, func(t *testing.T) {
			t.Parallel()
			if c.needs != "" && os.Getenv(c.needs) == "" {
				t.Skipf("%s client not run: %s is not set", c.client, c.needs)
			}
			tmp := t.TempDir() // the inner run's TMPDIR, so its run directory is found
			inner := exec.Command(os.Args[0], "-test.run", "^TestTamperProcessClients$/^"+c.client+"-go$/^chunk00$", "-test.timeout", "20m", "-test.v")
			inner.Env = append(os.Environ(), leakInnerEnv+"=1", "TAMPER_CLIENTS="+c.client, "TMPDIR="+tmp, "TAMPER_RELAY_BIN=")
			if c.build {
				wrapper := filepath.Join(t.TempDir(), toolexecMark)
				script := fmt.Sprintf("#!/bin/sh\nsleep %d\nexec \"$@\"\n", int(buildStall.Seconds()))
				if err := os.WriteFile(wrapper, []byte(script), 0o700); err != nil {
					t.Fatal(err)
				}
				inner.Env = append(inner.Env, "GOFLAGS=-toolexec="+wrapper)
			}
			logPath := filepath.Join(t.TempDir(), "inner.log")
			logf, err := os.Create(logPath)
			if err != nil {
				t.Fatal(err)
			}
			defer logf.Close()
			inner.Stdout, inner.Stderr = logf, logf
			// A plain child, not proctree.Start: what is killed must be the
			// test binary itself, not a shepherd above it.
			if err := inner.Start(); err != nil {
				t.Fatal(err)
			}
			// Its exit is seen without reaping it, and it is reaped once,
			// after the last signal: until then its pid is its own.
			exited := proctree.WatchExit(inner.Process.Pid)
			var reap sync.Once
			end := func() {
				reap.Do(func() {
					_ = inner.Process.Signal(syscall.SIGKILL)
					_ = inner.Wait()
				})
			}
			defer end()
			w := pstest.Follow(inner.Process.Pid, psEvery)
			defer w.Stop()
			innerLog := func() string {
				b, _ := os.ReadFile(logPath)
				return string(b)
			}

			deadline := time.Now().Add(10 * time.Minute)
			for !c.ready(tmp, w) {
				select {
				case <-exited:
					t.Fatalf("the inner run ended before the moment to kill it:\n%s", innerLog())
				default:
				}
				if time.Now().After(deadline) {
					t.Fatalf("not ready to kill within 10 minutes; ps saw %v\n%s", w.Seen(), innerLog())
				}
				time.Sleep(psEvery)
			}
			// No pause: the process the condition saw is alive now.
			// The test binary alone, not its group: nothing here may be
			// what ends the tree.
			end()
			left, err := w.GoneWithin(survivorGrace)
			if err != nil {
				t.Fatal(err)
			}
			if len(left) > 0 {
				t.Fatalf("%v after the test binary was killed, ps shows %d of the %d processes it had alive:\n%v", survivorGrace, len(left), len(w.Seen()), left)
			}
			t.Logf("killed with %d processes in its tree; none left after %v", len(w.Seen()), survivorGrace)
		})
	}
}

// swiftRunAlive reports whether a Swift "run" client is alive in the
// inner run's tree (the binary itself, not the shepherd above it).
func swiftRunAlive(_ string, w *pstest.Watch) bool {
	bin := os.Getenv("TAMPER_SWIFT_CLIENT")
	alive, err := w.Alive()
	if err != nil {
		return false
	}
	for _, e := range alive {
		if strings.HasPrefix(e.Command, bin+" ") && strings.Contains(e.Command, " run ") {
			return true
		}
	}
	return false
}

// clientWrotePub reports whether the client of the inner run has written
// its public key: TestTamperProcessClients's run directory is
// <TMPDIR>/TestTamperProcessClients…/001.
func clientWrotePub(tmp string, _ *pstest.Watch) bool {
	found, _ := filepath.Glob(filepath.Join(tmp, "TestTamperProcessClients*", "*", "pub"))
	return len(found) > 0
}
