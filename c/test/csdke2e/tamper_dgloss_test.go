// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build csdke2e && pigeon_tamper

package csdke2e

// 🎯T99: the verdict on datagrams a C receiver's transport dropped. The
// transport keeps 16 datagrams for every channel together and drops the
// oldest beyond that, counting each; a shortfall in an exact scenario is
// excused by that count and by nothing else: not by a datagram the session's
// replay window or tag check dropped (the session counts those), and not by
// one that is simply missing from every count.

import (
	"strings"
	"testing"
)

// dgLogs builds the two sides of a run in which the client sent every
// datagram once (wlDgs on each channel) and the responder received got of
// them, with the responder reporting led. A nil led leaves the ledger out,
// as a Go or process peer does.
func dgLogs(got int, led *dgLedger) (cli, resp *wlog) {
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
	if led != nil {
		resp.add("DGACCT", "", led.String())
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
		name     string
		got      int
		led      *dgLedger
		wantBad  string // "" = none; else a substring of a violation
		wantNote bool
	}{
		// Every datagram twice: 192 arrivals, 96 delivered, the other 96 the
		// replay window dropped and counted.
		{name: "nothing lost", got: sent, led: &dgLedger{arrived: 2 * sent, dropped: sent}},
		// 44 datagrams lost, both copies of each to the full queue (and the
		// 52 delivered ones' copies to the window).
		{name: "the transport dropped them all", got: 52, led: &dgLedger{arrived: 2 * sent, overflowed: 88, dropped: 52}, wantNote: true},
		// The same shortfall, but the queue dropped only 80 arrivals: 44
		// lost datagrams need 88.
		{name: "the transport dropped too few", got: 52, led: &dgLedger{arrived: 2 * sent, overflowed: 80, dropped: 52}, wantBad: "delivered 52 of 96"},
		// The session counted the drops (a window or tag defect): not the
		// transport's, so nothing is excused.
		{name: "the session dropped them", got: 52, led: &dgLedger{arrived: 2 * sent, dropped: 2*sent - 52}, wantBad: "delivered 52 of 96"},
		// 88 arrivals are in no count at all: the SDK lost them without
		// saying so. Arrivals less deliveries would call this the queue's
		// loss; the queue's own count is zero.
		{name: "lost and uncounted", got: 52, led: &dgLedger{arrived: 2 * sent, dropped: 52}, wantBad: "delivered 52 of 96"},
		// Datagrams the transport still queues are not lost.
		{name: "still queued", got: 52, led: &dgLedger{arrived: 2 * sent, queued: 16, dropped: 52}, wantBad: "delivered 52 of 96"},
		// A peer with no ledger excuses nothing.
		{name: "no ledger", got: 52, wantBad: "delivered 52 of 96"},
	}
	for _, c := range cases {
		t.Run(c.name, func(t *testing.T) {
			cli, resp := dgLogs(c.got, c.led)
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
