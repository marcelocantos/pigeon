// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build darwin || linux

// Package proctree starts the processes a test harness runs (relays, SDK
// clients and the wrappers that launch them) so that none outlives the
// harness, however the harness ends, and so that ending them never
// signals a process that is not the harness's own (🎯T100).
//
// What is the harness's own. A process belongs to a tree when, at the
// moment it is seen, one of these holds:
//
//   - it is a leader this package started, or a member of that leader's
//     process group while the leader is not yet reaped (an unreaped
//     leader, live or zombie, keeps its pid and so its group id from
//     being reused);
//   - its parent belongs to the tree and it started no earlier than that
//     parent (ancestry; this reaches a descendant that left the group and
//     cleared its environment);
//   - its environment carries this harness's random token under TreeEnv
//     (this reaches a descendant that left the group and whose parent
//     has since gone). macOS hides the environment of its own platform
//     binaries, which ancestry and the group still reach.
//
// A process is identified by its pid together with its start time, and
// every signal but a group signal is sent only after that pair is read
// again (on Linux through a pidfd, which pins the process). A group is
// signalled only while its leader is unreaped. A Gradle daemon or any
// other process this harness did not start meets none of the conditions
// above, so it is never signalled, whoever else is using it.
//
// Three things end a tree, each on its own:
//
//   - Kill and KillTree, for the harness that is still running. KillTree
//     stops every process of the tree (SIGSTOP), looks again until no new
//     one appears, and only then kills them, so a dying process cannot
//     leave a child behind.
//   - A watchdog, for the harness that was killed: this binary run again
//     (see init), holding the read end of a pipe whose only write end is
//     the harness. The harness tells it each leader it starts and reaps;
//     the watchdog follows each tree the same way, and when the pipe
//     closes (the harness ended by exit, panic, test timeout or SIGKILL)
//     it ends every tree.
//   - The clients themselves, for the watchdog that was killed too: every
//     process is told the harness's pid and start time (HarnessPIDEnv,
//     HarnessStartEnv) and exits when that process is gone (EndWithHarness
//     here; the TypeScript, Kotlin, Swift and C clients check the pid and
//     their run directory).
package proctree

import (
	"bufio"
	"crypto/rand"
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
	// NoWatchdogEnv set to 1 starts no watchdog. Only the tests that show
	// the processes end on their own set it.
	NoWatchdogEnv = "PIGEON_PROCTREE_NO_WATCHDOG"
	// HarnessGoneExit is the exit status of a client that ended because
	// its harness was gone.
	HarnessGoneExit = 3

	watchdogEnv      = "PIGEON_PROCTREE_WATCHDOG"
	watchdogStartEnv = "PIGEON_PROCTREE_WATCHDOG_START"
)

const (
	// trackEvery is how often the harness and the watchdog look for new
	// members of their trees.
	trackEvery = 250 * time.Millisecond
	// harnessPoll is how often a client looks for its harness.
	harnessPoll = time.Second
	// freezeRounds bounds the look-again loop of a freeze.
	freezeRounds = 20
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

	self         ident  // this process
	myUID        int    // only this user's processes are read for the marker
	token        string // this harness's; empty until the first Start
	watchdogPID  int
	nodes        atomic.Uint64
	watchdogPipe *os.File // nil without a watchdog

	mu       sync.Mutex // guards procs, envCache and every Proc's known
	procs    []*Proc
	envCache = map[ident]string{} // TreeEnv of a process, "" for none or unreadable
)

func init() {
	if tok := os.Getenv(watchdogEnv); tok != "" {
		runWatchdog(tok)
		os.Exit(0)
	}
}

