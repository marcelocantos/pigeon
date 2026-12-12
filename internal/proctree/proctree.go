// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build unix

// Package proctree starts the processes a test harness runs (relays, SDK
// clients and the wrappers that launch them) so that none outlives the
// harness, however the harness ends (🎯T100).
//
// Three things end a tree, each on its own:
//
//   - Kill and KillTree, for the harness that is still running. Each
//     process is the leader of its own process group, so the group goes
//     with it. KillTree also finds descendants that left the group (the
//     Gradle wrapper's daemon starts its own) by the mark below.
//   - A watchdog, for the harness that was killed. It is a shell that
//     holds the read end of a pipe whose only write end is this process:
//     when this process ends, by exit, panic, test timeout or SIGKILL, the
//     kernel closes the pipe and the watchdog kills every marked process.
//   - The clients themselves, for the watchdog that was killed too: every
//     process is told the harness's pid (HarnessPIDEnv) and a client exits
//     when that process is gone (EndWithHarness here; the TypeScript,
//     Kotlin, Swift and C clients each have the same check).
//
// The mark is an environment variable (TreeEnv), inherited by every
// descendant whatever it does to its process group or session. Processes
// are found by it through ps (or /proc). macOS hides the environment of
// its own system binaries (/bin/sh, /bin/sleep), so a tree made only of
// those is reached by its process group alone; node, java and the binaries
// this repository builds are all visible.
package proctree

import (
	"bytes"
	"crypto/rand"
	"encoding/hex"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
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
	// TreeEnv marks every process of a tree: one "<harness token>.<n>."
	// per harness between the outermost one and the process.
	TreeEnv = "PIGEON_PROCTREE"
	// NoWatchdogEnv set to 1 starts no watchdog. Only the test that shows
	// the clients end on their own sets it.
	NoWatchdogEnv = "PIGEON_PROCTREE_NO_WATCHDOG"
)

// watchdogScript waits for its stdin to end, which is the end of the
// harness, and then kills every process whose environment carries the
// harness's token ($1), until a pass finds none.
const watchdogScript = `trap '' TERM INT HUP
read -r _
n=0
while [ "$n" -lt 25 ]; do
  if [ -r /proc/self/environ ]; then
    pids=$(grep -la -e "PIGEON_PROCTREE=[^=]*$1" /proc/[0-9]*/environ 2>/dev/null | cut -d/ -f3)
  else
    pids=$(ps axeww -o pid=,command= | grep -e "[P]IGEON_PROCTREE=[^ ]*$1" | awk '{print $1}')
  fi
  [ -z "$pids" ] && exit 0
  kill -s KILL $pids 2>/dev/null
  n=$((n+1))
  sleep 0.2
done
`

var (
	setup    sync.Once
	setupErr error
	token    string   // this harness's; empty until the first Start
	pipeEnd  *os.File // the watchdog's pipe: open for as long as this process lives
	nodes    atomic.Uint64
)

func setUp() {
	raw := make([]byte, 8)
	if _, err := rand.Read(raw); err != nil {
		setupErr = err
		return
	}
	tok := "pt" + hex.EncodeToString(raw)
	if os.Getenv(NoWatchdogEnv) != "1" {
		r, w, err := os.Pipe()
		if err != nil {
			setupErr = err
			return
		}
		wd := exec.Command("/bin/sh", "-c", watchdogScript, "proctree-watchdog", tok+".")
		wd.Stdin = r
		// Its own session: a signal to the harness's process group or
		// terminal does not reach it.
		wd.SysProcAttr = &syscall.SysProcAttr{Setsid: true}
		if err := wd.Start(); err != nil {
			setupErr = fmt.Errorf("proctree: start the watchdog: %w", err)
			return
		}
		_ = r.Close()
		pipeEnd = w
		go func() { _ = wd.Wait() }()
	}
	token = tok
}

// Proc is a started process and everything it starts.
type Proc struct {
	Cmd    *exec.Cmd
	node   string
	exited chan struct{}
	err    error
}

// Start starts cmd as the leader of a new process group, marked as part of
// this harness's tree. cmd.Env, or this process's environment when it is
// nil, gains HarnessPIDEnv and TreeEnv.
func Start(cmd *exec.Cmd) (*Proc, error) {
	setup.Do(setUp)
	if setupErr != nil {
		return nil, setupErr
	}
	p := &Proc{Cmd: cmd, node: fmt.Sprintf("%s.%d.", token, nodes.Add(1)), exited: make(chan struct{})}
	env := cmd.Env
	if env == nil {
		env = os.Environ()
	}
	outer := ""
	marked := make([]string, 0, len(env)+2)
	for _, kv := range env {
		if v, ok := strings.CutPrefix(kv, TreeEnv+"="); ok {
			outer = v
			continue
		}
		if strings.HasPrefix(kv, HarnessPIDEnv+"=") {
			continue
		}
		marked = append(marked, kv)
	}
	cmd.Env = append(marked, HarnessPIDEnv+"="+strconv.Itoa(os.Getpid()), TreeEnv+"="+outer+p.node)
	if cmd.SysProcAttr == nil {
		cmd.SysProcAttr = &syscall.SysProcAttr{}
	}
	cmd.SysProcAttr.Setpgid = true
	if err := cmd.Start(); err != nil {
		return nil, err
	}
	go func() {
		p.err = cmd.Wait()
		close(p.exited)
	}()
	return p, nil
}

