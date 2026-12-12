// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build unix

package proctree

import (
	"bufio"
	"fmt"
	"os"
	"os/exec"
	"strings"
	"syscall"
	"testing"
	"time"
)

// The test binary plays every part of a tree itself, chosen by roleEnv:
//
//	harness: starts a wrapper with Start, prints its token, and waits
//	wrapper: starts a sleeper and an escapee, and waits
//	sleeper: waits, in the wrapper's process group
//	escapee: starts its own session, as the Gradle daemon does, and waits
const roleEnv = "PROCTREE_TEST_ROLE"

// partLife ends a part that nothing killed, so a failing test leaves
// nothing behind for longer than this.
const partLife = 2 * time.Minute

func TestMain(m *testing.M) {
	switch os.Getenv(roleEnv) {
	case "":
		os.Exit(m.Run())
	case "harness":
		if _, err := Start(part("wrapper")); err != nil {
			fmt.Println("ERROR", err)
			os.Exit(1)
		}
		fmt.Println("TOKEN", token)
	case "wrapper":
		for _, role := range []string{"sleeper", "escapee"} {
			if err := part(role).Start(); err != nil {
				os.Exit(1)
			}
		}
	case "escapee":
		if _, err := syscall.Setsid(); err != nil {
			os.Exit(1)
		}
	}
	time.Sleep(partLife)
}

func part(role string) *exec.Cmd {
	cmd := exec.Command(os.Args[0])
	cmd.Env = append(os.Environ(), roleEnv+"="+role)
	return cmd
}

// treeOf waits for a tree of want processes under needle.
func treeOf(t *testing.T, needle string, want int) []Process {
	t.Helper()
	deadline := time.Now().Add(20 * time.Second)
	for {
		got, err := find(needle)
		if err != nil {
			t.Fatal(err)
		}
		if len(got) == want {
			return got
		}
		if time.Now().After(deadline) {
			t.Fatalf("the tree has %d processes, want %d: %v", len(got), want, got)
		}
		time.Sleep(50 * time.Millisecond)
	}
}

func goneWithin(t *testing.T, needle string, within time.Duration) []Process {
	t.Helper()
	deadline := time.Now().Add(within)
	for {
		left, err := find(needle)
		if err != nil {
			t.Fatal(err)
		}
		if len(left) == 0 || time.Now().After(deadline) {
			return left
		}
		time.Sleep(50 * time.Millisecond)
	}
}

func pgid(t *testing.T, pid int) int {
	t.Helper()
	g, err := syscall.Getpgid(pid)
	if err != nil {
		t.Fatal(err)
	}
	return g
}

// Kill ends the process group; a descendant that left the group is still
// there, Survivors names it, and KillTree ends it too.
func TestKillTreeReachesADescendantThatLeftTheGroup(t *testing.T) {
	p, err := Start(part("wrapper"))
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(p.KillTree)
	tree := treeOf(t, p.node, 3)
	outside := 0
	for _, proc := range tree {
		if pgid(t, proc.PID) != p.Cmd.Process.Pid {
			outside++
		}
	}
	if outside != 1 {
		t.Fatalf("%d processes of the tree are outside the wrapper's group, want the escapee alone: %v", outside, tree)
	}

	p.Kill()
	left := Survivors(2 * time.Second)
	if len(left) != 1 {
		t.Fatalf("after Kill, Survivors found %v, want the escapee alone", left)
	}
	p.KillTree()
	if left := Survivors(5 * time.Second); len(left) != 0 {
		t.Fatalf("after KillTree, still alive: %v", left)
	}
}

// A process is told which harness started it, and a tree started inside
// a tree carries both marks.
func TestAProcessKnowsItsHarness(t *testing.T) {
	cmd := exec.Command("/usr/bin/env")
	cmd.Env = []string{TreeEnv + "=ptouter.7.", HarnessPIDEnv + "=1", "KEPT=yes"}
	out, err := cmd.StdoutPipe()
	if err != nil {
		t.Fatal(err)
	}
	p, err := Start(cmd)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(p.Kill)
	env := map[string]string{}
	sc := bufio.NewScanner(out)
	for sc.Scan() {
		k, v, _ := strings.Cut(sc.Text(), "=")
		if _, dup := env[k]; dup {
			t.Errorf("%s is set twice", k)
		}
		env[k] = v
	}
	if got, want := env[HarnessPIDEnv], fmt.Sprint(os.Getpid()); got != want {
		t.Errorf("%s = %q, want this process, %s", HarnessPIDEnv, got, want)
	}
	if got, want := env[TreeEnv], "ptouter.7."+p.node; got != want {
		t.Errorf("%s = %q, want %q", TreeEnv, got, want)
	}
	if env["KEPT"] != "yes" {
		t.Errorf("the command's own environment was lost: %v", env)
	}
}

// A harness killed with SIGKILL runs no teardown: its watchdog ends the
// tree, the descendant in another session included.
func TestAKilledHarnessLeavesNoProcess(t *testing.T) {
	harness := part("harness")
	out, err := harness.StdoutPipe()
	if err != nil {
		t.Fatal(err)
	}
	if err := harness.Start(); err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { _ = harness.Process.Kill(); _ = harness.Wait() })
	sc := bufio.NewScanner(out)
	if !sc.Scan() {
		t.Fatal("the harness said nothing")
	}
	tok, ok := strings.CutPrefix(sc.Text(), "TOKEN ")
	if !ok {
		t.Fatalf("the harness said %q", sc.Text())
	}
	t.Cleanup(func() { killAll(tok + ".") })
	treeOf(t, tok+".", 3)

	if err := harness.Process.Kill(); err != nil {
		t.Fatal(err)
	}
	if left := goneWithin(t, tok+".", 10*time.Second); len(left) != 0 {
		t.Fatalf("10 s after the harness was killed, still alive: %v", left)
	}
}
