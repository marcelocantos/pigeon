// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build csdke2e && pigeon_tamper

package csdke2e

// 🎯T97.4: the workload every peer runs through the misbehaving relay,
// and the log it keeps. Both sides log what they handed to the SDK to
// send (SEND) and what the SDK handed back to the application (RECV),
// per stream and per datagram channel, and how each stream and the
// session ended (END, SESSION). tamper_check_test.go compares the logs;
// the oracle never looks at "no crash".
//
// The workload is the same for every SDK (the process clients of
// tamper_client.go run it too): two streams s1 and s2, WL_MSGS messages
// each way on each, then a close; two datagram channels d1 and d2,
// WL_DGS datagrams each way on each, paced. A payload names its sender,
// its stream or channel and its index, so the checker can tell a forged
// payload from a misplaced, repeated or reordered one.

import (
	"fmt"
	"sort"
	"strconv"
	"strings"
	"sync"
	"time"
)

const (
	wlMsgs = 8  // messages per stream per direction
	wlDgs  = 48 // datagrams per channel per direction
	// wlDgSettle is how long a C peer keeps reading a channel after its
	// last round of datagrams before it calls the channel quiet.
	wlDgSettle = 100 * time.Millisecond
	// wlResponderReady bounds how long an initiator waits for the
	// responder's first stream message before it sends datagrams.
	wlResponderReady = 2 * time.Second
)

var (
	wlStreams  = []string{"s1", "s2"}
	wlChannels = []string{"d1", "d2"}
	wlDgIDs    = map[string]uint64{"d1": 1, "d2": 2}
)

// wlBarrier names the barrier stream (see runWorkload); responders admit it.
const wlBarrier = "sync"

var wlAllStreams = []string{"s1", "s2", wlBarrier}

// filler is deterministic text of n bytes.
func filler(n, seed int) string {
	b := make([]byte, n)
	for i := range b {
		b[i] = byte('a' + (i*7+seed)%26)
	}
	return string(b)
}

// streamPayload is message j sent by sender ("c" or "b") on a stream.
func streamPayload(sender, stream string, j int) string {
	return fmt.Sprintf("%s|%s|%d|%s", sender, stream, j, filler(20+(j*53)%600, j))
}

// dgPayload is datagram j sent by sender on a channel.
func dgPayload(sender, ch string, j int) string {
	return fmt.Sprintf("%s|%s|%d|%s", sender, ch, j, filler(20+(j%30)*8, j))
}

// parsePayload splits a payload into sender, stream or channel, index.
func parsePayload(p string) (sender, ch string, idx int, ok bool) {
	parts := strings.SplitN(p, "|", 4)
	if len(parts) != 4 {
		return "", "", 0, false
	}
	n, err := strconv.Atoi(parts[2])
	if err != nil {
		return "", "", 0, false
	}
	return parts[0], parts[1], n, true
}

// logEntry is one thing a peer did or saw.
type logEntry struct {
	at      time.Time
	kind    string // SEND SENDCLOSE SENDERR RECV END EXTRA CONNECT SESSION DGSEND DGRECV
	ch      string // stream or channel
	payload string // payload, or the kind of an END / SENDERR / SESSION / CONNECT
}

type wlog struct {
	side string
	mu   sync.Mutex
	ents []logEntry
}

func (l *wlog) add(kind, ch, payload string) {
	l.mu.Lock()
	l.ents = append(l.ents, logEntry{time.Now(), kind, ch, payload})
	l.mu.Unlock()
}

func (l *wlog) of(kind, ch string) []string {
	l.mu.Lock()
	defer l.mu.Unlock()
	var out []string
	for _, e := range l.ents {
		if e.kind == kind && (ch == "" || e.ch == ch) {
			out = append(out, e.payload)
		}
	}
	return out
}

// first returns the payload of the first entry of kind (and ch), or "".
func (l *wlog) first(kind, ch string) string {
	if v := l.of(kind, ch); len(v) > 0 {
		return v[0]
	}
	return ""
}