func setUp() {
	info, ok := infoOf(os.Getpid())
	if !ok {
		setupErr = fmt.Errorf("proctree: cannot read this process")
		return
	}
	self, myUID = info.ident, os.Getuid()
	raw := make([]byte, 8)
	if _, err := io.ReadFull(rand.Reader, raw); err != nil {
		setupErr = err
		return
	}
	tok := fmt.Sprintf("pt%x", raw)
	if os.Getenv(NoWatchdogEnv) != "1" {
		exe, err := os.Executable()
		if err != nil {
			setupErr = fmt.Errorf("proctree: find this binary for the watchdog: %w", err)
			return
		}
		r, w, err := os.Pipe()
		if err != nil {
			setupErr = err
			return
		}
		wd := exec.Command(exe)
		wd.Env = append(withoutTreeVars(os.Environ()), watchdogEnv+"="+tok, watchdogStartEnv+"="+strconv.FormatInt(self.start, 10))
		wd.Stdin = r
		// Its own session: a signal to the harness's process group or
		// terminal does not reach it.
		wd.SysProcAttr = &syscall.SysProcAttr{Setsid: true}
		if err := wd.Start(); err != nil {
			setupErr = fmt.Errorf("proctree: start the watchdog: %w", err)
			return
		}
		_ = r.Close()
		watchdogPipe, watchdogPID = w, wd.Process.Pid
		go func() { _ = wd.Wait() }()
	}
	token = tok
	go track()
}

// withoutTreeVars drops this package's variables from an environment
// (TreeEnv is kept: a tree started inside a tree carries both marks).
func withoutTreeVars(env []string) []string {
	out := make([]string, 0, len(env))
	for _, kv := range env {
		if strings.HasPrefix(kv, HarnessPIDEnv+"=") || strings.HasPrefix(kv, HarnessStartEnv+"=") ||
			strings.HasPrefix(kv, watchdogEnv+"=") || strings.HasPrefix(kv, watchdogStartEnv+"=") {
			continue
		}
		out = append(out, kv)
	}
	return out
}

func tellWatchdog(kind string, id ident) {
	mu.Lock()
	defer mu.Unlock()
	if watchdogPipe != nil {
		_, _ = fmt.Fprintf(watchdogPipe, "%s %d %d\n", kind, id.pid, id.start)
	}
}

// Proc is a started process and everything it starts.
type Proc struct {
	Cmd     *exec.Cmd
	node    string
	leader  ident
	exited  chan struct{} // the leader has exited; it may not be reaped yet
	life    sync.Mutex    // held across every group signal and the reap
	reaped  atomic.Bool   // set before the reap; no group signal after it
	waitErr error
	known   map[ident]bool // members seen so far, under mu
}

// Start starts cmd as the leader of a new process group, marked as part of
// this harness's tree. cmd.Env, or this process's environment when it is
// nil, gains HarnessPIDEnv, HarnessStartEnv and TreeEnv.
func Start(cmd *exec.Cmd) (*Proc, error) {
	setup.Do(setUp)
	if setupErr != nil {
		return nil, setupErr
	}
	p := &Proc{Cmd: cmd, node: fmt.Sprintf("%s.%d.", token, nodes.Add(1)), exited: make(chan struct{}), known: map[ident]bool{}}
	env := cmd.Env
	if env == nil {
		env = os.Environ()
	}
	outer := ""
	marked := make([]string, 0, len(env)+3)
	for _, kv := range withoutTreeVars(env) {
		if v, ok := strings.CutPrefix(kv, TreeEnv+"="); ok {
			outer = v
			continue
		}
		marked = append(marked, kv)
	}
	cmd.Env = append(marked,
		HarnessPIDEnv+"="+strconv.Itoa(self.pid),
		HarnessStartEnv+"="+strconv.FormatInt(self.start, 10),
		TreeEnv+"="+outer+p.node)
	if cmd.SysProcAttr == nil {
		cmd.SysProcAttr = &syscall.SysProcAttr{}
	}
	cmd.SysProcAttr.Setpgid = true
	if err := cmd.Start(); err != nil {
		return nil, err
	}
	// Not reaped, so the pid is still this child's, live or zombie.
	pid := cmd.Process.Pid
	info, _ := infoOf(pid)
	p.leader = ident{pid: pid, start: info.start}
	go func() {
		waitExit(pid)
		close(p.exited)
	}()
	tellWatchdog("L", p.leader)
	mu.Lock()
	procs = append(procs, p)
	mu.Unlock()
	return p, nil
}

