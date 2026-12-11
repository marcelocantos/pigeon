// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build csdke2e && pigeon_tamper

package csdke2e

import (
	"fmt"
	"sort"
	"strings"
)

// 🎯T97.4: the oracle. It compares what each side handed to its SDK to
// send with what the other side's SDK handed back to the application,
// per stream and per datagram channel, and checks how each end ended
// against docs/protocol-v2.md sections 11.7, 13 and 14.

// invariants returns the violations of the claims that hold in every
// run, tampered or not: nothing delivered that the peer did not send on
// that stream or channel, nothing delivered twice, streams in order, no
// clean end of a stream that was cut short, no stream the peer never
// opened, datagrams a duplicate-free subset of those sent.
func invariants(cli, resp *wlog) []string {
	var bad []string
	for _, d := range []struct {
		from, to *wlog
		name     string
	}{{cli, resp, "client→responder"}, {resp, cli, "responder→client"}} {
		for _, name := range wlStreams {
			sent := d.from.of("SEND", name)
			inSent := map[string]bool{}
			for _, s := range sent {
				inSent[s] = true
			}
			other := map[string]bool{}
			for _, o := range wlStreams {
				if o != name {
					for _, s := range d.from.of("SEND", o) {
						other[s] = true
					}
				}
			}
			recv := d.to.of("RECV", name)
			seen := map[string]bool{}
			last := -1
			for _, r := range recv {
				switch {
				case !inSent[r] && other[r]:
					bad = append(bad, fmt.Sprintf("[invariant] %s stream %s: CROSS-STREAM payload delivered: %.40q", d.name, name, r))
					continue
				case !inSent[r]:
					bad = append(bad, fmt.Sprintf("[invariant] %s stream %s: FORGED payload delivered: %.40q", d.name, name, r))
					continue
				case seen[r]:
					bad = append(bad, fmt.Sprintf("[invariant] %s stream %s: DUPLICATE delivered: %.40q", d.name, name, r))
					continue
				}
				seen[r] = true
				if _, _, idx, ok := parsePayload(r); ok {
					if idx <= last {
						bad = append(bad, fmt.Sprintf("[invariant] %s stream %s: OUT OF ORDER: message %d after %d", d.name, name, idx, last))
					}
					last = idx
				}
			}
			if end := d.to.first("END", name); end == kEOF {
				closed := len(d.from.of("SENDCLOSE", name)) > 0
				if len(seen) != len(sent) || !closed {
					bad = append(bad, fmt.Sprintf("[invariant] %s stream %s: CLEAN END but cut short: delivered %d of %d, sender closed=%v", d.name, name, len(seen), len(sent), closed))
				}
			}
		}
		for _, e := range d.to.of("EXTRA", "") {
			bad = append(bad, fmt.Sprintf("[invariant] %s: a stream the sender never opened was delivered: %s", d.name, e))
		}
		for _, ch := range wlChannels {
			inSent := map[string]bool{}
			for _, s := range d.from.of("DGSEND", ch) {
				inSent[s] = true
			}
			seen := map[string]bool{}
			for _, r := range d.to.of("DGRECV", ch) {
				switch {
				case !inSent[r]:
					bad = append(bad, fmt.Sprintf("[invariant] %s datagram channel %s: FORGED or MISPLACED datagram delivered: %.40q", d.name, ch, r))
				case seen[r]:
					bad = append(bad, fmt.Sprintf("[invariant] %s datagram channel %s: DUPLICATE delivered: %.40q", d.name, ch, r))
				}
				seen[r] = true
			}
		}
	}
	return bad
}

// delivered counts the distinct stream messages and datagrams to's SDK
// delivered from from.
func deliveredStreams(from, to *wlog) (got, sent int) {
	for _, name := range wlStreams {
		sent += len(from.of("SEND", name))
		got += len(to.of("RECV", name))
	}
	return
}

func deliveredDatagrams(from, to *wlog) (got, sent int) {
	for _, ch := range wlChannels {
		sent += len(from.of("DGSEND", ch))
		got += len(to.of("DGRECV", ch))
	}
	return
}

// swiftDgRecvRounds is how many rounds the Swift tamper client receives
// datagrams in (e2e/tamper-swift/main.swift, `j < 12`): a Swift receive has
// no deadline, so the client drains as the datagrams arrive and cannot wait
// for more than it knows will come.
const swiftDgRecvRounds = 12

