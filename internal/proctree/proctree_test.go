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
	"path/filepath"
	"strconv"
	"strings"
	"sync/atomic"
	"syscall"
	"testing"
	"time"

	"github.com/marcelocantos/pigeon/internal/proctree/pstest"
)

// The test binary plays every part itself, chosen by roleEnv:
//
//	harness:  starts a wrapper with Start, prints its token, and waits
//	wrapper:  starts a sleeper and a clean child (empty environment, so no
//	          mark), both in its group, and waits
//	sleeper:  waits
//	escapee:  started by a wrapper with ESCAPE set: leaves the session
//	          (setsid), as a daemon would, and waits until releaseEnv's
//	          file exists
//	joiner:   tries to join the process group in argv[1]; prints the error
//	exit7:    exits with status 7
//	graceful: exits 0 on SIGINT
//	decoy:    waits; started by a test, outside any tree
const (
	roleEnv    = "PROCTREE_TEST_ROLE"
	escapeEnv  = "PROCTREE_TEST_ESCAPE"
	releaseEnv = "PROCTREE_TEST_RELEASE"
)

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
		roles := []string{"sleeper", "clean"}
		if os.Getenv(escapeEnv) != "" {
			roles = append(roles, "escapee")
		}
		for _, role := range roles {
			cmd := part(role)
			if role == "clean" {
				cmd.Env = []string{roleEnv + "=sleeper"}
			}
			if err := cmd.Start(); err != nil {
				os.Exit(1)
			}
		}
	case "escapee":
		if _, err := syscall.Setsid(); err != nil {
			os.Exit(1)
		}
		for end := time.Now().Add(partLife); time.Now().Before(end); time.Sleep(50 * time.Millisecond) {
			if _, err := os.Stat(os.Getenv(releaseEnv)); err == nil {
				os.Exit(0)
			}
		}
		os.Exit(1)
	case "joiner":
		pgid, _ := strconv.Atoi(os.Args[1])
		fmt.Println("JOIN", syscall.Setpgid(0, pgid))
		os.Exit(0)
	case "exit7":
		os.Exit(7)
	case "graceful":
		sigs := make(chan os.Signal, 1)
		signalNotifyInterrupt(sigs)
		fmt.Println("READY")
		select {
		case <-sigs:
			os.Exit(0)
		case <-time.After(partLife):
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

// follow watches root's tree by ps until it has want processes.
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
			return w
		}
		if time.Now().After(deadline) {
			t.Fatalf("the tree has %d processes, want %d: %v", len(alive), want, alive)
		}
		time.Sleep(50 * time.Millisecond)
	}
}

// countGroupSignals counts every group signal the harness sends for the
// rest of the test.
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

// Rule 2, held unreaped: the harness signals a group only while its leader
// is unreaped (a zombie keeps the pid and so the group id), and never
// after.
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

// Rule 2, own session: a started process leads a new session, so a
// process in the harness's session cannot join its group (and receive its
// signals).
func TestNoOutsiderCanJoinTheGroup(t *testing.T) {
	p, err := Start(part("sleeper"))
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(p.Kill)
	pid := p.Cmd.Process.Pid
	joiner := part("joiner")
	joiner.Args = append(joiner.Args, strconv.Itoa(pid))
	out, err := joiner.Output()
	if err != nil {
		t.Fatal(err)
	}
	if got := strings.TrimSpace(string(out)); got == "JOIN <nil>" {
		t.Fatalf("a process in the harness's session joined the group of %d", pid)
	}
	sid, err := getsid(pid)
	if err != nil {
		t.Fatal(err)
	}
	if sid != pid {
		t.Fatalf("the started process %d is in session %d, not its own", pid, sid)
	}
}

// Rules 1 and 3: nothing the harness did not start is signalled, even
// when it carries the harness's mark in its real environment. Survivors
// names it; no call ends it.
func TestAMarkedStrangerIsNamedNotSignalled(t *testing.T) {
	p, err := Start(part("sleeper"))
	if err != nil {
		t.Fatal(err)
	}
	stranger := part("decoy")
	stranger.Env = append(stranger.Env, TreeEnv+"="+p.node)
	if err := stranger.Start(); err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { _ = stranger.Process.Kill(); _ = stranger.Wait() })
	time.Sleep(300 * time.Millisecond)
	p.KillTree()
	named := false
	for _, s := range Survivors(time.Second) {
		named = named || s.PID == stranger.Process.Pid
	}
	if !named {
		t.Error("Survivors does not name a live process carrying the mark")
	}
	if err := syscall.Kill(stranger.Process.Pid, 0); err != nil {
		t.Fatalf("the stranger was signalled: %v", err)
	}
}

