// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build !darwin && !linux

// Package proctree: elsewhere a harness only starts and kills the process
// itself. No gate runs there.
package proctree

import (
	"os/exec"
	"time"
)

const (
	HarnessPIDEnv   = "PIGEON_HARNESS_PID"
	HarnessStartEnv = "PIGEON_HARNESS_START"
	TreeEnv         = "PIGEON_PROCTREE"
	NoWatchdogEnv   = "PIGEON_PROCTREE_NO_WATCHDOG"
	HarnessGoneExit = 3
)

type Proc struct {
	Cmd    *exec.Cmd
	exited chan struct{}
	err    error
}

type Process struct {
	PID     int
	Command string
}

func Start(cmd *exec.Cmd) (*Proc, error) {
	if err := cmd.Start(); err != nil {
		return nil, err
	}
	p := &Proc{Cmd: cmd, exited: make(chan struct{})}
	go func() {
		p.err = cmd.Wait()
		close(p.exited)
	}()
	return p, nil
}

func (p *Proc) Exited() <-chan struct{} { return p.exited }

func (p *Proc) Wait() error {
	<-p.exited
	return p.err
}

func (p *Proc) Kill() {
	select {
	case <-p.exited:
	default:
		_ = p.Cmd.Process.Kill()
		<-p.exited
	}
}

func (p *Proc) KillTree() { p.Kill() }

func (p *Proc) Tree() ([]Process, error) { return nil, nil }

func Survivors(time.Duration) []Process { return nil }

func KillSurvivors() {}

func EndWithHarness() {}
