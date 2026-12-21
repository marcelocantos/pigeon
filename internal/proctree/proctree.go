// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build darwin || linux

// Package proctree starts the processes a test harness runs (relays, SDK
// clients and the wrappers that launch them) so that none outlives the
// harness, and so that ending them never signals a process the harness did
// not start (🎯T100).
//
// Each Start runs the command under a shepherd: this binary run again (see
// init), as the leader of a new session, with the command as its child.
// Nothing outside the session can join its process group (setpgid joins
// only a group in the caller's own session), so the group holds the
// shepherd, the command and whatever of the command's descendants stayed.
// Two group signals end it, and no other signal is sent:
//
//   - The harness signals the group only while the shepherd is its
//     unreaped child, live or zombie, which keeps the shepherd's pid, and
//     so the group's id, from being reused. Wait, Kill and KillTree kill
//     the group and then reap.
//   - The shepherd holds the read end of a pipe whose only write end is
//     the harness. When the harness ends (exit, panic, test timeout,
//     SIGKILL) the pipe reads EOF and the shepherd kills its own group,
//     itself included: a member signalling its own group cannot reach a
//     reused id.
//
// The shepherd also forwards SIGINT, SIGTERM, SIGHUP and SIGQUIT to the
// command (its own unreaped child) and exits with the command's status.
//
// A descendant that leaves the session (a double fork with setsid) is out
// of reach: nothing here signals a process found by a scan. It is a leak,
// and the run fails on it: every process carries this harness's random
// token in TreeEnv, and Survivors finds and names the ones still alive
// when the harness is done (the mark is read from the kernel's copy of
// each process's environment, never its arguments; macOS hides the
// environment of its own platform binaries, so those are not found). What
// ends such a process is its own check: every process is told the
// harness's pid and start time (HarnessPIDEnv, HarnessStartEnv) and the
// clients exit when that harness is gone (EndWithHarness here; the
// TypeScript, Kotlin, Swift and C clients check the pid and their run
// directory).
package proctree

import (
	"crypto/rand"
	"errors"
	"fmt"
	"io"
	"os"
	"os/exec"
	"os/signal"
	"sort"
	"strconv"
	"strings"
	"sync"
	"sync/atomic"
	"syscall"
	"time"
)

const (
	// HarnessPIDEnv tells every process of a tree the pid of the harness
	// that started it.
	HarnessPIDEnv = "PIGEON_HARNESS_PID"
	// HarnessStartEnv tells it the harness's start time, so a reused pid
	// does not pass for the harness.
	HarnessStartEnv = "PIGEON_HARNESS_START"
	// TreeEnv marks every process of a tree: one "<harness token>.<n>."
	// per harness between the outermost one and the process.
	TreeEnv = "PIGEON_PROCTREE"
	// NoGuardEnv set to 1 makes a shepherd leave its group alone when the
	// harness ends. Only the tests that show the clients end on their own
	// set it.
	NoGuardEnv = "PIGEON_PROCTREE_NO_GUARD"
	// HarnessGoneExit is the exit status of a client that ended because
	// its harness was gone.
	HarnessGoneExit = 3

	shepherdEnv = "PIGEON_PROCTREE_SHEPHERD"
	// guardFD is the shepherd's end of the harness pipe (ExtraFiles[0]).
	guardFD = 3
	// harnessPoll is how often a client looks for its harness.
	harnessPoll = time.Second
)

// ident is one process: a pid is reused, a pid with its start time is not.
type ident struct {
	pid   int
	start int64 // platform units (µs on macOS, clock ticks on Linux)
}

type procInfo struct {
	ident
	ppid, pgid, uid int
	zombie          bool
}

// killGroup signals a process group. A variable so a test can see every
// group signal.
var killGroup = func(pgid int, sig syscall.Signal) error { return syscall.Kill(-pgid, sig) }

var (
	setup    sync.Once
	setupErr error

	self      ident  // this process
	myUID     int    // Survivors reads only this user's processes
	token     string // this harness's; empty until the first Start
	shepherd  string // this binary
	guardRead *os.File
	nodes     atomic.Uint64

	envMu    sync.Mutex
	envCache = map[ident]string{} // TreeEnv of a process, "" for none or unreadable
)