// dgReceiveLimit is the most datagrams a client receives in a run, or 0
// when it receives every one the peer sends.
func dgReceiveLimit(client string) int {
	if client == "swift" {
		return swiftDgRecvRounds * len(wlChannels)
	}
	return 0
}

// ngtcp2DgramQueue is PIGEON_NGTCP2_DGRAM_QUEUE (c/include/pigeon/
// ngtcp2_transport.h): the datagrams the C transport holds for a receiver
// that is not reading, for every channel together.
const ngtcp2DgramQueue = 16

// transportQueueLoss is how many of the datagrams that reached a C peer's
// transport it dropped itself: those that arrived, less those it still
// queues, those the application received and those the session dropped
// and counted. ok is false when the peer gives no account (a Go or process
// client peer).
func transportQueueLoss(l *wlog) (lost uint64, ok bool) {
	var arrived, queued, dropped uint64
	if n, err := fmt.Sscanf(l.first("DGACCT", ""), "arrived=%d queued=%d dropped=%d", &arrived, &queued, &dropped); n != 3 || err != nil {
		return 0, false
	}
	var received uint64
	for _, ch := range wlChannels {
		received += uint64(len(l.of("DGRECV", ch)))
	}
	if accounted := queued + received + dropped; arrived > accounted {
		return arrived - accounted, true
	}
	return 0, true
}

// want is what a tamper must end in.
type want int

const (
	// wantClean: the tamper changes nothing the application can see.
	wantClean want = iota
	// wantAbort: the receiving side's session aborts (authentication
	// failure or protocol error); nothing tampered is delivered.
	wantAbort
	// wantTruncated: the receiver's end of the tampered stream is a
	// truncation, not a clean end; the session lives.
	wantTruncated
	// wantReset: the receiver's end of the tampered stream is a reset.
	wantReset
	// wantDatagrams: the streams are untouched; only the datagram
	// invariants hold (a duplicate-free subset).
	wantDatagrams
	// wantSessionLost: the receiver's session ends as lost, never as a
	// clean close.
	wantSessionLost
	// wantHandshakeFail: no session is established on the responder; it
	// reports a handshake failure or a timeout.
	wantHandshakeFail
)

func (w want) String() string {
	return [...]string{"clean", "abort", "truncated", "reset", "datagrams", "session-lost", "handshake-fail"}[w]
}

// clean session ends: the initiator's close ends its own session as
// local-closed (Go) or, once the peer's close record arrived, as
// peer-closed (C).
func cleanSession(kind string) bool { return kind == kPeerClosed || kind == kLocalClosed }

func abortKind(kind string) bool { return kind == kAuth || kind == kProtocol || kind == kAborted }

func in(kind string, set ...string) bool {
	for _, s := range set {
		if kind == s {
			return true
		}
	}
	return false
}

