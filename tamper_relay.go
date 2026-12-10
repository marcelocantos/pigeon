// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build pigeon_tamper

package pigeon

// 🎯T97.4: the misbehaving relay.
//
// This file exists only under the build tag pigeon_tamper. The shipped
// relay (go build ./cmd/pigeon) does not contain it: no symbol, no flag,
// no control endpoint. TestShippedRelayHasNoTamperSeam builds the relay
// both ways and proves it. With the tag, cmd/pigeon gains a
// -tamper-control flag; the tamper relay is that binary: the same
// servers, hub and bridge code as the shipped relay, with the hub's
// bridge tap (hub.tap, a nil func field in the shipped build that no
// non-test, untagged code assigns) set to the engine below.
//
// The engine wraps both ends of every bridge. Every frame the relay
// forwards between the two peers passes through a pipe that can drop,
// duplicate, reorder, delay, truncate, flip, inject, splice onto another
// stream, replay within the session, end a stream early, reset it and
// open a clone of a stream; the same pipes carry datagrams, with seeded
// loss, duplication, reordering and delay on top. A plan (JSON, posted
// to the control endpoint) says which; every random choice is drawn from
// the plan's seed, and the report names every action that fired so a
// harness can tell a tamper that happened from one that did not.
//
// A bridge's traffic is also recorded. A later plan can replay a
// recorded session to the backend in place of the live client.

import (
	"context"
	"encoding/binary"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"math/rand"
	"net/http"
	"strings"
	"sync"
	"sync/atomic"
	"time"

	"github.com/marcelocantos/pigeon/cwire"
)

// TamperRule is one tamper on one frame (or run of frames).
type TamperRule struct {
	// Dir is "c2b" (client to backend) or "b2c".
	Dir string `json:"dir"`
	// Chan names the carrier: "primary", "dg" (datagrams), "stream:<N>",
	// the stream whose cleartext number in its open frame is N (1, 2, 3
	// ... in the order an SDK opens its streams: stable whatever order
	// the relay happens to accept them in), or "stream:c<k>" /
	// "stream:b<k>", the k-th stream the relay accepted from the client /
	// backend.
	Chan string `json:"chan"`
	// N is the 0-based index of the frame within (Dir, Chan). The first
	// frame of a stream is its open frame.
	N int `json:"n"`
	// Count is how many consecutive frames the rule covers (default 1;
	// -1 means every frame from N on).
	Count int `json:"count,omitempty"`
	// Action: drop, dup, delay, reorder, truncate, flip, inject, replay,
	// splice, splicein, fin, reset, clone, stall, delayfin.
	//
	// stall waits before the relay reads frame N: what the peer sent
	// meanwhile sits unread, and a connection that closes during the wait
	// takes it along (🎯T97.13). It first waits until the chan Target of
	// the other direction has handled Count frames (so the stall starts
	// when the traffic it is meant to hold back is about to arrive), then
	// Arg ms. delayfin waits Arg ms before the relay reports the end of
	// the chan to the bridge, so the far end's FIN is late.
	Action string `json:"action"`
	// Arg: delay in ms; truncate length (0 = half); flip byte offset
	// (-1 = middle, -2 = the last byte, -3 the one before); inject length (0 = 32); replay index within the
	// same (Dir, Chan) recording.
	Arg int `json:"arg,omitempty"`
	// Target is the chan a spliced frame is delivered on (same Dir).
	Target string `json:"target,omitempty"`
}

// TamperStorm is seeded impairment of every datagram in one direction
// ("" = both).
type TamperStorm struct {
	Dir        string  `json:"dir,omitempty"`
	Loss       float64 `json:"loss,omitempty"`
	Dup        float64 `json:"dup,omitempty"`
	Reorder    float64 `json:"reorder,omitempty"`
	DelayMaxMs int     `json:"delay_max_ms,omitempty"`
}

// TamperPlan is what the relay does to one bridge.
type TamperPlan struct {
	Seed int64 `json:"seed"`
	// Bridge selects the bridge, counting from 1 after the plan was set;
	// 0 applies the plan to every bridge.
	Bridge int          `json:"bridge"`
	Rules  []TamperRule `json:"rules,omitempty"`
	Storm  *TamperStorm `json:"storm,omitempty"`
	// ReplayFrom, when > 0, is the ordinal (Tamper report) of a recorded
	// bridge whose client-to-backend traffic is played to the backend in
	// place of the live client's.
	ReplayFrom int `json:"replay_from,omitempty"`
}

