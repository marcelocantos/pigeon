// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build darwin || linux

package proctree

import (
	"os"
	"os/signal"
	"syscall"

	"golang.org/x/sys/unix"
)

func signalNotifyInterrupt(c chan os.Signal) { signal.Notify(c, syscall.SIGINT) }

func getsid(pid int) (int, error) { return unix.Getsid(pid) }
