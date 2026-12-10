// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build csdke2e && pigeon_tamper

package csdke2e

import (
	"fmt"
	"math/rand"
	"os"
	"strings"
	"sync"
	"testing"
)

// 🎯T97.4: the tamper classes. Each is run in both directions (the
// relay tampering what the client sends, and what the responder sends)
// and between every pair of SDKs; docs/protocol-v2.md section 14 says
// what each must end in.
//
// A stream is named by its number in the clear in the open frame
// (stream:1 is the first the client opened: s1; stream:2 is s2).
//
// Frame indexes (the relay's view): on a stream the client opened,
// client→responder frames are [open, data 0..wlMsgs-1, close] and
// responder→client frames are [data 0..wlMsgs-1, close]; on the primary
// stream client→responder is [message 1, confirm, close] and
// responder→client is [message 2, close].

func frameIdx(dir string, j int) int {
	if dir == "c2b" {
		return j + 1
	}
	return j
}

func recvOf(dir string) string {
	if dir == "c2b" {
		return "b"
	}
	return "c"
}

func r(dir, ch string, n int, action string) tamperRule {
	return tamperRule{Dir: dir, Chan: ch, N: n, Action: action}
}

func ra(dir, ch string, n int, action string, arg int) tamperRule {
	return tamperRule{Dir: dir, Chan: ch, N: n, Action: action, Arg: arg}
}

func fixedDg(f float64) func(int) int { return func(s int) int { return int(f * float64(s)) } }

// dataScenarios are the classes that tamper with an established session.
func dataScenarios(dir string, rng *rand.Rand) []*scenario {
	s1 := "stream:1"
	s2 := "stream:2"
	j := 1 + rng.Intn(wlMsgs-3) // a message in the middle, seeded
	f := func(n int) int { return frameIdx(dir, n) }
	last := f(wlMsgs - 1)
	closeF := f(wlMsgs)
	rv := recvOf(dir)
	mk := func(name string, w want, fires string, rules ...tamperRule) *scenario {
		sc := &scenario{name: name + "/" + dir, rules: rules, want: w, stream: "s1", recv: rv}
		if fires != "" {
			sc.fires = []string{fires}
		}
		return sc
	}
	out := []*scenario{
		// An untouched session: the oracle's own control.
		mk("baseline", wantClean, ""),
		// Forged: one flipped bit in a data record's ciphertext, and in its type byte.
		mk("flip-data", wantAbort, "flip", ra(dir, s1, f(j), "flip", -1)),
		mk("flip-type", wantAbort, "flip", ra(dir, s1, f(j), "flip", 0)),
		mk("flip-tag", wantAbort, "flip", ra(dir, s1, f(j), "flip", -2)),
		// Truncated payload (a record cut short, re-framed).
		mk("truncate-data", wantAbort, "truncate", ra(dir, s1, f(j), "truncate", 20)),
		// Injected bytes in the middle of a stream.
		mk("inject-data", wantAbort, "inject", ra(dir, s1, f(j), "inject", 40)),
		// Dropped record in the middle: the next one no longer verifies.
		mk("drop-data", wantAbort, "drop", r(dir, s1, f(j), "drop")),
		// Duplicated record.
		mk("dup-data", wantAbort, "dup", r(dir, s1, f(j), "dup")),
		// Two records swapped.
		mk("reorder-data", wantAbort, "reorder", r(dir, s1, f(j), "reorder")),
		// A record of this stream delivered on another stream.
		mk("splice-streams", wantAbort, "splice", tamperRule{Dir: dir, Chan: s1, N: f(j), Action: "splice", Target: s2}),
		// A record of the other stream put in this stream's place (same index).
		mk("splice-copy", wantAbort, "splicein", tamperRule{Dir: dir, Chan: s2, N: f(j), Action: "splicein", Target: s1}),
		// An earlier record replayed later in the same stream.
		mk("replay-in-stream", wantAbort, "replay", ra(dir, s1, f(j+1), "replay", f(0))),
		// Bytes after the close record.
		mk("data-after-close", wantAbort, "replay", ra(dir, s1, closeF, "replay", f(1))),
		// Silently cut short: the tail and the close record never arrive, the stream is FINned.
		mk("drop-tail", wantTruncated, "drop", tamperRule{Dir: dir, Chan: s1, N: last, Count: 2, Action: "drop"}),
		mk("drop-close", wantTruncated, "drop", r(dir, s1, closeF, "drop")),
		mk("fin-early", wantTruncated, "fin", r(dir, s1, f(j), "fin")),
		// A reset the relay made up.
		mk("reset-stream", wantReset, "reset", r(dir, s1, f(j), "reset")),
		// Late, not lost.
		mk("delay-data", wantClean, "delay", ra(dir, s1, f(j), "delay", 400)),
		mk("delay-long", wantClean, "delay", ra(dir, s1, f(j), "delay", 2500)),
	}
	if dir == "c2b" {
		// Open frames exist only toward the stream's acceptor.
		out = append(out,
			mk("flip-open-number", wantAbort, "flip", ra(dir, s1, 0, "flip", 3)),
			mk("flip-open-name", wantAbort, "flip", ra(dir, s1, 0, "flip", 12)),
			mk("drop-open", wantAbort, "drop", r(dir, s1, 0, "drop")),
			// The open frame, twice on two QUIC streams: a stale stream number.
			mk("clone-open", wantAbort, "clone", r(dir, s1, 0, "clone")),
		)
	}
	return out
}