// TamperEvent is one action that fired.
type TamperEvent struct {
	Bridge int    `json:"bridge"`
	Dir    string `json:"dir"`
	Chan   string `json:"chan"`
	N      int    `json:"n"`
	Action string `json:"action"`
	Detail string `json:"detail,omitempty"`
}

// TamperBridgeInfo summarises one bridge in the report.
type TamperBridgeInfo struct {
	Ordinal  int            `json:"ordinal"`
	Planned  bool           `json:"planned"`
	Seen     map[string]int `json:"seen"` // "<dir>/<chan>" -> frames read
	Recorded bool           `json:"recorded"`
}

// TamperReport is the control endpoint's GET /report.
type TamperReport struct {
	Plan    *TamperPlan        `json:"plan,omitempty"`
	Bridges []TamperBridgeInfo `json:"bridges"`
	Events  []TamperEvent      `json:"events"`
}

// Tamper is the engine: install it on a relay's hub, steer it through
// ControlHandler.
type Tamper struct {
	mu          sync.Mutex
	plan        *TamperPlan
	planBridges int
	bridges     []*tamperBridge
	events      []TamperEvent
}

// NewTamper returns an engine with no plan: every bridge passes through
// untouched (and is recorded).
func NewTamper() *Tamper { return &Tamper{} }

// Install sets the engine as the bridge tap of the relay's hub (shared
// with a QUICServer made from srv.Hub()).
func (t *Tamper) Install(srv *WebTransportServer) {
	h := srv.Hub()
	h.mu.Lock()
	h.tap = t.tap
	h.mu.Unlock()
}

// ControlHandler serves the control endpoint: POST /plan sets the plan
// (and restarts the bridge count), POST /clear removes it, GET /report
// returns the TamperReport.
func (t *Tamper) ControlHandler() http.Handler {
	mux := http.NewServeMux()
	mux.HandleFunc("/plan", func(w http.ResponseWriter, r *http.Request) {
		var p TamperPlan
		if err := json.NewDecoder(io.LimitReader(r.Body, 1<<20)).Decode(&p); err != nil {
			http.Error(w, err.Error(), http.StatusBadRequest)
			return
		}
		t.mu.Lock()
		t.plan, t.planBridges, t.events = &p, 0, nil
		t.mu.Unlock()
		w.WriteHeader(http.StatusNoContent)
	})
	mux.HandleFunc("/clear", func(w http.ResponseWriter, r *http.Request) {
		t.mu.Lock()
		t.plan, t.planBridges = nil, 0
		t.mu.Unlock()
		w.WriteHeader(http.StatusNoContent)
	})
	mux.HandleFunc("/report", func(w http.ResponseWriter, r *http.Request) {
		_ = json.NewEncoder(w).Encode(t.report())
	})
	return mux
}

func (t *Tamper) report() TamperReport {
	t.mu.Lock()
	defer t.mu.Unlock()
	rep := TamperReport{Plan: t.plan, Events: append([]TamperEvent{}, t.events...), Bridges: []TamperBridgeInfo{}}
	for _, b := range t.bridges {
		b.mu.Lock()
		info := TamperBridgeInfo{Ordinal: b.ordinal, Planned: b.plan != nil, Seen: map[string]int{}, Recorded: true}
		for k, v := range b.rec {
			info.Seen[k] = len(v)
		}
		b.mu.Unlock()
		rep.Bridges = append(rep.Bridges, info)
	}
	return rep
}

func (t *Tamper) fire(e TamperEvent) {
	t.mu.Lock()
	t.events = append(t.events, e)
	t.mu.Unlock()
}

// tap is the hub's bridge tap: it wraps both ends of one bridge.
func (t *Tamper) tap(client, backend relaySession) (relaySession, relaySession) {
	t.mu.Lock()
	b := &tamperBridge{t: t, ordinal: len(t.bridges) + 1, rec: map[string][][]byte{}, pipes: map[string]*tamperPipe{}, pending: map[string][]*tamperPair{}, opened: map[string]int{}}
	if t.plan != nil {
		t.planBridges++
		if t.plan.Bridge == 0 || t.plan.Bridge == t.planBridges {
			b.plan = t.plan
		}
	}
	t.bridges = append(t.bridges, b)
	var replay *tamperBridge
	if b.plan != nil && b.plan.ReplayFrom > 0 && b.plan.ReplayFrom <= len(t.bridges)-1 {
		replay = t.bridges[b.plan.ReplayFrom-1]
	}
	t.mu.Unlock()

	b.client = newTamperSession(b, client, "c")
	b.backend = newTamperSession(b, backend, "b")
	if replay != nil {
		b.client.replay = replay
		b.client.prim.read, b.client.dg.read = nil, nil // the recording stands in for the live client
		go b.client.drainLive()
	}
	return b.client, b.backend
}