func init() {
	if mode := os.Getenv(shepherdEnv); mode != "" {
		os.Exit(runShepherd(mode))
	}
}

func setUp() {
	info, ok := infoOf(os.Getpid())
	if !ok {
		setupErr = errors.New("proctree: cannot read this process")
		return
	}
	self, myUID = info.ident, os.Getuid()
	raw := make([]byte, 8)
	if _, err := io.ReadFull(rand.Reader, raw); err != nil {
		setupErr = err
		return
	}
	exe, err := os.Executable()
	if err != nil {
		setupErr = fmt.Errorf("proctree: find this binary for the shepherd: %w", err)
		return
	}
	// The write end stays open, in this process alone (close-on-exec), for
	// as long as this process lives.
	r, w, err := os.Pipe()
	if err != nil {
		setupErr = err
		return
	}
	guardWrite = w
	guardRead, shepherd, token = r, exe, fmt.Sprintf("pt%x", raw)
}

// guardWrite is kept reachable so the pipe's write end is never closed.
var guardWrite *os.File

// Proc is a started process (its shepherd) and everything in its group.
type Proc struct {
	// Cmd runs the shepherd; Cmd.Process is the shepherd. Reap it only
	// through Wait, Kill or KillTree: a Cmd.Wait called directly would
	// reap it outside the lock that keeps the group signal before the reap.
	Cmd     *exec.Cmd
	node    string
	exited  chan struct{} // the shepherd has exited; it may not be reaped yet
	life    sync.Mutex    // held across the group signal and the reap
	reaped  atomic.Bool   // set before the reap; no group signal after it
	waitErr error
}

// Start starts cmd under a shepherd that leads a new session, marked as
// part of this harness's tree. cmd.Env, or this process's environment when
// it is nil, gains HarnessPIDEnv, HarnessStartEnv and TreeEnv. cmd must not
// set ExtraFiles or SysProcAttr.
func Start(cmd *exec.Cmd) (*Proc, error) {
	setup.Do(setUp)
	if setupErr != nil {
		return nil, setupErr
	}
	if len(cmd.ExtraFiles) > 0 || cmd.SysProcAttr != nil {
		return nil, errors.New("proctree: Start takes no ExtraFiles or SysProcAttr")
	}
	if cmd.Err != nil {
		return nil, cmd.Err
	}
	p := &Proc{Cmd: cmd, node: fmt.Sprintf("%s.%d.", token, nodes.Add(1)), exited: make(chan struct{})}
	env := cmd.Env
	if env == nil {
		env = os.Environ()
	}
	outer := ""
	marked := make([]string, 0, len(env)+4)
	for _, kv := range env {
		switch {
		case strings.HasPrefix(kv, TreeEnv+"="):
			outer = strings.TrimPrefix(kv, TreeEnv+"=")
		case strings.HasPrefix(kv, HarnessPIDEnv+"="), strings.HasPrefix(kv, HarnessStartEnv+"="), strings.HasPrefix(kv, shepherdEnv+"="):
		default:
			marked = append(marked, kv)
		}
	}
	mode := "guard"
	if os.Getenv(NoGuardEnv) == "1" {
		mode = "noguard"
	}
	cmd.Env = append(marked,
		HarnessPIDEnv+"="+strconv.Itoa(self.pid),
		HarnessStartEnv+"="+strconv.FormatInt(self.start, 10),
		TreeEnv+"="+outer+p.node,
		shepherdEnv+"="+mode)
	cmd.Args = append([]string{shepherd, cmd.Path}, cmd.Args...)
	cmd.Path = shepherd
	cmd.ExtraFiles = []*os.File{guardRead}
	cmd.SysProcAttr = &syscall.SysProcAttr{Setsid: true}
	if err := cmd.Start(); err != nil {
		return nil, err
	}
	pid := cmd.Process.Pid
	go func() {
		waitExit(pid)
		close(p.exited)
	}()
	return p, nil
}

// Exited is closed when the command (its shepherd) has ended. It is not
// reaped until Wait, Kill or KillTree.
func (p *Proc) Exited() <-chan struct{} { return p.exited }