// datagramScenarios are the classes that tamper with datagrams.
func datagramScenarios(dir string, rng *rand.Rand) []*scenario {
	rv := recvOf(dir)
	// The workload sends wlDgs datagrams on each of two channels, so the
	// relay sees 2*wlDgs per direction.
	total := 2 * wlDgs
	mk := func(name string, fires string, rules []tamperRule, storm *tamperStorm) *scenario {
		sc := &scenario{name: name + "/" + dir, rules: rules, storm: storm, want: wantDatagrams, recv: rv}
		if fires != "" {
			sc.fires = []string{fires}
		}
		return sc
	}
	storm := func(loss, dup, reorder float64, delay int) *tamperStorm {
		return &tamperStorm{Dir: dir, Loss: loss, Dup: dup, Reorder: reorder, DelayMaxMs: delay}
	}
	all := func(action string, arg int) []tamperRule {
		return []tamperRule{{Dir: dir, Chan: "dg", N: 0, Count: -1, Action: action, Arg: arg}}
	}
	exact := func(sc *scenario) *scenario {
		sc.minDg = func(s int) int { return s }
		return sc
	}
	loss := mk("dg-loss-all", "storm-loss", nil, storm(1, 0, 0, 0))
	loss.maxDg = func(int) int { return 0 }
	loss.minDg = func(int) int { return 0 }
	flip := mk("dg-flip-all", "flip", all("flip", -1), nil)
	flip.minDg, flip.maxDg = func(int) int { return 0 }, func(int) int { return 0 }
	trunc := mk("dg-truncate-all", "truncate", all("truncate", 12), nil)
	trunc.minDg, trunc.maxDg = func(int) int { return 0 }, func(int) int { return 0 }
	n := rng.Intn(total/2) + 8
	return []*scenario{
		loss,
		exact(mk("dg-dup-all", "storm-dup", nil, storm(0, 1, 0, 0))),
		mk("dg-reorder", "storm-reorder", nil, storm(0, 0, 0.5, 30)),
		flip,
		trunc,
		exact(mk("dg-inject", "inject", []tamperRule{{Dir: dir, Chan: "dg", N: 4, Count: 30, Action: "inject", Arg: 60}}, nil)),
		// A datagram replayed inside the replay window, and one long after it.
		exact(mk("dg-replay-window", "replay", []tamperRule{{Dir: dir, Chan: "dg", N: n, Action: "replay", Arg: n - 3}}, nil)),
		exact(mk("dg-replay-old", "replay", []tamperRule{{Dir: dir, Chan: "dg", N: total - 6, Action: "replay", Arg: 2}}, nil)),
		mk("dg-storm-realistic", "", nil, storm(0.02, 0.01, 0.05, 20)),
		mk("dg-storm-extreme", "", nil, storm(0.5, 0.5, 0.5, 200)),
	}
}