// Exited is closed when the process itself (not its descendants) has
// ended. It is not reaped until Wait, Kill or KillTree.
func (p *Proc) Exited() <-chan struct{} { return p.exited }

// Wait waits for the process itself, reaps it, and returns what
// exec.Cmd.Wait did. Its descendants are left to Kill or KillTree.
func (p *Proc) Wait() error {
	<-p.exited
	p.reap()
	return p.waitErr
}

// Kill kills the process's group, if the process is not yet reaped, and
// reaps it. It is enough for a binary that starts nothing, or nothing that
// leaves its group.
func (p *Proc) Kill() {
	p.life.Lock()
	if !p.reaped.Load() {
		_ = killGroup(p.leader.pid, syscall.SIGKILL)
	}
	p.life.Unlock()
	<-p.exited
	p.reap()
}

// KillTree stops and then kills the process's group, if the process is
// not yet reaped, and every other process of its tree, and reaps it. Use
// it for wrappers (npx, gradlew).
func (p *Proc) KillTree() {
	gather := func(snap map[int]procInfo) map[int]procInfo { return p.gather(snap, true) }
	p.life.Lock()
	if !p.reaped.Load() {
		_ = killGroup(p.leader.pid, syscall.SIGSTOP)
	}
	tree := freeze(gather)
	if !p.reaped.Load() {
		_ = killGroup(p.leader.pid, syscall.SIGKILL)
	}
	for _, id := range tree {
		signalSame(id, syscall.SIGKILL)
	}
	p.life.Unlock()
	<-p.exited
	p.reap()
	killUntilGone(gather, 2*time.Second)
}

// reap reaps the exited leader, once. Its group's members are recorded
// first, while the group id is still the leader's.
func (p *Proc) reap() {
	p.life.Lock()
	defer p.life.Unlock()
	if p.reaped.Load() {
		return
	}
	if snap, err := snapshot(); err == nil {
		p.gather(snap, false)
	}
	p.reaped.Store(true)
	p.waitErr = p.Cmd.Wait()
	tellWatchdog("R", p.leader)
}

// gather returns the live members of p's tree in snap, a snapshot taken
// just before the call, and records them. With marker, it also reads the
// environment of this user's processes started since the harness.
func (p *Proc) gather(snap map[int]procInfo, marker bool) map[int]procInfo {
	usePgid := !p.reaped.Load() // after the snapshot: see the package comment
	mu.Lock()
	defer mu.Unlock()
	needle := ""
	if marker {
		needle = p.node
	}
	tree := gatherTree(snap, []leaderRef{{p.leader, usePgid}}, p.known, needle, self.start, excluded())
	for _, info := range tree {
		p.known[info.ident] = true
	}
	return tree
}

func excluded() map[int]bool { return map[int]bool{self.pid: true, watchdogPID: true} }

type leaderRef struct {
	id      ident
	usePgid bool // its group id is still its own
}

// gatherTree is the tree rule of the package comment, applied to snap.
// envCache is read and written: the caller holds mu (the watchdog has no
// other goroutine using it).
func gatherTree(snap map[int]procInfo, leaders []leaderRef, known map[ident]bool, needle string, since int64, skip map[int]bool) map[int]procInfo {
	tree := map[int]procInfo{}
	add := func(info procInfo) {
		if !info.zombie && !skip[info.pid] {
			tree[info.pid] = info
		}
	}
	same := func(id ident) (procInfo, bool) {
		info, ok := snap[id.pid]
		return info, ok && info.start == id.start
	}
	groups := map[int]bool{}
	for _, l := range leaders {
		if info, ok := same(l.id); ok {
			add(info)
			if l.usePgid {
				groups[l.id.pid] = true
			}
		}
	}
	for id := range known {
		if info, ok := same(id); ok {
			add(info)
		}
	}
	for _, info := range snap {
		if groups[info.pgid] {
			add(info)
		} else if needle != "" && info.uid == myUID && info.start >= since && !info.zombie && strings.Contains(markOf(info.ident), needle) {
			add(info)
		}
	}
	for grew := true; grew; {
		grew = false
		for _, info := range snap {
			if _, in := tree[info.pid]; in || info.zombie || skip[info.pid] {
				continue
			}
			if parent, ok := tree[info.ppid]; ok && info.ppid > 1 && info.start >= parent.start {
				tree[info.pid] = info
				grew = true
			}
		}
	}
	return tree
}