func (l *wlog) dump() string {
	l.mu.Lock()
	defer l.mu.Unlock()
	var b strings.Builder
	sent := map[string]int{}
	for _, e := range l.ents {
		if e.kind == "SEND" || e.kind == "DGSEND" || e.kind == "DGRECV" || e.kind == "RECV" {
			sent[e.kind+" "+e.ch]++
			continue
		}
		p := e.payload
		if len(p) > 40 {
			p = p[:40] + "…"
		}
		fmt.Fprintf(&b, "  %s +%5dms %-9s %-3s %s\n", l.side, e.at.Sub(l.ents[0].at).Milliseconds(), e.kind, e.ch, p)
	}
	keys := make([]string, 0, len(sent))
	for k := range sent {
		keys = append(keys, k)
	}
	sort.Strings(keys)
	for _, k := range keys {
		fmt.Fprintf(&b, "  %s %s x%d\n", l.side, k, sent[k])
	}
	return b.String()
}

// The kinds a peer reports for the end of a stream, a read and a session.
const (
	kEOF       = "eof"       // the peer's verified close record
	kTruncated = "truncated" // the stream ended without a close record
	kReset     = "reset"
	kAuth      = "auth" // a record failed authentication (session aborted)
	kProtocol  = "protocol"
	kAborted   = "aborted"
	kLost      = "lost" // the connection ended without a close record
	kTimeout   = "timeout"

	kPeerClosed  = "peer-closed"  // session: the peer's verified close record
	kLocalClosed = "local-closed" // session: this side closed first
	kStillOpen   = "still-open"   // session: not ended within the bound
)

// peer is one end of a session, over the Go or the C SDK (or, for the
// process clients, nothing: they run the same workload themselves).
type peer interface {
	open(name string) (pstream, string)
	accept(name string, within time.Duration) (pstream, string)
	dgSend(ch string, payload []byte) string
	dgRecv(ch string, within time.Duration) ([]byte, string) // kind "" = data
	// finish ends the session: an initiator closes it (the close record);
	// a responder waits for the peer's. Returns how the session ended.
	finish(initiator bool, within time.Duration) string
	free()
}

// dgAccounter is implemented by a peer that can say what became of the
// datagrams that reached its transport (the C peer). runWorkload logs it
// when the datagrams are done as DGACCT, and the verdict uses it to tell a
// datagram the transport's bounded queue dropped from one the SDK lost.
type dgAccounter interface {
	dgAccount() (arrived, queued, dropped uint64)
}

type pstream interface {
	send(payload []byte) string // "" or a kind
	closeWrite() string
	recv(within time.Duration) ([]byte, string) // kind "" = data
}

// WorkloadBudget bounds every wait of one peer's run.
type workloadBudget struct {
	stream time.Duration // phase D: reading the streams to their ends
	accept time.Duration // phase A: accepting a stream
	finish time.Duration // phase F
}

// defaultBudget is generous: every wait here is a bound, not a pace, and a
// machine with no CPU to spare (a shared CI runner, a laptop mid-build)
// stretches an exchange of milliseconds by seconds.
var defaultBudget = workloadBudget{stream: 12 * time.Second, accept: 12 * time.Second, finish: 10 * time.Second}