// primaryScenarios tamper with the primary stream: the handshake
// messages, the confirm record and the close record.
func primaryScenarios() []*scenario {
	p := "primary"
	hs := func(name string, recv string, rules ...tamperRule) *scenario {
		return &scenario{name: name, rules: rules, want: wantHandshakeFail, recv: recv, fires: []string{rules[0].Action}}
	}
	slow := &workloadBudget{stream: 3 * 1e9, accept: 3 * 1e9, finish: 3 * 1e9}
	_ = slow
	return []*scenario{
		hs("m1-flip/c2b", "b", ra("c2b", p, 0, "flip", -1)),
		hs("m1-flip-psk/c2b", "b", ra("c2b", p, 0, "flip", 95)),
		hs("m1-truncate/c2b", "b", ra("c2b", p, 0, "truncate", 40)),
		hs("m1-inject/c2b", "b", ra("c2b", p, 0, "inject", 96)),
		hs("m1-dup/c2b", "b", r("c2b", p, 0, "dup")),
		hs("m2-flip/b2c", "c", ra("b2c", p, 0, "flip", -1)),
		hs("m2-truncate/b2c", "c", ra("b2c", p, 0, "truncate", 40)),
		hs("m2-inject/b2c", "c", ra("b2c", p, 0, "inject", 48)),
		{name: "m2-dup/b2c", rules: []tamperRule{r("b2c", p, 0, "dup")}, want: wantAbort, recv: "c", fires: []string{"dup"}},
		hs("confirm-flip/c2b", "b", ra("c2b", p, 1, "flip", -1)),
		// Late, not lost: the confirm record arrives 1.5 s after the handshake.
		{name: "confirm-delay/c2b", rules: []tamperRule{ra("c2b", p, 1, "delay", 1500)}, want: wantClean, recv: "b", fires: []string{"delay"}},
		{name: "confirm-dup/c2b", rules: []tamperRule{r("c2b", p, 1, "dup")}, want: wantAbort, recv: "b", fires: []string{"dup"}},
		hs("confirm-inject/c2b", "b", ra("c2b", p, 1, "inject", 40)),
		// The close record: flipped, and dropped (the connection then ends without one).
		{name: "close-flip/c2b", rules: []tamperRule{ra("c2b", p, 2, "flip", -1)}, want: wantAbort, recv: "b", fires: []string{"flip"}},
		{name: "close-drop/c2b", rules: []tamperRule{r("c2b", p, 2, "drop")}, want: wantSessionLost, recv: "b", fires: []string{"drop"}},
		{name: "close-drop/b2c", rules: []tamperRule{r("b2c", p, 1, "drop")}, want: wantSessionLost, recv: "c", fires: []string{"drop"}},
	}
}

// Defects the harness found in the product (see the report of 🎯T97.4).
var (
	// D1: Session.AcceptStream (api.go) waits on the caller's context or
	// on Session.Close, never on the session's own end. A session that
	// aborted on a forged open frame (protocol-v2 section 14: abort,
	// reported as an authentication failure or protocol error) leaves
	// every pending AcceptStream blocked until the application's own
	// timeout, with no error naming the abort.
	defectAcceptStream = knownDefect{"D1", sdkGo, "AcceptStream does not return when the session aborts", true}
	// D2: after the close record the Go SDK caches the end of the stream
	// (cwire Stream.Recv returns the stored io.EOF) and frees the
	// stream, so bytes the relay appends after a close record are never
	// read and the session does not abort (protocol-v2 section 11.7).
	// Nothing is delivered. The C core aborts when the stream is read
	// again.
	defectDataAfterClose = knownDefect{"D2", sdkGo, "bytes after a close record are not read, so the session does not abort", false}
	// The TypeScript SDK does the same: Stream.recv keeps the end it has
	// read (readEnd) and returns it without reading the stream again.
	defectDataAfterCloseTS = knownDefect{"D2", "typescript", "bytes after a close record are not read, so the session does not abort", false}
)

