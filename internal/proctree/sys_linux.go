// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build linux

package proctree

import (
	"bytes"
	"errors"
	"os"
	"strconv"
	"strings"
	"syscall"

	"golang.org/x/sys/unix"
)

// statOf parses /proc/<pid>/stat; the fields after the command, which is
// in parentheses and may hold anything, start with the state (field 3).
func statOf(pid int) (procInfo, bool) {
	b, err := os.ReadFile("/proc/" + strconv.Itoa(pid) + "/stat")
	if err != nil {
		return procInfo{}, false
	}
	i := bytes.LastIndexByte(b, ')')
	if i < 0 {
		return procInfo{}, false
	}
	f := strings.Fields(string(b[i+1:]))
	const startField = 22 - 3 // starttime, counted from the state
	if len(f) <= startField {
		return procInfo{}, false
	}
	ppid, _ := strconv.Atoi(f[1])
	pgid, _ := strconv.Atoi(f[2])
	start, _ := strconv.ParseInt(f[startField], 10, 64)
	uid := -1
	if st, err := os.Stat("/proc/" + strconv.Itoa(pid)); err == nil {
		uid = int(st.Sys().(*syscall.Stat_t).Uid)
	}
	return procInfo{ident: ident{pid: pid, start: start}, ppid: ppid, pgid: pgid, uid: uid, zombie: f[0] == "Z"}, true
}

func snapshot() (map[int]procInfo, error) {
	entries, err := os.ReadDir("/proc")
	if err != nil {
		return nil, err
	}
	m := make(map[int]procInfo, len(entries))
	for _, e := range entries {
		pid, err := strconv.Atoi(e.Name())
		if err != nil {
			continue
		}
		if info, ok := statOf(pid); ok {
			m[pid] = info
		}
	}
	return m, nil
}

func infoOf(pid int) (procInfo, bool) { return statOf(pid) }

func splitNul(b []byte) []string {
	var out []string
	for _, s := range bytes.Split(bytes.TrimRight(b, "\x00"), []byte{0}) {
		if len(s) > 0 {
			out = append(out, string(s))
		}
	}
	return out
}

func readProcArgs(pid int) (argv, env []string, ok bool) {
	dir := "/proc/" + strconv.Itoa(pid) + "/"
	cmdline, err := os.ReadFile(dir + "cmdline")
	if err != nil {
		return nil, nil, false
	}
	environ, err := os.ReadFile(dir + "environ")
	if err != nil {
		return splitNul(cmdline), nil, true
	}
	return splitNul(cmdline), splitNul(environ), true
}

// signalSame signals the process id names through a pidfd: the pidfd
// pins one process, its start time is checked after it is opened, and a
// process that has ended since cannot be signalled through it.
func signalSame(id ident, sig syscall.Signal) bool {
	fd, err := unix.PidfdOpen(id.pid, 0)
	if err != nil {
		return false
	}
	defer unix.Close(fd)
	info, ok := statOf(id.pid)
	if !ok || info.zombie || info.start != id.start {
		return false
	}
	return unix.PidfdSendSignal(fd, unix.Signal(sig), nil, 0) == nil
}

// waitExit returns when the child pid has exited, without reaping it.
func waitExit(pid int) {
	for {
		var info unix.Siginfo
		err := unix.Waitid(unix.P_PID, pid, &info, unix.WEXITED|unix.WNOWAIT, nil)
		if !errors.Is(err, unix.EINTR) {
			return
		}
	}
}