type tamperBridge struct {
	t       *Tamper
	ordinal int
	plan    *TamperPlan

	client, backend *tamperSession

	mu      sync.Mutex
	rec     map[string][][]byte      // "<dir>/<chan>" -> frames as read from the source
	pipes   map[string]*tamperPipe   // "<dir>/<chan>" -> reader pipe
	pending map[string][]*tamperPair // role -> streams accepted there, not yet opened on the other side
	opened  map[string]int           // role -> streams accepted
}

func (b *tamperBridge) rng(dir string) *rand.Rand {
	off := int64(1)
	if dir == "b2c" {
		off = 2
	}
	var seed int64
	if b.plan != nil {
		seed = b.plan.Seed
	}
	return rand.New(rand.NewSource(seed*1000003 + int64(b.ordinal)*7919 + off))
}

func (b *tamperBridge) key(dir, ch string) string { return dir + "/" + ch }

// recordedFrame returns the original frame idx of (dir, ch), waiting up
// to wait for it to be seen.
func (b *tamperBridge) recordedFrame(dir, ch string, idx int, wait time.Duration) []byte {
	deadline := time.Now().Add(wait)
	for {
		var out []byte
		if p := b.pipeFor(dir, ch); p != nil {
			b.mu.Lock()
			fr := b.rec[b.key(p.dir, p.ch)]
			if idx < len(fr) {
				out = append([]byte(nil), fr[idx]...)
			}
			b.mu.Unlock()
		}
		if out != nil || time.Now().After(deadline) {
			return out
		}
		time.Sleep(5 * time.Millisecond)
	}
}

func (b *tamperBridge) pipeFor(dir, ch string) *tamperPipe {
	b.mu.Lock()
	defer b.mu.Unlock()
	if p := b.pipes[b.key(dir, ch)]; p != nil {
		return p
	}
	for _, p := range b.pipes {
		if p.dir == dir && p.is(ch) {
			return p
		}
	}
	return nil
}

// tamperSession wraps one end of a bridge.
type tamperSession struct {
	relaySession
	b    *tamperBridge
	role string // "c" or "b"
	dir  string // direction of what this end sends into the relay

	prim *tamperPipe
	dg   *tamperPipe

	replay *tamperBridge // client end only: play this recording instead of the live client
	// synthetic streams for a replay, handed out by AcceptStream
	repMu     sync.Mutex
	repStream []*tamperPipe
	repNext   int
}

func newTamperSession(b *tamperBridge, inner relaySession, role string) *tamperSession {
	dir := "c2b"
	if role == "b" {
		dir = "b2c"
	}
	s := &tamperSession{relaySession: inner, b: b, role: role, dir: dir}
	s.prim = b.newPipe(dir, "primary", func(ctx context.Context) ([]byte, error) { return inner.ReadMessage() })
	s.dg = b.newPipe(dir, "dg", func(ctx context.Context) ([]byte, error) { return inner.ReceiveDatagram(ctx) })
	s.dg.datagram = true
	s.dg.ctx = inner.Context()
	return s
}

func (s *tamperSession) ReadMessage() ([]byte, error) {
	if s.replay != nil && s.role == "c" {
		s.startReplayFeed()
	}
	return s.prim.next(nil)
}

func (s *tamperSession) ReceiveDatagram(ctx context.Context) ([]byte, error) {
	if s.replay != nil && s.role == "c" {
		s.startReplayFeed()
	}
	return s.dg.next(ctx)
}

// tamperPair is one bridged stream, seen from both directions. Its number
// is read from the cleartext of the opener's first frame.
type tamperPair struct {
	name  string // "stream:c<k>" or "stream:b<k>": the order the relay accepted it
	mu    sync.Mutex
	num   uint64
	known bool
}

func (pr *tamperPair) number() (uint64, bool) {
	pr.mu.Lock()
	defer pr.mu.Unlock()
	return pr.num, pr.known
}

