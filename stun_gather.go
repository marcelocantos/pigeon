// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"context"
	"fmt"
	"net"

	"github.com/marcelocantos/pigeon/qr"
)

// ICE-style priorities: host outranks srflx so LAN wins when both work.
const (
	priorityHost  = 100
	prioritySrflx = 50
)

// GatherCandidates enumerates transport candidates from conn: a host
// candidate (local interface address) and, when stunServer is non-empty,
// a server-reflexive candidate from a STUN Binding on the same socket.
// The path-selection sub-FSM advertises this set via the `candidates`
// message (🎯T43 / 🎯T39.7).
func GatherCandidates(ctx context.Context, conn net.PacketConn, stunServer string) ([]Candidate, error) {
	return gatherCandidates(ctx, conn, stunServer, true)
}

func gatherCandidates(ctx context.Context, conn net.PacketConn, stunServer string, includeHost bool) ([]Candidate, error) {
	if conn == nil {
		return nil, fmt.Errorf("gather: nil PacketConn")
	}
	var out []Candidate
	if includeHost {
		host := hostAddr(conn.LocalAddr())
		if host != "" {
			out = append(out, Candidate{
				Kind:     CandHost,
				Addr:     host,
				Priority: priorityHost,
				CandId:   "host-0",
			})
		}
	}
	if stunServer != "" {
		mapped, err := StunBinding(ctx, conn, stunServer)
		if err != nil {
			return out, err
		}
		out = append(out, Candidate{
			Kind:     CandSrflx,
			Addr:     mapped,
			Priority: prioritySrflx,
			CandId:   "srflx-0",
		})
	}
	if len(out) == 0 {
		return nil, fmt.Errorf("gather: no candidates")
	}
	return out, nil
}

func hostAddr(addr net.Addr) string {
	if addr == nil {
		return ""
	}
	host, port, err := net.SplitHostPort(addr.String())
	if err != nil {
		return addr.String()
	}
	ip := net.ParseIP(host)
	if ip == nil || ip.IsUnspecified() {
		host = qr.LanIP()
	}
	return net.JoinHostPort(host, port)
}

func sortCandidates(cands []Candidate) []Candidate {
	out := append([]Candidate(nil), cands...)
	for i := 1; i < len(out); i++ {
		for j := i; j > 0 && out[j].Priority > out[j-1].Priority; j-- {
			out[j], out[j-1] = out[j-1], out[j]
		}
	}
	return out
}
