// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build darwin || linux

// Package pstest counts the processes a tree left behind by a means that
// shares nothing with package proctree, the thing it checks (🎯T100): it
// reads ps, follows parent pids and the process groups the tree's own
// members lead, and never reads an environment. A Watch samples from the
// moment a root starts, so a descendant whose parent ends later is still
// known by its pid and start time.
package pstest

import (
	"fmt"
	"os/exec"
	"sort"
	"strconv"
	"strings"
	"sync"
	"time"
)

// Entry is one process as ps showed it.
type Entry struct {
	PID, PPID, PGID int
	Stat            string
	Start           string // lstart: with the pid, one process
	Command         string
}

func (e Entry) key() string { return strconv.Itoa(e.PID) + "|" + e.Start }

func (e Entry) String() string { return fmt.Sprintf("%d %s", e.PID, e.Command) }

// All lists every process.
func All() (map[int]Entry, error) {
	out, err := exec.Command("ps", "-axww", "-o", "pid=,ppid=,pgid=,stat=,lstart=,command=").Output()
	if err != nil {
		return nil, fmt.Errorf("ps: %w", err)
	}
	m := map[int]Entry{}
	for _, line := range strings.Split(string(out), "\n") {
		f := strings.Fields(line)
		const lstartWords = 5 // "Sat Dec 12 10:18:12 2026"
		if len(f) < 4+lstartWords {
			continue
		}
		pid, _ := strconv.Atoi(f[0])
		ppid, _ := strconv.Atoi(f[1])
		pgid, _ := strconv.Atoi(f[2])
		m[pid] = Entry{PID: pid, PPID: ppid, PGID: pgid, Stat: f[3],
			Start: strings.Join(f[4:4+lstartWords], " "), Command: strings.Join(f[4+lstartWords:], " ")}
	}
	return m, nil
}

// Watch follows the tree under one root.
type Watch struct {
	root int
	mu   sync.Mutex
	seen map[string]Entry
	stop chan struct{}
	done chan struct{}
}

// Follow starts following root's tree, sampling every interval.
func Follow(root int, interval time.Duration) *Watch {
	w := &Watch{root: root, seen: map[string]Entry{}, stop: make(chan struct{}), done: make(chan struct{})}
	go func() {
		defer close(w.done)
		for {
			if all, err := All(); err == nil {
				w.sample(all)
			}
			select {
			case <-w.stop:
				return
			case <-time.After(interval):
			}
		}
	}()
	return w
}

func (w *Watch) sample(all map[int]Entry) {
	w.mu.Lock()
	defer w.mu.Unlock()
	live := map[int]Entry{}
	if e, ok := all[w.root]; ok {
		live[e.PID] = e
	}
	for _, e := range w.seen {
		if now, ok := all[e.PID]; ok && now.Start == e.Start {
			live[e.PID] = now
		}
	}
	for grew := true; grew; {
		grew = false
		for _, e := range all {
			if _, in := live[e.PID]; in {
				continue
			}
			_, parentIn := live[e.PPID]
			leader, groupIn := live[e.PGID]
			if (parentIn && e.PPID > 1) || (groupIn && leader.PID == leader.PGID) {
				live[e.PID] = e
				grew = true
			}
		}
	}
	for _, e := range live {
		w.seen[e.key()] = e
	}
}

// Stop ends the sampling.
func (w *Watch) Stop() {
	select {
	case <-w.stop:
	default:
		close(w.stop)
	}
	<-w.done
}

// Seen is every process of the tree seen so far, live or not.
func (w *Watch) Seen() []Entry {
	w.mu.Lock()
	defer w.mu.Unlock()
	out := make([]Entry, 0, len(w.seen))
	for _, e := range w.seen {
		out = append(out, e)
	}
	sort.Slice(out, func(i, j int) bool { return out[i].PID < out[j].PID })
	return out
}

// Alive is every process of the tree seen so far that is still running
// (a zombie is not).
func (w *Watch) Alive() ([]Entry, error) {
	all, err := All()
	if err != nil {
		return nil, err
	}
	var out []Entry
	for _, e := range w.Seen() {
		if now, ok := all[e.PID]; ok && now.Start == e.Start && !strings.HasPrefix(now.Stat, "Z") {
			out = append(out, now)
		}
	}
	return out, nil
}

// GoneWithin waits up to within for every process of the tree to end and
// returns those still running.
func (w *Watch) GoneWithin(within time.Duration) ([]Entry, error) {
	deadline := time.Now().Add(within)
	for {
		left, err := w.Alive()
		if err != nil || len(left) == 0 || time.Now().After(deadline) {
			return left, err
		}
		time.Sleep(100 * time.Millisecond)
	}
}
