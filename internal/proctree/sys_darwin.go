// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build darwin

package proctree

import (
	"bytes"
	"encoding/binary"
	"errors"
	"syscall"

	"golang.org/x/sys/unix"
)

// zombieStat is SZOMB, a kinfo_proc p_stat.
const zombieStat = 5

func infoFrom(k *unix.KinfoProc) procInfo {
	tv := k.Proc.P_starttime
	return procInfo{
		ident:  ident{pid: int(k.Proc.P_pid), start: tv.Sec*1_000_000 + int64(tv.Usec)},
		ppid:   int(k.Eproc.Ppid),
		pgid:   int(k.Eproc.Pgid),
		uid:    int(k.Eproc.Ucred.Uid),
		zombie: k.Proc.P_stat == zombieStat,
	}
}

// snapshot lists every process, zombies included, by pid.
func snapshot() (map[int]procInfo, error) {
	all, err := unix.SysctlKinfoProcSlice("kern.proc.all")
	if err != nil {
		return nil, err
	}
	m := make(map[int]procInfo, len(all))
	for i := range all {
		if info := infoFrom(&all[i]); info.pid > 0 {
			m[info.pid] = info
		}
	}
	return m, nil
}

// infoOf reads one process, a zombie included; false if there is none.
func infoOf(pid int) (procInfo, bool) {
	k, err := unix.SysctlKinfoProc("kern.proc.pid", pid)
	if err != nil || int(k.Proc.P_pid) != pid {
		return procInfo{}, false
	}
	return infoFrom(k), true
}

// readProcArgs returns a process's arguments and environment as the
// kernel holds them (kern.procargs2: argc, the executable path, padding,
// argv, envp), never confusing one with the other. The environment of
// macOS's own platform binaries reads as empty.
func readProcArgs(pid int) (argv, env []string, ok bool) {
	b, err := unix.SysctlRaw("kern.procargs2", pid)
	if err != nil || len(b) < 4 {
		return nil, nil, false
	}
	argc := int(binary.LittleEndian.Uint32(b[:4]))
	b = b[4:]
	end := bytes.IndexByte(b, 0)
	if end < 0 {
		return nil, nil, false
	}
	b = b[end:]
	for len(b) > 0 && b[0] == 0 {
		b = b[1:]
	}
	for len(b) > 0 {
		end := bytes.IndexByte(b, 0)
		if end < 0 {
			end = len(b)
		}
		s := string(b[:end])
		b = b[min(end+1, len(b)):]
		if len(argv) < argc {
			argv = append(argv, s)
			continue
		}
		if s == "" {
			break
		}
		env = append(env, s)
	}
	return argv, env, true
}

// signalSame signals the process id names only if its pid still belongs
// to it, read immediately before the signal. macOS has no handle that
// pins a process, so a pid that is freed and taken again between that
// read and the signal (microseconds, against a pid space it walks through
// in order) is the one window left.
func signalSame(id ident, sig syscall.Signal) bool {
	info, ok := infoOf(id.pid)
	if !ok || info.zombie || info.start != id.start {
		return false
	}
	return syscall.Kill(id.pid, sig) == nil
}

// waitExit returns when the child pid has exited, without reaping it: a
// kqueue NOTE_EXIT, which reports a child that is already a zombie as
// ESRCH.
func waitExit(pid int) {
	kq, err := unix.Kqueue()
	if err != nil {
		panic("proctree: kqueue: " + err.Error())
	}
	defer unix.Close(kq)
	ev := unix.Kevent_t{Ident: uint64(pid), Filter: unix.EVFILT_PROC, Flags: unix.EV_ADD | unix.EV_ONESHOT, Fflags: unix.NOTE_EXIT}
	out := make([]unix.Kevent_t, 1)
	changes := []unix.Kevent_t{ev}
	for {
		n, err := unix.Kevent(kq, changes, out, nil)
		if errors.Is(err, unix.EINTR) {
			changes = nil
			continue
		}
		if err != nil || n > 0 {
			return // an event: the exit, or ESRCH for a zombie
		}
	}
}
