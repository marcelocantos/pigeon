// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build pigeon_tamper

package pigeon

// 🎯T97.4: with the tamper build tag only, a LAN server can name another
// address in its offer, so a test can put a lossy network (package
// faultproxy) on the path the session moves to. Not in the shipped build.

// SetAdvertisedAddr replaces the address the LAN offer names.
func (l *LANServer) SetAdvertisedAddr(addr string) { l.addr = addr }
