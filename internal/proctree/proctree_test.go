// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build darwin || linux

package proctree

import (
	"bufio"
	"errors"
	"fmt"
	"os"
	"os/exec"
	"strings"
	"sync/atomic"
	"syscall"
	"testing"
	"time"

	"github.com/marcelocantos/pigeon/internal/proctree/pstest"
)

// The test binary plays every part of a tree itself, chosen by roleEnv:
//
//	harness: starts a wrapper with Start, prints its token, and waits
//	wrapper: starts a sleeper, an escapee and a clean escapee, and waits
//	sleeper: waits, in the wrapper's process group
//	escapee: starts its own session, as the Gradle daemon does, and waits
//	clean:   an escapee started with an empty environment (no mark)
//	decoy:   waits; started by a test outside any tree
const roleEnv = "PROCTREE_TEST_ROLE"

// partLife ends a part that nothing killed, so a failing test leaves
// nothing behind for longer than this.
const partLife = 2 * time.Minute

// treeSize is a wrapper and the three processes it starts.
const treeSize = 4

func TestMain(m *testing.M) {
	switch os.Getenv(roleEnv) {
	case "":
		os.Exit(m.Run())
	case "harness":
		p, err := Start(part("wrapper"))
		if err != nil {
			fmt.Println("ERROR", err)
			os.Exit(1)
		}
		fmt.Println("TOKEN", token, p.leader.pid)
	case "wrapper":
		for _, role := range []string{"sleeper", "escapee", "clean"} {
			cmd := part(role)
			if role == "clean" {
				cmd.Env = []string{roleEnv + "=clean"}
			}
			if err := cmd.Start(); err != nil {
				os.Exit(1)
			}
		}
	case "escapee", "clean":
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

// follow watches root's tree by ps until it has want processes, then long
// enough for the tracker to have seen them too.
func follow(t *testing.T, root, want int) *pstest.Watch {
	t.Helper()
	w := pstest.Follow(root, 50*time.Millisecond)
	t.Cleanup(w.Stop)
	deadline := time.Now().Add(20 * time.Second)
	for {
		alive, err := w.Alive()
		if err != nil {
			t.Fatal(err)
		}
		if len(alive) == want {
			break
		}
		if time.Now().After(deadline) {
			t.Fatalf("the tree has %d processes, want %d: %v", len(alive), want, alive)
		}
		time.Sleep(50 * time.Millisecond)
	}
	time.Sleep(3 * trackEvery)
	return w
}

// countGroupSignals counts every group signal for the rest of the test.
func countGroupSignals(t *testing.T) *atomic.Int32 {
	var n atomic.Int32
	orig := killGroup
	killGroup = func(pgid int, sig syscall.Signal) error {
		n.Add(1)
		return orig(pgid, sig)
	}
	t.Cleanup(func() { killGroup = orig })
	return &n
}

// Finding 1: a group is signalled only while its leader is unreaped. An
// exited leader keeps its pid (a zombie) until Wait, Kill or KillTree
// reaps it, and after the reap no call signals its group.
func TestAnExitedLeaderIsNotReapedUntilItsGroupIsDealtWith(t *testing.T) {
	signals := countGroupSignals(t)
	p, err := Start(exec.Command("/usr/bin/true"))
	if err != nil {
		t.Fatal(err)
	}
	pid := p.Cmd.Process.Pid
	<-p.Exited()
	time.Sleep(100 * time.Millisecond)
	if err := syscall.Kill(pid, 0); err != nil {
		t.Fatalf("the exited leader %d was reaped before its group was dealt with: %v", pid, err)
	}
	if err := p.Wait(); err != nil {
		t.Fatal(err)
	}
	if err := syscall.Kill(pid, 0); !errors.Is(err, syscall.ESRCH) {
		t.Fatalf("after Wait the leader %d is still there: %v", pid, err)
	}
	before := signals.Load()
	p.Kill()
	p.KillTree()
	if n := signals.Load() - before; n != 0 {
		t.Fatalf("%d group signal(s) to %d after its leader was reaped", n, pid)
	}
}

// Finding 2: a signal goes to a process only if its pid still has the
// start time it had when it was found.
func TestAPidTakenSinceTheScanIsNotSignalled(t *testing.T) {
	other := exec.Command("/bin/sleep", "30")
	if err := other.Start(); err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { _ = other.Process.Kill(); _ = other.Wait() })
	info, ok := infoOf(other.Process.Pid)
	if !ok {
		t.Fatal("cannot read the other process")
	}
	earlier := ident{pid: info.pid, start: info.start - 1} // the pid's previous owner
	if signalSame(earlier, syscall.SIGKILL) {
		t.Fatal("signalSame reported a signal to a pid whose start time has changed")
	}
	time.Sleep(100 * time.Millisecond)
	if err := syscall.Kill(info.pid, 0); err != nil {
		t.Fatalf("the pid's new owner was killed: %v", err)
	}
	if !signalSame(info.ident, syscall.SIGKILL) {
		t.Fatal("signalSame did not signal the process it names")
	}
}

// Finding 2: the mark is read from a process's environment, never from
// its arguments.
func TestAMarkInTheArgumentsIsNotAMark(t *testing.T) {
	first, err := Start(exec.Command("/usr/bin/true"))
	if err != nil {
		t.Fatal(err)
	}
	_ = first.Wait()
	decoy := exec.Command(os.Args[0], TreeEnv+"="+first.node)
	decoy.Env = append(withoutTreeVars(os.Environ()), roleEnv+"=decoy")
	if err := decoy.Start(); err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { _ = decoy.Process.Kill(); _ = decoy.Wait() })
	time.Sleep(300 * time.Millisecond)
	for _, p := range Survivors(time.Second) {
		if p.PID == decoy.Process.Pid {
			t.Fatalf("Survivors counts a process whose arguments carry the mark: %v", p)
		}
	}
	KillSurvivors()
	if err := syscall.Kill(decoy.Process.Pid, 0); err != nil {
		t.Fatalf("KillSurvivors killed a process whose arguments carry the mark: %v", err)
	}
}