func (s *tamperSession) AcceptStream(ctx context.Context) (readWriteCloserPair, error) {
	if s.replay != nil && s.role == "c" {
		s.startReplayFeed()
		return s.acceptReplayed(ctx)
	}
	in, err := s.relaySession.AcceptStream(ctx)
	if err != nil {
		return nil, err
	}
	b := s.b
	b.mu.Lock()
	b.opened[s.role]++
	pair := &tamperPair{name: fmt.Sprintf("stream:%s%d", s.role, b.opened[s.role])}
	b.pending[s.role] = append(b.pending[s.role], pair)
	b.mu.Unlock()
	return b.newStream(s.dir, pair, in), nil
}

func (s *tamperSession) OpenStream() (readWriteCloserPair, error) {
	in, err := s.relaySession.OpenStream()
	if err != nil {
		return nil, err
	}
	// The stream the other end opened toward us: same chan, other direction.
	other := "c"
	if s.role == "c" {
		other = "b"
	}
	b := s.b
	b.mu.Lock()
	var pair *tamperPair
	if q := b.pending[other]; len(q) > 0 {
		pair, b.pending[other] = q[0], q[1:]
	}
	b.mu.Unlock()
	if pair == nil {
		pair = &tamperPair{name: "stream:?"}
	}
	return b.newStream(s.dir, pair, in), nil
}

// drainLive discards what the live client sends while a recording is
// played in its place.
func (s *tamperSession) drainLive() {
	in := s.relaySession
	go func() {
		for {
			if _, err := in.ReadMessage(); err != nil {
				return
			}
		}
	}()
	go func() {
		for {
			if _, err := in.ReceiveDatagram(in.Context()); err != nil {
				return
			}
		}
	}()
	go func() {
		for {
			st, err := in.AcceptStream(in.Context())
			if err != nil {
				return
			}
			go func() {
				for {
					if _, err := st.ReadMessage(); err != nil {
						return
					}
				}
			}()
		}
	}()
}

func (s *tamperSession) startReplayFeed() {
	s.repMu.Lock()
	defer s.repMu.Unlock()
	if s.repStream != nil || s.repNext < 0 {
		return
	}
	src := s.replay
	src.mu.Lock()
	prim := append([][]byte(nil), src.rec[src.key("c2b", "primary")]...)
	dgs := append([][]byte(nil), src.rec[src.key("c2b", "dg")]...)
	type recStream struct {
		ch   string
		msgs [][]byte
	}
	var streams []recStream
	for k := 1; ; k++ {
		ch := fmt.Sprintf("stream:c%d", k)
		m, ok := src.rec[src.key("c2b", ch)]
		if !ok {
			break
		}
		streams = append(streams, recStream{ch, append([][]byte(nil), m...)})
	}
	src.mu.Unlock()
	s.repStream = []*tamperPipe{}
	b := s.b
	b.t.fire(TamperEvent{Bridge: b.ordinal, Dir: "c2b", Chan: "*", Action: "replay_session",
		Detail: fmt.Sprintf("from bridge %d: %d primary, %d streams, %d datagrams", src.ordinal, len(prim), len(streams), len(dgs))})
	go func() {
		for _, m := range prim {
			s.prim.push(item{msg: m})
		}
		s.prim.push(item{err: io.EOF})
	}()
	for _, st := range streams {
		p := b.newPipe("c2b", st.ch, nil)
		s.repStream = append(s.repStream, p)
		go func(msgs [][]byte) {
			for _, m := range msgs {
				p.push(item{msg: m})
			}
			p.push(item{err: io.EOF})
		}(st.msgs)
	}
	go func() {
		for _, m := range dgs {
			s.dg.push(item{msg: m})
			time.Sleep(2 * time.Millisecond)
		}
	}()
}

func (s *tamperSession) acceptReplayed(ctx context.Context) (readWriteCloserPair, error) {
	s.repMu.Lock()
	if s.repNext < len(s.repStream) {
		p := s.repStream[s.repNext]
		s.repNext++
		s.repMu.Unlock()
		b := s.b
		pair := &tamperPair{name: p.ch}
		p.pair = pair
		b.mu.Lock()
		b.pending["c"] = append(b.pending["c"], pair)
		b.mu.Unlock()
		return &tamperStream{pipe: p, inner: nil}, nil
	}
	s.repMu.Unlock()
	<-ctx.Done()
	return nil, ctx.Err()
}