// acceptEach accepts the streams named names, in whatever order they come,
// within the budget: it returns the streams it got and, for each name it
// did not, how that ended. A responder that waited for one name for the
// whole budget before it asked for the next would let a stream that is
// there expire at the rendezvous window (2 s, then reset) while it waits for
// one that never comes, which is what a reset that arrives before a stream's
// first frame is accepted makes of the first (the stream is discarded and
// never delivered). One such run left a responder waiting 12 s for s1,
// then s2 and the barrier were gone, 36 s in, and its Swift client, which
// has no receive deadline, waited for the responder's datagrams until
// it was killed.
func acceptEach(p peer, names []string, within time.Duration) (map[string]pstream, map[string]string) {
	got := map[string]pstream{}
	ends := map[string]string{}
	if _, ok := p.(*goPeer); ok {
		// Go's AcceptStream is built for concurrent waiters, and a short
		// accept that times out races the stream it abandons (the SDK resets
		// a stream that arrives as its waiter is cancelled): one waiter
		// per name, each for the whole budget.
		var mu sync.Mutex
		var wg sync.WaitGroup
		for _, name := range names {
			wg.Add(1)
			go func() {
				defer wg.Done()
				st, kind := p.accept(name, within)
				mu.Lock()
				defer mu.Unlock()
				if kind == "" {
					got[name] = st
				} else {
					ends[name] = kind
				}
			}()
		}
		wg.Wait()
		return got, ends
	}
	// A C session takes one call at a time: ask for each name in turn, in
	// short slices, until every name has a stream or an end.
	deadline := time.Now().Add(within)
	for len(got)+len(ends) < len(names) {
		for _, name := range names {
			if got[name] != nil || ends[name] != "" {
				continue
			}
			left := time.Until(deadline)
			if left <= 0 {
				ends[name] = kTimeout
				continue
			}
			slice := 200 * time.Millisecond
			if left < slice {
				slice = left
			}
			st, kind := p.accept(name, slice)
			switch kind {
			case "":
				got[name] = st
			case kTimeout: // not yet
			default:
				ends[name] = kind
			}
		}
	}
	return got, ends
}