// Finding 3: Kill ends the group; the escapee and the clean escapee are
// left, Survivors names both, and KillTree ends both, counted by ps.
func TestKillTreeReachesEveryDescendant(t *testing.T) {
	p, err := Start(part("wrapper"))
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(p.KillTree)
	w := follow(t, p.Cmd.Process.Pid, treeSize)
	p.Kill()
	time.Sleep(200 * time.Millisecond)
	alive, err := w.Alive()
	if err != nil {
		t.Fatal(err)
	}
	if len(alive) != 2 {
		t.Fatalf("after Kill, ps shows %v, want the escapee and the clean escapee", alive)
	}
	if left := Survivors(time.Second); len(left) != 2 {
		t.Fatalf("after Kill, Survivors found %v, want the escapee and the clean escapee", left)
	}
	p.KillTree()
	if left, err := w.GoneWithin(5 * time.Second); err != nil || len(left) != 0 {
		t.Fatalf("after KillTree, ps shows alive: %v (%v)", left, err)
	}
}

// Finding 3: a harness killed with SIGKILL runs no teardown; its watchdog
// ends the tree, the clean escapee included, counted by ps.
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
	if !sc.Scan() || !strings.HasPrefix(sc.Text(), "TOKEN ") {
		t.Fatalf("the harness said %q", sc.Text())
	}
	// The harness, its watchdog and its tree.
	w := follow(t, harness.Process.Pid, 2+treeSize)
	if err := harness.Process.Kill(); err != nil {
		t.Fatal(err)
	}
	_ = harness.Wait()
	if left, err := w.GoneWithin(10 * time.Second); err != nil || len(left) != 0 {
		t.Fatalf("10 s after the harness was killed, ps shows alive: %v (%v)", left, err)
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
	if got, want := env[HarnessStartEnv], fmt.Sprint(self.start); got != want {
		t.Errorf("%s = %q, want this process's start, %s", HarnessStartEnv, got, want)
	}
	if got, want := env[TreeEnv], "ptouter.7."+p.node; got != want {
		t.Errorf("%s = %q, want %q", TreeEnv, got, want)
	}
	if env["KEPT"] != "yes" {
		t.Errorf("the command's own environment was lost: %v", env)
	}
}