// --- pipes --------------------------------------------------------------

type item struct {
	msg []byte
	err error
}

// tamperPipe carries the frames one source sends in one direction on one
// chan, through the plan, to the bridge pump that reads it.
type tamperPipe struct {
	b        *tamperBridge
	pair     *tamperPair // streams only
	dir, ch  string
	read     func(ctx context.Context) ([]byte, error)
	datagram bool
	ctx      context.Context

	out     chan item
	start   sync.Once
	n       int
	handled atomic.Int64 // n, readable from other pipes
	held    [][]byte     // reordered frames, released after the next frame
	rng     *rand.Rand
	stopped bool
}

func (b *tamperBridge) newPipe(dir, ch string, read func(ctx context.Context) ([]byte, error)) *tamperPipe {
	p := &tamperPipe{b: b, dir: dir, ch: ch, read: read, out: make(chan item, 4096), rng: b.rng(dir)}
	b.mu.Lock()
	b.pipes[b.key(dir, ch)] = p
	b.mu.Unlock()
	return p
}

func (b *tamperBridge) newStream(dir string, pair *tamperPair, inner readWriteCloserPair) *tamperStream {
	p := b.newPipe(dir, pair.name, func(context.Context) ([]byte, error) { return inner.ReadMessage() })
	p.pair = pair
	return &tamperStream{pipe: p, inner: inner}
}

func (p *tamperPipe) push(it item) {
	select {
	case p.out <- it:
	default:
		if !p.datagram {
			p.out <- it
		}
	}
}

// next returns the pipe's next frame.
func (p *tamperPipe) next(ctx context.Context) ([]byte, error) {
	if p.read != nil {
		p.start.Do(func() { go p.pump() })
	}
	var done <-chan struct{}
	if ctx != nil {
		done = ctx.Done()
	}
	select {
	case it := <-p.out:
		return it.msg, it.err
	case <-done:
		return nil, ctx.Err()
	}
}

func (p *tamperPipe) pump() {
	ctx := p.ctx
	if ctx == nil {
		ctx = context.Background()
	}
	for {
		p.stallBeforeRead()
		msg, err := p.read(ctx)
		if err != nil {
			p.delayEnd(err)
			for _, h := range p.held {
				p.push(item{msg: h})
			}
			p.held = nil
			p.push(item{err: err})
			return
		}
		if !p.handle(msg) {
			return
		}
	}
}

// stallBeforeRead waits before the relay reads frame p.n when a "stall"
// rule says so.
func (p *tamperPipe) stallBeforeRead() {
	plan := p.b.plan
	if plan == nil {
		return
	}
	for _, r := range plan.Rules {
		if r.Action == "stall" && r.Dir == p.dir && p.is(r.Chan) && r.N == p.n {
			if r.Target != "" {
				other := "b2c"
				if p.dir == "b2c" {
					other = "c2b"
				}
				for give := time.Now().Add(10 * time.Second); time.Now().Before(give); time.Sleep(2 * time.Millisecond) {
					if q := p.b.pipeFor(other, r.Target); q != nil && q.handled.Load() >= int64(r.Count) {
						break
					}
				}
			}
			p.b.t.fire(TamperEvent{Bridge: p.b.ordinal, Dir: p.dir, Chan: p.ch, N: p.n, Action: r.Action, Detail: fmt.Sprintf("%dms before the read", r.Arg)})
			time.Sleep(time.Duration(r.Arg) * time.Millisecond)
		}
	}
}

// delayEnd waits before an end of the chan (the peer's FIN, or its
// connection going away) reaches the bridge when a "delayfin" rule says so.
func (p *tamperPipe) delayEnd(err error) {
	plan := p.b.plan
	if plan == nil || !errors.Is(err, io.EOF) {
		return
	}
	for _, r := range plan.Rules {
		if r.Action == "delayfin" && r.Dir == p.dir && p.is(r.Chan) {
			p.b.t.fire(TamperEvent{Bridge: p.b.ordinal, Dir: p.dir, Chan: p.ch, N: p.n, Action: r.Action, Detail: fmt.Sprintf("%dms", r.Arg)})
			time.Sleep(time.Duration(r.Arg) * time.Millisecond)
		}
	}
}