// Wait waits for the command, then kills whatever is left in its group,
// reaps it, and returns what exec.Cmd.Wait did (the shepherd exits with
// the command's status).
func (p *Proc) Wait() error {
	<-p.exited
	p.finish()
	return p.waitErr
}

// Kill kills the command's group, if it is not yet reaped, and reaps it.
func (p *Proc) Kill() { p.finish() }

// KillTree is Kill: the tree is the group. A descendant that left the
// session is a leak, which Survivors names.
func (p *Proc) KillTree() { p.finish() }

func (p *Proc) finish() {
	p.life.Lock()
	defer p.life.Unlock()
	if p.reaped.Load() {
		return
	}
	_ = killGroup(p.Cmd.Process.Pid, syscall.SIGKILL)
	<-p.exited
	p.reaped.Store(true)
	p.waitErr = p.Cmd.Wait()
}

// shepherdTraceEnv names a file the shepherd appends its steps to. Only
// the test of the forwarding order sets it.
const shepherdTraceEnv = "PIGEON_PROCTREE_SHEPHERD_TRACE"

// runShepherd is the shepherd process: os.Args is [this binary, command
// path, command argv...].
func runShepherd(mode string) int {
	trace := func(string) {}
	if path := os.Getenv(shepherdTraceEnv); path != "" {
		if f, err := os.OpenFile(path, os.O_WRONLY|os.O_CREATE|os.O_APPEND, 0o600); err == nil {
			trace = func(step string) { _, _ = f.WriteString(step + "\n") }
		}
	}
	// Only a shepherd Start made is one: the leader of its own session.
	// Anything else that reached here (an inherited variable) starts and
	// signals nothing.
	pid := os.Getpid()
	sid, errSid := unixGetsid(0)
	if errSid != nil || pid <= 1 || sid != pid || syscall.Getpgrp() != pid {
		fmt.Fprintln(os.Stderr, "proctree shepherd: not the leader of its own session; doing nothing")
		return 126
	}
	if len(os.Args) < 3 {
		fmt.Fprintln(os.Stderr, "proctree shepherd: no command")
		return 127
	}
	child := &exec.Cmd{Path: os.Args[1], Args: os.Args[2:], Stdin: os.Stdin, Stdout: os.Stdout, Stderr: os.Stderr}
	for _, kv := range os.Environ() {
		if !strings.HasPrefix(kv, shepherdEnv+"=") && !strings.HasPrefix(kv, shepherdTraceEnv+"=") {
			child.Env = append(child.Env, kv)
		}
	}
	guard := os.NewFile(guardFD, "proctree-guard")
	sigs := make(chan os.Signal, 4)
	signal.Notify(sigs, syscall.SIGINT, syscall.SIGTERM, syscall.SIGHUP, syscall.SIGQUIT)
	if err := child.Start(); err != nil {
		fmt.Fprintf(os.Stderr, "proctree shepherd: %v\n", err)
		return 127
	}
	go func() {
		// Only end of file is the harness gone: its write end closed. A
		// read error is not, and leaves the group alone.
		buf := make([]byte, 64)
		for {
			_, err := guard.Read(buf)
			if err == nil {
				continue
			}
			if errors.Is(err, io.EOF) && mode != "noguard" {
				_ = syscall.Kill(0, syscall.SIGKILL) // this process's own group
			}
			return
		}
	}()
	// Signals go to the child only while it is unreaped: forwarding stops,
	// and has stopped, before the reap.
	var fwd sync.Mutex
	forwarding := true
	go func() {
		for s := range sigs {
			fwd.Lock()
			if forwarding {
				trace("forward")
				_ = child.Process.Signal(s)
			}
			fwd.Unlock()
		}
	}()
	waitExit(child.Process.Pid)
	trace("exited")
	// Do not signal.Stop(sigs): that gives the signals back to their
	// default action, and a signal arriving from here to the end would kill
	// the shepherd before it reaps the child and before it exits with the
	// child's status. The goroutine above keeps draining the channel and
	// drops what arrives once forwarding is off.
	fwd.Lock()
	forwarding = false
	fwd.Unlock()
	trace("stopped")
	err := child.Wait()
	trace("reaped")
	var exit *exec.ExitError
	if !errors.As(err, &exit) {
		if err != nil {
			fmt.Fprintf(os.Stderr, "proctree shepherd: %v\n", err)
			return 127
		}
		return 0
	}
	ws, ok := exit.Sys().(syscall.WaitStatus)
	if ok && ws.Signaled() {
		signal.Reset(ws.Signal())
		_ = syscall.Kill(pid, ws.Signal())
		return 128 + int(ws.Signal())
	}
	return exit.ExitCode()
}