// Rule 4: the mark is read from a process's environment, never from its
// arguments.
func TestAMarkInTheArgumentsIsNotAMark(t *testing.T) {
	first, err := Start(exec.Command("/usr/bin/true"))
	if err != nil {
		t.Fatal(err)
	}
	_ = first.Wait()
	decoy := exec.Command(os.Args[0], TreeEnv+"="+first.node)
	decoy.Env = append(os.Environ(), roleEnv+"=decoy")
	if err := decoy.Start(); err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { _ = decoy.Process.Kill(); _ = decoy.Wait() })
	time.Sleep(300 * time.Millisecond)
	for _, s := range Survivors(time.Second) {
		if s.PID == decoy.Process.Pid {
			t.Fatalf("Survivors names a process whose arguments carry the mark: %v", s)
		}
	}
}

// Rule 2: Kill ends the group, the clean child (no mark) included,
// counted by ps.
func TestKillEndsTheGroup(t *testing.T) {
	p, err := Start(part("wrapper"))
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(p.Kill)
	w := follow(t, p.Cmd.Process.Pid, 4) // shepherd, wrapper, sleeper, clean child
	p.Kill()
	if left, err := w.GoneWithin(5 * time.Second); err != nil || len(left) != 0 {
		t.Fatalf("after Kill, ps shows alive: %v (%v)", left, err)
	}
}

// Rules 2 and 5: a harness killed with SIGKILL runs no teardown; each
// shepherd sees the harness pipe close and ends its own group, the clean
// child included, counted by ps.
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
	w := follow(t, harness.Process.Pid, 5) // harness, shepherd, wrapper, sleeper, clean child
	if err := harness.Process.Kill(); err != nil {
		t.Fatal(err)
	}
	_ = harness.Wait()
	if left, err := w.GoneWithin(10 * time.Second); err != nil || len(left) != 0 {
		t.Fatalf("10 s after the harness was killed, ps shows alive: %v (%v)", left, err)
	}
}

// Rules 4, 5 and 7: a descendant that left the session is not signalled;
// it is a leak, and Survivors names it.
func TestAnEscapeeIsNamedNotKilled(t *testing.T) {
	release := filepath.Join(t.TempDir(), "release")
	t.Cleanup(func() { _ = os.WriteFile(release, nil, 0o600) })
	wrapper := part("wrapper")
	wrapper.Env = append(wrapper.Env, escapeEnv+"=1", releaseEnv+"="+release)
	p, err := Start(wrapper)
	if err != nil {
		t.Fatal(err)
	}
	w := follow(t, p.Cmd.Process.Pid, 5)
	p.KillTree()
	time.Sleep(500 * time.Millisecond)
	alive, err := w.Alive()
	if err != nil {
		t.Fatal(err)
	}
	if len(alive) != 1 || !strings.Contains(alive[0].Command, os.Args[0]) {
		t.Fatalf("after KillTree, ps shows %v, want the escapee alone", alive)
	}
	named := false
	for _, s := range Survivors(time.Second) {
		named = named || s.PID == alive[0].PID
	}
	if !named {
		t.Fatalf("Survivors does not name the escapee %v", alive[0])
	}
	_ = os.WriteFile(release, nil, 0o600)
	if left, err := w.GoneWithin(5 * time.Second); err != nil || len(left) != 0 {
		t.Fatalf("the released escapee is still alive: %v (%v)", left, err)
	}
}