// handle applies the plan to one frame. It returns false when the pipe
// has ended (fin, reset).
func (p *tamperPipe) handle(msg []byte) bool {
	b := p.b
	n := p.n
	p.n++
	p.handled.Add(1)
	// The opener's first frame starts with its stream number in the clear.
	if p.pair != nil && n == 0 && len(msg) >= 8 && p.dir == openerDir(p.pair.name) {
		p.pair.mu.Lock()
		if !p.pair.known {
			p.pair.num, p.pair.known = binary.LittleEndian.Uint64(msg[:8]), true
		}
		p.pair.mu.Unlock()
	}
	key := b.key(p.dir, p.ch)
	b.mu.Lock()
	b.rec[key] = append(b.rec[key], append([]byte(nil), msg...))
	recorded := b.rec[key]
	b.mu.Unlock()

	plan := b.plan
	if plan == nil {
		p.flush([][]byte{msg})
		return true
	}
	// A replay in place of the live client: the live frames never reach the pump.
	out := [][]byte{append([]byte(nil), msg...)}
	ended := false
	var endErr error
	hold := false
	fire := func(r TamperRule, detail string) {
		b.t.fire(TamperEvent{Bridge: b.ordinal, Dir: p.dir, Chan: p.ch, N: n, Action: r.Action, Detail: detail})
	}
	for _, r := range plan.Rules {
		if r.Dir != p.dir || !p.is(r.Chan) {
			continue
		}
		cnt := r.Count
		if cnt == 0 {
			cnt = 1
		}
		if n < r.N || (cnt > 0 && n >= r.N+cnt) {
			continue
		}
		switch r.Action {
		case "drop":
			out = nil
			fire(r, "")
		case "dup":
			out = append(out, out...)
			fire(r, "")
		case "delay":
			time.Sleep(time.Duration(r.Arg) * time.Millisecond)
			fire(r, fmt.Sprintf("%dms", r.Arg))
		case "reorder":
			hold = true
			fire(r, "held until the next frame")
		case "truncate":
			for i := range out {
				k := r.Arg
				if k <= 0 || k >= len(out[i]) {
					k = len(out[i]) / 2
				}
				out[i] = out[i][:k]
			}
			fire(r, fmt.Sprintf("cut to %d bytes", r.Arg))
		case "flip":
			for i := range out {
				off := r.Arg
				switch {
				case off == -1:
					off = len(out[i]) / 2
				case off < -1:
					off = len(out[i]) + off + 1 // -2 is the last byte
				}
				if off < 0 || off >= len(out[i]) {
					off = len(out[i]) / 2
				}
				if len(out[i]) > 0 {
					out[i][off] ^= 0x01
				}
				fire(r, fmt.Sprintf("byte %d of %d", off, len(out[i])))
			}
		case "inject":
			ln := r.Arg
			if ln <= 0 {
				ln = 32
			}
			junk := make([]byte, ln)
			p.rng.Read(junk)
			out = append([][]byte{junk}, out...)
			fire(r, fmt.Sprintf("%d random bytes before the frame", ln))
		case "replay":
			if r.Arg >= 0 && r.Arg < len(recorded) {
				out = append(out, append([]byte(nil), recorded[r.Arg]...))
				fire(r, fmt.Sprintf("frame %d again after this one", r.Arg))
			}
		case "splice":
			if t := b.pipeFor(p.dir, r.Target); t != nil {
				for _, o := range out {
					t.push(item{msg: o})
				}
				fire(r, "delivered on "+r.Target)
			} else {
				fire(r, "no such target "+r.Target+": dropped")
			}
			out = nil
		case "splicein":
			// Insert, before this frame, the original frame with the same
			// index (or Arg, when > 0) of another stream (Target) of the
			// same direction: a foreign frame in this stream's place.
			idx := n
			if r.Arg > 0 {
				idx = r.Arg
			}
			if f := b.recordedFrame(p.dir, r.Target, idx, 2*time.Second); f != nil {
				out = append([][]byte{f}, out...)
				fire(r, fmt.Sprintf("frame %d of %s inserted before this frame", idx, r.Target))
			} else {
				fire(r, "no frame to insert from "+r.Target)
			}
		case "fin":
			ended, endErr = true, io.EOF
			fire(r, "stream ended after this frame")
		case "reset":
			out = nil
			ended, endErr = true, fmt.Errorf("tamper reset: %w", cwire.ErrStreamReset)
			fire(r, "stream reset")
		case "clone":
			// Open a second stream toward the destination and write this
			// frame on it: the open frame of a stream, twice.
			dst := b.backend
			if p.dir == "b2c" {
				dst = b.client
			}
			if len(out) == 0 {
				continue
			}
			go func(frame []byte) {
				st, err := dst.relaySession.OpenStream()
				if err != nil {
					return
				}
				_ = st.WriteMessage(frame)
			}(append([]byte(nil), out[0]...))
			fire(r, "frame written on a second stream")
		}
	}
	if st := plan.Storm; st != nil && p.datagram && (st.Dir == "" || st.Dir == p.dir) {
		if p.rng.Float64() < st.Loss {
			out = nil
			b.t.fire(TamperEvent{Bridge: b.ordinal, Dir: p.dir, Chan: p.ch, N: n, Action: "storm-loss"})
		} else {
			if p.rng.Float64() < st.Dup {
				out = append(out, out...)
				b.t.fire(TamperEvent{Bridge: b.ordinal, Dir: p.dir, Chan: p.ch, N: n, Action: "storm-dup"})
			}
			if p.rng.Float64() < st.Reorder {
				hold = true
				b.t.fire(TamperEvent{Bridge: b.ordinal, Dir: p.dir, Chan: p.ch, N: n, Action: "storm-reorder"})
			}
			if st.DelayMaxMs > 0 {
				// A delayed datagram is emitted later, on its own timer, so
				// it can overtake or be overtaken by its neighbours.
				d := time.Duration(p.rng.Intn(st.DelayMaxMs+1)) * time.Millisecond
				frames := out
				out = nil
				time.AfterFunc(d, func() { p.flush(frames) })
			}
		}
	}
	if hold {
		p.held = append(p.held, out...)
		out = nil
	} else if len(p.held) > 0 && len(out) > 0 {
		out = append(out, p.held...)
		p.held = nil
	}
	p.flush(out)
	if ended {
		for _, h := range p.held {
			p.push(item{msg: h})
		}
		p.held = nil
		p.push(item{err: endErr})
		return false
	}
	return true
}