// verdict checks one run against its scenario and returns the failures.
func verdict(sc *scenario, cc combo, r *runResult) []string {
	bad := invariants(r.cli, r.resp)
	// A tamper that did not fire proves nothing.
	for _, f := range sc.fires {
		if r.report.count(f) == 0 {
			bad = append(bad, fmt.Sprintf("the tamper never fired: no %q action in the relay's report %v", f, r.report.fired()))
		}
	}
	recvSide, other, recvSDK := r.resp, r.cli, cc.resp
	if sc.recv == "c" {
		recvSide, other, recvSDK = r.cli, r.resp, cc.client
	}
	rs := recvSide.first("SESSION", "")
	os := other.first("SESSION", "")
	rEnd := recvSide.first("END", sc.stream)
	switch sc.want {
	case wantClean:
		for _, who := range []struct {
			l *wlog
			n string
		}{{r.cli, "client"}, {r.resp, "responder"}} {
			if k := who.l.first("CONNECT", ""); k != "ok" {
				bad = append(bad, fmt.Sprintf("%s connect: %s, want ok", who.n, k))
			}
			if k := who.l.first("SESSION", ""); !cleanSession(k) {
				bad = append(bad, fmt.Sprintf("%s session ended %q, want a clean close", who.n, k))
			}
			for _, name := range wlStreams {
				if k := who.l.first("END", name); k != kEOF {
					bad = append(bad, fmt.Sprintf("%s stream %s ended %q, want a clean end", who.n, name, k))
				}
			}
		}
		for _, d := range []struct{ from, to *wlog }{{r.cli, r.resp}, {r.resp, r.cli}} {
			if g, s := deliveredStreams(d.from, d.to); g != s {
				bad = append(bad, fmt.Sprintf("delivered %d of %d stream messages", g, s))
			}
		}
	case wantDatagrams:
		for _, who := range []struct {
			l *wlog
			n string
		}{{r.cli, "client"}, {r.resp, "responder"}} {
			if k := who.l.first("SESSION", ""); !cleanSession(k) {
				bad = append(bad, fmt.Sprintf("%s session ended %q, want a clean close: datagram faults never abort", who.n, k))
			}
		}
		for _, d := range []struct{ from, to *wlog }{{r.cli, r.resp}, {r.resp, r.cli}} {
			if g, s := deliveredStreams(d.from, d.to); g != s {
				bad = append(bad, fmt.Sprintf("datagram faults touched the streams: delivered %d of %d messages", g, s))
			}
		}
		if sc.minDg != nil {
			from, to := r.cli, r.resp
			if sc.recv == "c" {
				from, to = r.resp, r.cli
			}
			g, s := deliveredDatagrams(from, to)
			min := sc.minDg(s)
			// A C receiver's transport keeps PIGEON_NGTCP2_DGRAM_QUEUE (16)
			// datagrams, all channels together, and drops the oldest when
			// more arrive between two reads; a receiver the machine does not
			// schedule for as long as 16 datagrams take to arrive loses
			// datagrams to that bound however sound the SDK is. The
			// transport's count says how many it dropped: a shortfall is
			// excused by exactly that many arrivals (each lost datagram cost
			// at least one, or two when the relay duplicates every datagram),
			// and by nothing else: a datagram the replay window or the tag
			// check dropped is counted by the session, not by this.
			if short := min - g; short > 0 {
				if lost, ok := transportQueueLoss(to); ok && lost > 0 {
					per := 1
					if sc.storm != nil && sc.storm.Dup >= 1 {
						per = 2
					}
					if uint64(short*per) <= lost {
						r.notes = append(r.notes, fmt.Sprintf("the receiver's transport queue (%d datagrams) dropped %d datagrams: the %d missing of %d are within that", ngtcp2DgramQueue, lost, short, min))
						min = g
					}
				}
			}
			// A client that receives only its first rounds can deliver
			// no more than that, whatever the peer sent.
			if sc.recv == "c" {
				if limit := dgReceiveLimit(cc.client); limit > 0 && min > limit {
					min = limit
				}
			}
			if g < min {
				bad = append(bad, fmt.Sprintf("delivered %d of %d datagrams, want at least %d", g, s, min))
			}
			if sc.maxDg != nil {
				if max := sc.maxDg(s); g > max {
					bad = append(bad, fmt.Sprintf("delivered %d of %d datagrams, want at most %d", g, s, max))
				}
			}
		}
	case wantAbort:
		// The receiver learned of the abort from a stream error or from
		// the session. A Go session whose stream failed authentication
		// reports itself lost (the connection ended without a close
		// record); a C session reports it aborted. Neither is a clean end.
		evidence := abortKind(rs)
		for _, name := range wlAllStreams {
			if abortKind(recvSide.first("END", name)) || abortKind(recvSide.first("AFTER", name)) {
				evidence = true
			}
		}
		if !evidence {
			bad = append(bad, fmt.Sprintf("receiving side saw no abort: session %q, streams %q %q", rs, recvSide.first("END", "s1"), recvSide.first("END", "s2")))
		}
		if cleanSession(rs) {
			bad = append(bad, fmt.Sprintf("receiving side's session ended %q after a tamper: a clean close", rs))
		}
		if !abortKind(rs) && rs != kLost {
			bad = append(bad, fmt.Sprintf("receiving side's session ended %q, want an abort or lost", rs))
		}
		if os == "" {
			// It never had a session: its handshake failed first.
			if k := other.first("CONNECT", ""); k == "ok" {
				bad = append(bad, "the other side's session never ended")
			}
		} else if os == kPeerClosed && recvSDK == sdkC {
			// A C session reads its primary stream only when the
			// application awaits the peer's close: it closed cleanly, then
			// found the tampered record and aborted.
		} else if !in(os, kLost, kAborted, kAuth, kProtocol, kLocalClosed) {
			bad = append(bad, fmt.Sprintf("the other side's session ended %q, want lost (the peer aborted)", os))
		}
	case wantTruncated:
		if rEnd != kTruncated {
			bad = append(bad, fmt.Sprintf("receiver's stream %s ended %q, want truncated", sc.stream, rEnd))
		}
		for _, who := range []struct {
			k string
			n string
		}{{rs, "receiver"}, {os, "other side"}} {
			if !cleanSession(who.k) {
				bad = append(bad, fmt.Sprintf("%s session ended %q: a truncated stream does not abort the session", who.n, who.k))
			}
		}
	case wantReset:
		// A reset can discard a stream's unread open frame at the
		// receiver: the stream is then never delivered at all, and the
		// accept for it ends with its own deadline or, now that an accept
		// returns when the session ends (🎯T97.14 D1), with the session's
		// clean end (checked below).
		if rEnd != kReset && rEnd != "open:"+kTimeout && rEnd != "open:"+kPeerClosed && rEnd != "open:"+kLocalClosed {
			bad = append(bad, fmt.Sprintf("receiver's stream %s ended %q, want reset (or never delivered)", sc.stream, rEnd))
		}
		if !cleanSession(rs) {
			bad = append(bad, fmt.Sprintf("receiver session ended %q: a reset stream does not abort the session", rs))
		}
	case wantSessionLost:
		// A Go initiator that closes first reports local-closed whether or
		// not the peer's close record ever arrived: it cannot claim one.
		if rs == kPeerClosed || !(rs == kLost || (rs == kLocalClosed && sc.recv == "c")) {
			bad = append(bad, fmt.Sprintf("receiver's session ended %q, want lost: a connection without a close record is never a clean close", rs))
		}
	case wantHandshakeFail:
		rc := recvSide.first("CONNECT", "")
		if !in(rc, "handshake", kTimeout, "unknown-peer") {
			bad = append(bad, fmt.Sprintf("receiving side's connect: %q, want a handshake failure or timeout", rc))
		}
		if r.resp.first("CONNECT", "") == "ok" {
			if sc.recv == "b" || sc.recv == "" {
				bad = append(bad, "the responder established a session from tampered handshake traffic")
			}
		}
		if n := len(r.resp.of("RECV", "")) + len(r.resp.of("DGRECV", "")); n > 0 && sc.recv != "c" {
			bad = append(bad, fmt.Sprintf("the responder delivered %d messages from a failed handshake", n))
		}
	}
	sort.Strings(bad)
	return bad
}