// D3: the Swift and Kotlin SDKs read the primary stream only when the
// application waits for the peer's close (the C core's await_close), so a
// record a relay puts after message 2 (docs/protocol-v2.md section 11.4: an
// unexpected primary record aborts the session) is found only then, if at
// all. The Go and TypeScript SDKs read it from the start. Nothing is
// delivered; the abort is late.
func defectPrimaryUnread(sdk string) knownDefect {
	return knownDefect{"D3", sdk, "the primary stream is read only at close, so a stray primary record aborts late or never", false}
}

var tamperRegistry struct {
	sync.Once
	list []*scenario
}

func allScenarios() []*scenario {
	tamperRegistry.Do(func() {
		for _, dir := range []string{"c2b", "b2c"} {
			rng := rand.New(rand.NewSource(baseSeed()*7 + int64(len(dir))))
			tamperRegistry.list = append(tamperRegistry.list, dataScenarios(dir, rng)...)
			tamperRegistry.list = append(tamperRegistry.list, datagramScenarios(dir, rng)...)
		}
		tamperRegistry.list = append(tamperRegistry.list, primaryScenarios()...)
		for _, sc := range tamperRegistry.list {
			sc.seed = scenarioSeed(sc.name)
			base := sc.name[:strings.Index(sc.name, "/")]
			switch base {
			case "drop-open", "flip-open-name", "flip-open-number":
				sc.known = []knownDefect{defectAcceptStream}
			case "m2-dup":
				sc.known = []knownDefect{defectPrimaryUnread("swift"), defectPrimaryUnread("kotlin")}
			case "data-after-close":
				sc.known = []knownDefect{defectDataAfterClose, defectDataAfterCloseTS}
			}
		}
	})
	return tamperRegistry.list
}

// tamperSelected reports whether name is selected by TAMPER_ONLY: a
// comma-separated list of alternatives, each a '+'-joined list of
// substrings that must all occur. Empty selects everything.
func tamperSelected(only, name string) bool {
	if only == "" {
		return true
	}
	for _, alt := range strings.Split(only, ",") {
		all := true
		for _, part := range strings.Split(alt, "+") {
			if !strings.Contains(name, part) {
				all = false
			}
		}
		if all {
			return true
		}
	}
	return false
}

// tamperCombos are the SDK pairs: client over responder.
func tamperCombos() []combo {
	return []combo{{sdkGo, sdkGo}, {sdkC, sdkC}, {sdkGo, sdkC}, {sdkC, sdkGo}}
}

// TestTamper runs every tamper class between every pair of Go and C
// peers. TAMPER_ONLY (a substring of "<class>/<dir>/<client>→<responder>")
// narrows it; TAMPER_SEED changes every random choice.
func TestTamper(t *testing.T) {
	only := os.Getenv("TAMPER_ONLY")
	for _, sc := range allScenarios() {
		for _, cc := range tamperCombos() {
			name := sc.name + "/" + cc.client + "-" + cc.resp
			if !tamperSelected(only, name) {
				continue
			}
			t.Run(name, func(t *testing.T) {
				t.Parallel()
				res, bad := runScenario(t, sc, cc)
				if len(bad) > 0 {
					failReport(t, sc, cc, res, bad, "TestTamper/"+name)
					t.Logf("logs:\n%s%s", res.cli.dump(), res.resp.dump())
					return
				}
				t.Logf("logs:\n%s%s", res.cli.dump(), res.resp.dump())
				t.Logf("TAMPER PASS %-28s %s want=%s %s fired=%v", sc.name, cc, sc.want, res.summary(), res.report.fired())
			})
		}
	}
	_ = fmt.Sprint
}