// openerDir is the direction the opener of a stream (named by the order
// the relay accepted it) sends in.
func openerDir(name string) string {
	if strings.HasPrefix(name, "stream:b") {
		return "b2c"
	}
	return "c2b"
}

// is reports whether name names this pipe's carrier.
func (p *tamperPipe) is(name string) bool {
	if name == p.ch {
		return true
	}
	if p.pair != nil {
		if num, ok := p.pair.number(); ok && name == fmt.Sprintf("stream:%d", num) {
			return true
		}
	}
	return false
}

func (p *tamperPipe) flush(frames [][]byte) {
	for _, f := range frames {
		p.push(item{msg: f})
	}
}

// --- streams ------------------------------------------------------------

// tamperStream is a bridged stream end: reads come through the pipe,
// writes go straight to the inner stream.
type tamperStream struct {
	pipe  *tamperPipe
	inner readWriteCloserPair // nil for a replayed (synthetic) stream
}

func (s *tamperStream) ReadMessage() ([]byte, error) { return s.pipe.next(nil) }

func (s *tamperStream) WriteMessage(m []byte) error {
	if s.inner == nil {
		return nil
	}
	return s.inner.WriteMessage(m)
}

func (s *tamperStream) Close() error {
	if s.inner == nil {
		return nil
	}
	return s.inner.Close()
}

func (s *tamperStream) CloseWrite() error { closeWritePair(s.inner); return nil }
func (s *tamperStream) Reset() error      { resetPair(s.inner); return nil }
func (s *tamperStream) StopReading()      { stopReadingPair(s.inner) }
func (s *tamperStream) WriteEnded() <-chan struct{} {
	if w, ok := s.inner.(writeEnder); ok {
		return w.WriteEnded()
	}
	return nil
}

var _ streamCtl = (*tamperStream)(nil)

// ParseTamperPlan decodes a plan, for callers that read one from a file.
func ParseTamperPlan(b []byte) (*TamperPlan, error) {
	var p TamperPlan
	if err := json.Unmarshal(b, &p); err != nil {
		return nil, err
	}
	for _, r := range p.Rules {
		if r.Dir != "c2b" && r.Dir != "b2c" {
			return nil, fmt.Errorf("rule dir %q", r.Dir)
		}
		if !strings.HasPrefix(r.Chan, "stream:") && r.Chan != "primary" && r.Chan != "dg" {
			return nil, fmt.Errorf("rule chan %q", r.Chan)
		}
	}
	return &p, nil
}