// Exited is closed when the process itself (not its descendants) has
// ended and been waited for.
func (p *Proc) Exited() <-chan struct{} { return p.exited }

// Wait waits for the process itself and returns what exec.Cmd.Wait did.
func (p *Proc) Wait() error {
	<-p.exited
	return p.err
}

// Kill kills the process's group and waits for the process. It is enough
// for a binary that starts nothing, or nothing that leaves its group.
func (p *Proc) Kill() {
	_ = syscall.Kill(-p.Cmd.Process.Pid, syscall.SIGKILL)
	<-p.exited
}

// KillTree kills the process's group and every marked descendant,
// wherever it went, and waits for the process. Use it for wrappers (npx,
// gradlew).
func (p *Proc) KillTree() {
	p.Kill()
	killAll(p.node)
}

// Tree lists the live marked processes of this tree, the process itself
// included.
func (p *Proc) Tree() ([]Process, error) { return find(p.node) }

// Process is one live process of a tree.
type Process struct {
	PID     int
	Command string // arguments only, never the environment
}

func (p Process) String() string { return fmt.Sprintf("%d %s", p.PID, p.Command) }

// Survivors waits up to within for every process this harness started,
// and every marked descendant, to be gone, and returns the ones that are
// not. A harness calls it when its work is done: a process still alive
// then would have outlived it.
func Survivors(within time.Duration) []Process {
	if token == "" {
		return nil
	}
	deadline := time.Now().Add(within)
	for {
		left, err := find(token + ".")
		if err != nil {
			return []Process{{Command: "proctree: cannot list processes: " + err.Error()}}
		}
		if len(left) == 0 || time.Now().After(deadline) {
			return left
		}
		time.Sleep(200 * time.Millisecond)
	}
}

// KillSurvivors kills every marked process of this harness.
func KillSurvivors() {
	if token != "" {
		killAll(token + ".")
	}
}

func killAll(needle string) {
	for range 25 {
		left, err := find(needle)
		if err != nil || len(left) == 0 {
			return
		}
		for _, p := range left {
			_ = syscall.Kill(p.PID, syscall.SIGKILL)
		}
		time.Sleep(100 * time.Millisecond)
	}
}

// find lists the live processes, other than this one, whose TreeEnv
// contains needle.
func find(needle string) ([]Process, error) {
	var pids []int
	if environs, _ := filepath.Glob("/proc/[0-9]*/environ"); len(environs) > 0 {
		for _, path := range environs {
			b, err := os.ReadFile(path)
			if err != nil {
				continue // gone, or another user's
			}
			for _, kv := range bytes.Split(b, []byte{0}) {
				if v, ok := bytes.CutPrefix(kv, []byte(TreeEnv+"=")); ok && bytes.Contains(v, []byte(needle)) {
					pid, _ := strconv.Atoi(filepath.Base(filepath.Dir(path)))
					pids = append(pids, pid)
				}
			}
		}
	} else {
		// "e" adds each process's environment to its command.
		out, err := exec.Command("ps", "axeww", "-o", "pid=,command=").Output()
		if err != nil {
			return nil, fmt.Errorf("ps: %w", err)
		}
		for _, line := range strings.Split(string(out), "\n") {
			pidText, rest, _ := strings.Cut(strings.TrimLeft(line, " "), " ")
			for _, word := range strings.Fields(rest) {
				if v, ok := strings.CutPrefix(word, TreeEnv+"="); ok && strings.Contains(v, needle) {
					pid, _ := strconv.Atoi(pidText)
					pids = append(pids, pid)
					break
				}
			}
		}
	}
	var found []Process
	for _, pid := range pids {
		if pid <= 0 || pid == os.Getpid() {
			continue
		}
		// The command is read again without the environment, which holds
		// secrets a test log must not.
		out, err := exec.Command("ps", "-o", "command=", "-p", strconv.Itoa(pid)).Output()
		if err != nil {
			continue // ended since
		}
		found = append(found, Process{PID: pid, Command: strings.TrimSpace(string(out))})
	}
	return found, nil
}

// harnessPoll is how often a client looks for its harness.
const harnessPoll = time.Second

// HarnessGoneExit is the exit status of a client that ended because its
// harness was gone.
const HarnessGoneExit = 3

// EndWithHarness makes this process, a client some harness started, exit
// when that harness is gone. It does nothing in a process no harness
// started.
func EndWithHarness() {
	pid, err := strconv.Atoi(os.Getenv(HarnessPIDEnv))
	if err != nil || pid <= 1 {
		return
	}
	go func() {
		for {
			if err := syscall.Kill(pid, 0); err == syscall.ESRCH {
				fmt.Fprintf(os.Stderr, "ERROR the harness (pid %d) is gone\n", pid)
				os.Exit(HarnessGoneExit)
			}
			time.Sleep(harnessPoll)
		}
	}()
}