// markOf returns the TreeEnv value of a process, "" if it has none or its
// environment cannot be read. A process's own TreeEnv is fixed from its
// start (it inherits it), so the answer is kept.
func markOf(id ident) string {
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
	// The read may have reached a process that took the pid since the
	// snapshot: keep the answer only for the process that still has it.
	if info, ok := infoOf(id.pid); ok && info.start == id.start {
		envCache[id] = v
		return v
	}
	return ""
}

// freeze stops every process gather finds, looking again until no new one
// appears, and returns them. A stopped process cannot start another.
func freeze(gather func(map[int]procInfo) map[int]procInfo) []ident {
	seen := map[ident]bool{}
	for range freezeRounds {
		snap, err := snapshot()
		if err != nil {
			break
		}
		fresh := 0
		for _, info := range gather(snap) {
			if !seen[info.ident] {
				seen[info.ident] = true
				signalSame(info.ident, syscall.SIGSTOP)
				fresh++
			}
		}
		if fresh == 0 {
			break
		}
	}
	out := make([]ident, 0, len(seen))
	for id := range seen {
		out = append(out, id)
	}
	return out
}

// killUntilGone kills what gather finds until it finds nothing or within
// has passed, and returns what is left.
func killUntilGone(gather func(map[int]procInfo) map[int]procInfo, within time.Duration) map[int]procInfo {
	deadline := time.Now().Add(within)
	for {
		snap, err := snapshot()
		if err != nil {
			return nil
		}
		left := gather(snap)
		if len(left) == 0 || time.Now().After(deadline) {
			return left
		}
		for _, info := range left {
			signalSame(info.ident, syscall.SIGSTOP)
		}
		for _, info := range left {
			signalSame(info.ident, syscall.SIGKILL)
		}
		time.Sleep(50 * time.Millisecond)
	}
}

// track records new members of every tree while the harness runs, so a
// descendant whose parent ends is still known by its own identity.
func track() {
	for {
		time.Sleep(trackEvery)
		snap, err := snapshot()
		if err != nil {
			continue
		}
		mu.Lock()
		all := append([]*Proc(nil), procs...)
		mu.Unlock()
		for _, p := range all {
			p.gather(snap, false)
		}
	}
}

// gatherAll is every tree of this harness, and every process carrying its
// token.
func gatherAll(snap map[int]procInfo) map[int]procInfo {
	mu.Lock()
	all := append([]*Proc(nil), procs...)
	mu.Unlock()
	out := map[int]procInfo{}
	for _, p := range all {
		for pid, info := range p.gather(snap, false) {
			out[pid] = info
		}
	}
	mu.Lock()
	for pid, info := range gatherTree(snap, nil, nil, token+".", self.start, excluded()) {
		out[pid] = info
	}
	mu.Unlock()
	return out
}

// Tree lists the live processes of this tree, the process itself
// included.
func (p *Proc) Tree() ([]Process, error) {
	snap, err := snapshot()
	if err != nil {
		return nil, err
	}
	return describe(p.gather(snap, true)), nil
}

// Process is one live process of a tree.
type Process struct {
	PID     int
	Command string // arguments only, never the environment
}