// WatchExit returns a channel closed when the child pid of this process
// has exited. It does not reap the child, so until the caller reaps it
// the pid stays the child's and may be signalled.
func WatchExit(pid int) <-chan struct{} {
	done := make(chan struct{})
	go func() {
		waitExit(pid)
		close(done)
	}()
	return done
}

// Process is one live process of a tree.
type Process struct {
	PID     int
	Command string // arguments only, never the environment
}

func (p Process) String() string { return fmt.Sprintf("%d %s", p.PID, p.Command) }

// markOf returns the TreeEnv value of a process, "" if it has none or its
// environment cannot be read. It is fixed from the process's start (it
// inherits it), so the answer is kept for that process.
func markOf(id ident) string {
	envMu.Lock()
	defer envMu.Unlock()
	if v, ok := envCache[id]; ok {
		return v
	}
	v := ""
	if _, env, ok := readProcArgs(id.pid); ok {
		for _, kv := range env {
			if m, ok := strings.CutPrefix(kv, TreeEnv+"="); ok {
				v = m
				break
			}
		}
	}
	if info, ok := infoOf(id.pid); ok && info.start == id.start {
		envCache[id] = v
		return v
	}
	return "" // the pid changed hands during the read
}

// marked lists this user's live processes, started since this harness,
// whose TreeEnv contains needle.
func marked(needle string) ([]Process, error) {
	snap, err := snapshot()
	if err != nil {
		return nil, err
	}
	var out []Process
	for _, info := range snap {
		if info.pid == self.pid || info.zombie || info.uid != myUID || info.start < self.start {
			continue
		}
		if !strings.Contains(markOf(info.ident), needle) {
			continue
		}
		cmd := "?"
		if argv, _, ok := readProcArgs(info.pid); ok && len(argv) > 0 {
			cmd = strings.Join(argv, " ")
		}
		out = append(out, Process{PID: info.pid, Command: cmd})
	}
	sort.Slice(out, func(i, j int) bool { return out[i].PID < out[j].PID })
	return out, nil
}

// Survivors waits up to within for every process carrying this harness's
// mark to be gone, and returns the ones that are not. A harness calls it
// when its work is done and fails if it returns any: each would have
// outlived it. It finds and names them; it signals nothing.
func Survivors(within time.Duration) []Process {
	if token == "" {
		return nil
	}
	deadline := time.Now().Add(within)
	for {
		left, err := marked(token + ".")
		if err != nil {
			return []Process{{Command: "proctree: cannot list processes: " + err.Error()}}
		}
		if len(left) == 0 || time.Now().After(deadline) {
			return left
		}
		time.Sleep(200 * time.Millisecond)
	}
}

// EndWithHarness makes this process, a client some harness started, exit
// when that harness is gone: its pid has no process, a zombie, or a
// process with another start time. It does nothing in a process no harness
// started.
func EndWithHarness() {
	pid, err := strconv.Atoi(os.Getenv(HarnessPIDEnv))
	if err != nil || pid <= 1 {
		return
	}
	start, _ := strconv.ParseInt(os.Getenv(HarnessStartEnv), 10, 64)
	go func() {
		for {
			info, ok := infoOf(pid)
			if !ok || info.zombie || (start != 0 && info.start != start) {
				fmt.Fprintf(os.Stderr, "ERROR the harness (pid %d) is gone\n", pid)
				os.Exit(HarnessGoneExit)
			}
			time.Sleep(harnessPoll)
		}
	}()
}