// The shepherd is transparent: the command's exit status comes back, and
// an interrupt sent to the started process reaches the command.
func TestTheShepherdPassesStatusAndSignals(t *testing.T) {
	p, err := Start(part("exit7"))
	if err != nil {
		t.Fatal(err)
	}
	var exit *exec.ExitError
	if err := p.Wait(); !errors.As(err, &exit) || exit.ExitCode() != 7 {
		t.Fatalf("Wait = %v, want exit status 7", err)
	}
	g := part("graceful")
	out, err := g.StdoutPipe()
	if err != nil {
		t.Fatal(err)
	}
	q, err := Start(g)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(q.Kill)
	if sc := bufio.NewScanner(out); !sc.Scan() || sc.Text() != "READY" {
		t.Fatal("the graceful part did not start")
	}
	if err := q.Cmd.Process.Signal(os.Interrupt); err != nil {
		t.Fatal(err)
	}
	if err := q.Wait(); err != nil {
		t.Fatalf("after an interrupt, Wait = %v, want a clean exit", err)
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
	if _, leaked := env[shepherdEnv]; leaked {
		t.Errorf("the command sees %s", shepherdEnv)
	}
	if env["KEPT"] != "yes" {
		t.Errorf("the command's own environment was lost: %v", env)
	}
}

// Fix 1: a shepherd that is not the leader of its own session (reached by
// an inherited variable, not by Start) starts nothing and signals nothing.
func TestAShepherdOutsideItsOwnSessionDoesNothing(t *testing.T) {
	marker := filepath.Join(t.TempDir(), "started")
	cmd := exec.Command(os.Args[0], "/usr/bin/touch", "touch", marker)
	cmd.Env = append(os.Environ(), shepherdEnv+"=guard")
	// Its own group, in this session: were it to signal its group, only
	// it would go.
	cmd.SysProcAttr = &syscall.SysProcAttr{Setpgid: true}
	err := cmd.Run()
	var exit *exec.ExitError
	if !errors.As(err, &exit) || exit.ExitCode() != 126 {
		t.Errorf("the shepherd outside its session ended with %v, want status 126", err)
	}
	if _, err := os.Stat(marker); err == nil {
		t.Fatal("a shepherd outside its own session started its command")
	}
}

// Fix 1: only end of file on the harness pipe is the harness gone; a read
// error on it leaves the group alone.
func TestAGuardReadErrorIsNotTheHarnessGone(t *testing.T) {
	dir, err := os.Open(t.TempDir()) // reading a directory fails (EISDIR)
	if err != nil {
		t.Fatal(err)
	}
	defer dir.Close()
	cmd := part("sleeper")
	cmd.Args = append([]string{os.Args[0], os.Args[0]}, cmd.Args...)
	cmd.Env = append(cmd.Env, shepherdEnv+"=guard")
	cmd.ExtraFiles = []*os.File{dir}
	cmd.SysProcAttr = &syscall.SysProcAttr{Setsid: true}
	if err := cmd.Start(); err != nil {
		t.Fatal(err)
	}
	// This test's own child, unreaped until the end: its group is its.
	t.Cleanup(func() { _ = syscall.Kill(-cmd.Process.Pid, syscall.SIGKILL); _ = cmd.Wait() })
	w := follow(t, cmd.Process.Pid, 2) // the shepherd and the sleeper
	time.Sleep(500 * time.Millisecond)
	if alive, err := w.Alive(); err != nil || len(alive) != 2 {
		t.Fatalf("after a read error on the guard, ps shows %v (%v), want the shepherd and the sleeper", alive, err)
	}
}

// Fix 2: the shepherd forwards a signal only while its child is unreaped:
// with signals arriving the whole time, no forward follows the reap.
func TestTheShepherdStopsForwardingBeforeTheReap(t *testing.T) {
	traceFile := filepath.Join(t.TempDir(), "trace")
	g := part("graceful")
	g.Env = append(g.Env, shepherdTraceEnv+"="+traceFile)
	out, err := g.StdoutPipe()
	if err != nil {
		t.Fatal(err)
	}
	p, err := Start(g)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(p.Kill)
	if sc := bufio.NewScanner(out); !sc.Scan() || sc.Text() != "READY" {
		t.Fatal("the graceful part did not start")
	}
	// Interrupts until the shepherd has exited: the first ends the child,
	// the rest arrive while the shepherd reaps it. The shepherd is this
	// process's unreaped child, so its pid is its own.
	for {
		select {
		case <-p.Exited():
		default:
			_ = p.Cmd.Process.Signal(os.Interrupt)
			time.Sleep(time.Millisecond)
			continue
		}
		break
	}
	// Signals that arrive after the child has exited do not change what the
	// shepherd reports: it still reaps and exits with the child's status.
	if err := p.Wait(); err != nil {
		t.Errorf("signals after the child exited changed the shepherd's exit: %v", err)
	}
	b, err := os.ReadFile(traceFile)
	if err != nil {
		t.Fatal(err)
	}
	steps := strings.Fields(string(b))
	stopped, reaped := -1, -1
	for i, s := range steps {
		switch s {
		case "stopped":
			stopped = i
		case "reaped":
			reaped = i
		}
	}
	if stopped < 0 || reaped < stopped {
		t.Fatalf("forwarding was not stopped before the reap: %v", steps)
	}
	for _, s := range steps[stopped:] {
		if s == "forward" {
			t.Fatalf("a signal was forwarded after forwarding stopped: %v", steps)
		}
	}
}
