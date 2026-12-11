// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build csdke2e && pigeon_tamper

package csdke2e

// 🎯T99: the verdict on datagrams a C receiver's transport dropped. The
// transport keeps 16 datagrams for every channel together and drops the
// oldest beyond that; a shortfall in an exact scenario is excused by what the
// transport says it dropped, and by nothing else (not by a datagram the
// session's replay window or tag check dropped, which the session counts).

import (
	"fmt"
	"strings"
	"testing"
)

// dgLogs builds the two sides of a run in which the client sent every
// datagram once (wlDgs on each channel) and the responder received got of
// them, with the responder's transport reporting arrived arrivals, queued
// still queued and dropped dropped by the session. acct false leaves the
// ledger out, as a Go or process peer does.
func dgLogs(got int, acct bool, arrived, queued, dropped int) (cli, resp *wlog) {
	cli, resp = &wlog{side: "client"}, &wlog{side: "responder"}
	for _, l := range []*wlog{cli, resp} {
		l.add("CONNECT", "", "ok")
	}
	n := 0
	for j := 0; j < wlDgs; j++ {
		for _, ch := range wlChannels {
			cli.add("DGSEND", ch, dgPayload("c", ch, j))
			if n < got {
				resp.add("DGRECV", ch, dgPayload("c", ch, j))
				n++
			}
		}
	}
	if acct {
		resp.add("DGACCT", "", fmt.Sprintf("arrived=%d queued=%d dropped=%d", arrived, queued, dropped))
	}
	cli.add("SESSION", "", kLocalClosed)
	resp.add("SESSION", "", kPeerClosed)
	return cli, resp
}

func dgVerdict(sc *scenario, cli, resp *wlog) (bad []string, notes []string) {
	r := &runResult{cli: cli, resp: resp}
	bad = verdict(sc, combo{client: "kotlin", resp: sdkC}, r)
	return bad, r.notes
}

func exactDupScenario() *scenario {
	sc := &scenario{name: "dg-dup-all/c2b", want: wantDatagrams, recv: "b",
		storm: &tamperStorm{Dir: "c2b", Dup: 1}}
	sc.minDg = func(s int) int { return s }
	return sc
}

func TestVerdictExcusesOnlyWhatTheTransportQueueDropped(t *testing.T) {
	const sent = 2 * wlDgs
	cases := []struct {
		name                     string
		got                      int
		acct                     bool
		arrived, queued, dropped int
		wantBad                  string // "" = none; else a substring of a violation
		wantNote                 bool
	}{
		// Every datagram twice: 192 arrivals, 96 delivered, the other 96 the
		// replay window dropped and counted.
		{name: "nothing lost", got: sent, acct: true, arrived: 2 * sent, dropped: sent},
		// 44 datagrams lost, both copies of each: 88 arrivals the transport
		// dropped (and the 52 delivered ones' copies the window dropped).
		{name: "the transport dropped them all", got: 52, acct: true, arrived: 2 * sent, dropped: 52, wantNote: true},
		// The same shortfall, but the transport dropped only 80 arrivals:
		// 44 lost datagrams need 88.
		{name: "the transport dropped too few", got: 52, acct: true, arrived: 2*sent - 8, dropped: 52, wantBad: "delivered 52 of 96"},
		// The session counted the drops (a window or tag defect): not the
		// transport's, so nothing is excused.
		{name: "the session dropped them", got: 52, acct: true, arrived: 2 * sent, dropped: 2*sent - 52, wantBad: "delivered 52 of 96"},
		// Datagrams the transport still queues are not lost.
		{name: "still queued", got: 52, acct: true, arrived: 2 * sent, queued: 16, dropped: 52, wantBad: "delivered 52 of 96"},
		// A peer with no ledger excuses nothing.
		{name: "no ledger", got: 52, acct: false, wantBad: "delivered 52 of 96"},
	}
	for _, c := range cases {
		t.Run(c.name, func(t *testing.T) {
			cli, resp := dgLogs(c.got, c.acct, c.arrived, c.queued, c.dropped)
			bad, notes := dgVerdict(exactDupScenario(), cli, resp)
			joined := strings.Join(bad, "; ")
			if c.wantBad == "" && len(bad) > 0 {
				t.Errorf("violations %q, want none", joined)
			}
			if c.wantBad != "" && !strings.Contains(joined, c.wantBad) {
				t.Errorf("violations %q, want one with %q", joined, c.wantBad)
			}
			if (len(notes) > 0) != c.wantNote {
				t.Errorf("notes %q, want a note: %v", notes, c.wantNote)
			}
		})
	}
}