func (p Process) String() string { return fmt.Sprintf("%d %s", p.PID, p.Command) }

func describe(tree map[int]procInfo) []Process {
	out := make([]Process, 0, len(tree))
	for pid := range tree {
		cmd := "?"
		if argv, _, ok := readProcArgs(pid); ok && len(argv) > 0 {
			cmd = strings.Join(argv, " ")
		}
		out = append(out, Process{PID: pid, Command: cmd})
	}
	sort.Slice(out, func(i, j int) bool { return out[i].PID < out[j].PID })
	return out
}

// Survivors waits up to within for every process this harness started,
// and every member of their trees, to be gone, and returns the ones that
// are not. A harness calls it when its work is done: a process still
// alive then would have outlived it.
func Survivors(within time.Duration) []Process {
	if token == "" {
		return nil
	}
	deadline := time.Now().Add(within)
	for {
		snap, err := snapshot()
		if err != nil {
			return []Process{{Command: "proctree: cannot list processes: " + err.Error()}}
		}
		left := gatherAll(snap)
		if len(left) == 0 || time.Now().After(deadline) {
			return describe(left)
		}
		time.Sleep(200 * time.Millisecond)
	}
}

// KillSurvivors stops and kills every member of this harness's trees.
func KillSurvivors() {
	if token == "" {
		return
	}
	for _, id := range freeze(gatherAll) {
		signalSame(id, syscall.SIGKILL)
	}
	killUntilGone(gatherAll, 2*time.Second)
}

// runWatchdog is the watchdog process: it follows the trees of the
// leaders the harness names on stdin and ends them when stdin ends.
func runWatchdog(tok string) {
	signal.Ignore(syscall.SIGTERM, syscall.SIGINT, syscall.SIGHUP)
	myUID = os.Getuid()
	since, _ := strconv.ParseInt(os.Getenv(watchdogStartEnv), 10, 64)
	skip := map[int]bool{os.Getpid(): true, os.Getppid(): true}
	type leaderState struct{ reaped bool }
	var lmu sync.Mutex
	leaders := map[ident]*leaderState{}
	known := map[ident]bool{}
	done := make(chan struct{})
	go func() {
		sc := bufio.NewScanner(os.Stdin)
		for sc.Scan() {
			var kind string
			var id ident
			if _, err := fmt.Sscanf(sc.Text(), "%s %d %d", &kind, &id.pid, &id.start); err != nil {
				continue
			}
			lmu.Lock()
			switch kind {
			case "L":
				leaders[id] = &leaderState{}
			case "R":
				if l := leaders[id]; l != nil {
					l.reaped = true
				}
			}
			lmu.Unlock()
		}
		close(done)
	}()
	gather := func(needle string) func(map[int]procInfo) map[int]procInfo {
		return func(snap map[int]procInfo) map[int]procInfo {
			lmu.Lock()
			refs := make([]leaderRef, 0, len(leaders))
			for id, l := range leaders {
				// Its group id is its own while it holds its pid: the
				// snapshot shows it with its own start time.
				info, ok := snap[id.pid]
				refs = append(refs, leaderRef{id, !l.reaped && ok && info.start == id.start})
			}
			lmu.Unlock()
			tree := gatherTree(snap, refs, known, needle, since, skip)
			for _, info := range tree {
				known[info.ident] = true
			}
			return tree
		}
	}
	tick := time.NewTicker(trackEvery)
	defer tick.Stop()
	for {
		select {
		case <-tick.C:
			if snap, err := snapshot(); err == nil {
				gather("")(snap)
			}
			continue
		case <-done:
		}
		break
	}
	all := gather(tok + ".")
	for _, id := range freeze(all) {
		signalSame(id, syscall.SIGKILL)
	}
	killUntilGone(all, 5*time.Second)
}

// EndWithHarness makes this process, a client some harness started, exit
// when that harness is gone: its pid has no process, a zombie, or a
// process with another start time. It does nothing in a process no
// harness started.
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