// runWorkload is one peer's whole run, after its session exists.
func runWorkload(initiator bool, p peer, lg *wlog, bud workloadBudget) {
	me := "b"
	if initiator {
		me = "c"
	}
	streams := map[string]pstream{}
	var barrier pstream
	if initiator {
		for _, name := range wlStreams {
			st, kind := p.open(name)
			if kind != "" {
				lg.add("END", name, "open:"+kind)
				continue
			}
			streams[name] = st
		}
		// A barrier stream, so the initiator does not close the session
		// before the responder has read everything: the responder says
		// "done" on it once it has.
		var kind string
		if barrier, kind = p.open(wlBarrier); kind != "" {
			lg.add("END", wlBarrier, "open:"+kind)
			barrier = nil
		}
	} else {
		got, ends := acceptEach(p, append(append([]string{}, wlStreams...), wlBarrier), bud.accept)
		for _, name := range wlStreams {
			if kind := ends[name]; kind != "" {
				lg.add("END", name, "open:"+kind)
			} else {
				streams[name] = got[name]
			}
		}
		if kind := ends[wlBarrier]; kind != "" {
			lg.add("END", wlBarrier, "open:"+kind)
		} else {
			barrier = got[wlBarrier]
		}
	}

	// B: the streams' messages, interleaved, then each stream's close.
	sendOK := map[string]bool{}
	for name := range streams {
		sendOK[name] = true
	}
	for j := 0; j < wlMsgs; j++ {
		for _, name := range wlStreams {
			st := streams[name]
			if st == nil || !sendOK[name] {
				continue
			}
			pl := streamPayload(me, name, j)
			lg.add("SEND", name, pl)
			if kind := st.send([]byte(pl)); kind != "" {
				lg.add("SENDERR", name, kind)
				sendOK[name] = false
			}
		}
	}
	for _, name := range wlStreams {
		if st := streams[name]; st != nil && sendOK[name] {
			if kind := st.closeWrite(); kind != "" {
				lg.add("SENDERR", name, "close:"+kind)
			} else {
				lg.add("SENDCLOSE", name, "")
			}
		}
	}

	// A responder drops every datagram until its confirm record verifies
	// (section 7), so an initiator that sends the moment it connects can
	// lose its first ones to the race with the relay. A stream message from
	// the responder exists only once the responder's session does: wait for
	// the first before any datagram goes out. The wait is bounded, and a
	// stream that never delivers one (a tampered scenario) is read again in D.
	streamDone := map[string]bool{}
	if initiator {
		for _, name := range wlStreams {
			st := streams[name]
			if st == nil {
				continue
			}
			b, kind := st.recv(wlResponderReady)
			switch kind {
			case "":
				lg.add("RECV", name, string(b))
			case kTimeout:
			default:
				lg.add("END", name, kind)
				streamDone[name] = true
			}
			break
		}
	}

	// C: the datagrams, paced, receiving as it goes.
	// recvDg drains the channels until a whole pass over them is quiet for
	// within. A C peer delivers only while it is inside a call, and its
	// datagram queue is short, so the sender paces and the receiver polls
	// every round. It takes one datagram of each channel per pass rather
	// than draining one channel before the next: a receive of one channel
	// that reads a datagram of the other parks it in the session's hold for
	// that channel, which keeps PIGEON_SESSION_DATAGRAM_QUEUE (16) parts
	// and drops the oldest, counted. Draining d1 to the end of a backlog
	// (a receiver the machine has not scheduled for a while finds many
	// datagrams waiting) put every d2 datagram of that stretch in the hold:
	// a run lost seven of d2's 48 that way, and under load more.
	recvDg := func(within time.Duration) {
		for {
			got := false
			for _, ch := range wlChannels {
				b, kind := p.dgRecv(ch, within)
				if kind != "" {
					continue
				}
				lg.add("DGRECV", ch, string(b))
				got = true
			}
			if !got {
				return
			}
		}
	}
	for j := 0; j < wlDgs; j++ {
		for _, ch := range wlChannels {
			pl := dgPayload(me, ch, j)
			lg.add("DGSEND", ch, pl)
			if kind := p.dgSend(ch, []byte(pl)); kind != "" {
				lg.add("SENDERR", ch, "dg:"+kind)
			}
		}
		recvDg(3 * time.Millisecond)
	}
	// The last datagrams are still in flight: a C peer reads only inside a
	// call, so it settles once, after the last round, for what has not
	// arrived yet (what its transport holds stays there until a read).
	recvDg(wlDgSettle)

	// D: read every stream to its end.
	deadline := time.Now().Add(bud.stream)
	for _, name := range wlStreams {
		st := streams[name]
		if st == nil || streamDone[name] {
			continue
		}
		for {
			left := time.Until(deadline)
			if left <= 0 {
				lg.add("END", name, kTimeout)
				break
			}
			if left > 5*time.Second {
				left = 5 * time.Second
			}
			b, kind := st.recv(left)
			if kind == "" {
				lg.add("RECV", name, string(b))
				continue
			}
			lg.add("END", name, kind)
			if kind == kEOF {
				// Anything after the close record aborts the session
				// (section 11.7), but only a read looks: read once more.
				b, k := st.recv(300 * time.Millisecond)
				if k == "" {
					lg.add("RECV", name, string(b))
				} else {
					lg.add("AFTER", name, k)
				}
			}
			break
		}
	}

	// E: the datagrams still in flight, and any stream the relay made up.
	for i := 0; i < 8; i++ {
		recvDg(50 * time.Millisecond)
	}
	if !initiator {
		for _, name := range wlStreams {
			if st, kind := p.accept(name, 200*time.Millisecond); kind == "" {
				lg.add("EXTRA", name, "a second stream named "+name+" was delivered")
				_ = st
			}
		}
	}

	// The datagrams are done: settle the transport's count of what reached it.
	if a, ok := p.(dgAccounter); ok {
		arrived, queued, dropped := a.dgAccount()
		lg.add("DGACCT", "", fmt.Sprintf("arrived=%d queued=%d dropped=%d", arrived, queued, dropped))
	}

	// The barrier: the responder is done reading; the initiator waits for
	// that before it closes the session.
	if barrier != nil {
		if initiator {
			b, kind := barrier.recv(bud.stream)
			if kind == "" {
				lg.add("RECV", wlBarrier, string(b))
			} else {
				lg.add("END", wlBarrier, kind)
			}
		} else {
			if kind := barrier.send([]byte("done")); kind != "" {
				lg.add("SENDERR", wlBarrier, kind)
			}
			_ = barrier.closeWrite()
		}
	}

	// F: the session's end.
	lg.add("SESSION", "", p.finish(initiator, bud.finish))
}