func joinBad(bad []string) string { return "  - " + strings.Join(bad, "\n  - ") }

// knownDefect is a product defect the harness found and that is not
// fixed here: a scenario that carries one is expected to violate its
// abort expectation (never an invariant) when the receiver is on sdk,
// and fails if it stops doing so (so a fix is noticed).
type knownDefect struct {
	id  string
	sdk string
	why string
	// racy: the defect shows only when the receiver is still waiting
	// when the session aborts, so a run that misses it is not a fix.
	racy bool
}

// partition splits bad into real failures and the violations a known
// defect excuses. A known defect that did not show is itself a failure.
func partition(sc *scenario, cc combo, bad []string) (fail, known []string) {
	rsdk := cc.resp
	if sc.recv == "c" {
		rsdk = cc.client
	}
	var d *knownDefect
	for i := range sc.known {
		if sc.known[i].sdk == rsdk {
			d = &sc.known[i]
		}
	}
	excused := 0
	for _, b := range bad {
		if d != nil && !strings.HasPrefix(b, "[invariant]") {
			known = append(known, fmt.Sprintf("KNOWN DEFECT %s (%s): %s", d.id, d.why, b))
			excused++
			continue
		}
		fail = append(fail, b)
	}
	if d != nil && excused == 0 && !d.racy {
		fail = append(fail, fmt.Sprintf("known defect %s no longer reproduces on the %s receiver: remove it from the scenario (%s)", d.id, d.sdk, d.why))
	}
	return fail, known
}
