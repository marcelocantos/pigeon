// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build csdke2e

package csdke2e

// 🎯T97.4: pairing ceremonies and session replays through the tamper
// relay.

import (
	"context"
	"crypto/ecdh"
	"crypto/rand"
	"errors"
	"fmt"
	"os"
	"strings"
	"testing"
	"time"

	"github.com/marcelocantos/pigeon"
	"github.com/marcelocantos/pigeon/crypto"
	"github.com/marcelocantos/pigeon/cwire"
	"github.com/marcelocantos/pigeon/pairing"
)

// pairOutcome is how one side's ceremony ended.
type pairOutcome struct {
	ok   bool
	kind string // "ok", "handshake", "timeout", ...
	code string
	rec  *crypto.PairingRecord
}

func pairKind(err error) string {
	switch {
	case err == nil:
		return "ok"
	case errors.Is(err, context.DeadlineExceeded):
		return kTimeout
	case errors.Is(err, cwire.ErrPairingHandshake), errors.Is(err, cwire.ErrPairingAborted), errors.Is(err, cwire.ErrPairingProtocol):
		return "handshake"
	case errors.Is(err, cwire.ErrPairingRejected):
		return "rejected"
	}
	if m := reRC.FindStringSubmatch(err.Error()); m != nil {
		var rc int
		fmt.Sscan(m[1], &rc)
		return rcConnectKind(rc)
	}
	if strings.Contains(err.Error(), "C ceremony failed") {
		return "handshake"
	}
	return "other:" + err.Error()
}

// pairWant is what a pairing tamper must end in.
type pairWant int

const (
	// pairBothFail: neither side stores a record.
	pairBothFail pairWant = iota
	// pairResponderFails: the responder stores nothing; the initiator,
	// which cannot know that its last record was tampered with, may have
	// finished (a relay can always cause a one-sided pairing by dropping
	// the final message: it is availability, not integrity).
	pairResponderFails
	// pairInitiatorFails: the initiator stores nothing; the responder,
	// which sent its record before the tamper, may have finished.
	pairInitiatorFails
	// pairOK: the ceremony completes with matching records.
	pairOK
)

type pairScenario struct {
	name  string
	rules []tamperRule
	want  pairWant
	seed  int64
}

func pairingScenarios() []*pairScenario {
	p := "primary"
	f := func(name string, w pairWant, rules ...tamperRule) *pairScenario {
		return &pairScenario{name: name, rules: rules, want: w, seed: scenarioSeed("pair-" + name)}
	}
	// Pairing's primary stream: initiator→responder [message 1, confirm,
	// verdict, close]; responder→initiator [message 2, verdict, close].
	return []*pairScenario{
		f("baseline", pairOK),
		f("delay-m1", pairOK, ra("c2b", p, 0, "delay", 300)),
		f("m1-flip", pairBothFail, ra("c2b", p, 0, "flip", -1)),
		f("m1-inject", pairBothFail, ra("c2b", p, 0, "inject", 96)),
		f("m1-truncate", pairBothFail, ra("c2b", p, 0, "truncate", 40)),
		f("m1-dup", pairBothFail, r("c2b", p, 0, "dup")),
		f("m2-flip", pairBothFail, ra("b2c", p, 0, "flip", -1)),
		f("m2-inject", pairBothFail, ra("b2c", p, 0, "inject", 48)),
		f("m2-truncate", pairBothFail, ra("b2c", p, 0, "truncate", 20)),
		f("confirm-flip", pairBothFail, ra("c2b", p, 1, "flip", -1)),
		// Dropped and the stream ended: the other side sees the cut.
		f("confirm-drop-fin", pairBothFail, r("c2b", p, 1, "drop"), r("c2b", p, 1, "fin")),
		f("confirm-dup", pairResponderFails, r("c2b", p, 1, "dup")),
		// A verdict is the last record its sender can stand behind: a
		// relay that tampers with it can leave the sender with a record
		// and the receiver without (a one-sided pairing is availability,
		// never a forged pairing), but the receiver never stores it.
		f("responder-verdict-flip", pairInitiatorFails, ra("b2c", p, 1, "flip", -1)),
		f("responder-verdict-drop-fin", pairInitiatorFails, r("b2c", p, 1, "drop"), r("b2c", p, 1, "fin")),
		f("initiator-verdict-flip", pairResponderFails, ra("c2b", p, 2, "flip", -1)),
		f("initiator-verdict-drop-fin", pairResponderFails, r("c2b", p, 2, "drop"), r("c2b", p, 2, "fin")),
	}
}

// runPairing runs one ceremony between an initiator and a responder
// through the tamper relay.
func runPairing(t *testing.T, ps *pairScenario, cc combo) (ini, resp pairOutcome, rep tamperReport, plan *tamperPlan) {
	t.Helper()
	relay := startTamperRelay(t)
	plan = &tamperPlan{Seed: ps.seed, Bridge: 1, Rules: ps.rules}
	relay.setPlan(plan)
	ctx, cancel := context.WithTimeout(context.Background(), 40*time.Second)
	defer cancel()
	dir := t.TempDir()

	// The responder.
	respCh := make(chan pairOutcome, 1)
	var token string
	switch cc.resp {
	case sdkGo:
		bid, err := crypto.NewFileIdentity(dir + "/responder.json")
		if err != nil {
			t.Fatal(err)
		}
		pairer, err := pairing.Register(ctx, &pairing.Args{Relay: relay.url, Identity: bid, TLS: clientTLS(t)})
		if err != nil {
			t.Fatal(err)
		}
		defer pairer.Close()
		cer, err := pairer.Accept(ctx)
		if err != nil {
			t.Fatal(err)
		}
		defer cer.Close()
		token = cer.Token
		go func() {
			code, err := cer.Code(ctx)
			if err != nil {
				respCh <- pairOutcome{kind: pairKind(err)}
				return
			}
			rec, err := cer.Confirm(ctx)
			respCh <- pairOutcome{ok: err == nil, kind: pairKind(err), code: code, rec: rec}
		}()
	case sdkC:
		priv, err := ecdh.X25519().GenerateKey(rand.Reader)
		if err != nil {
			t.Fatal(err)
		}
		cr, err := newCResponder(relay.host, relay.port, relay.url, priv, time.Now().Add(time.Minute))
		if err != nil {
			t.Fatal(err)
		}
		token = cr.token()
		go func() {
			out, err := cr.run(true)
			if err != nil {
				respCh <- pairOutcome{kind: pairKind(err)}
				return
			}
			respCh <- pairOutcome{ok: true, kind: "ok", code: out.code}
		}()
		defer cr.free()
	}

	// The initiator.
	switch cc.client {
	case sdkGo:
		cid, err := crypto.NewFileIdentity(dir + "/initiator.json")
		if err != nil {
			t.Fatal(err)
		}
		cer, err := pairing.Initiate(ctx, &pairing.InitiateArgs{Rendezvous: token, Identity: cid, TLS: clientTLS(t)})
		if err != nil {
			ini = pairOutcome{kind: pairKind(err)}
			break
		}
		defer cer.Close()
		code, err := cer.Code(ctx)
		if err != nil {
			ini = pairOutcome{kind: pairKind(err)}
			break
		}
		rec, err := cer.Confirm(ctx)
		ini = pairOutcome{ok: err == nil, kind: pairKind(err), code: code, rec: rec}
	case sdkC:
		priv, err := ecdh.X25519().GenerateKey(rand.Reader)
		if err != nil {
			t.Fatal(err)
		}
		out, err := cInitiate(relay.host, relay.port, token, priv, true)
		if err != nil {
			ini = pairOutcome{kind: pairKind(err)}
		} else {
			ini = pairOutcome{ok: true, kind: "ok", code: out.code}
		}
	}
	select {
	case resp = <-respCh:
	case <-time.After(45 * time.Second):
		resp = pairOutcome{kind: "HANG"}
		t.Errorf("the responder's ceremony did not end within 45s: a hang")
	}
	rep = relay.report()
	return
}

func pairVerdict(ps *pairScenario, ini, resp pairOutcome, rep tamperReport) []string {
	var bad []string
	if len(ps.rules) > 0 {
		if n := rep.count(ps.rules[0].Action); n == 0 {
			bad = append(bad, fmt.Sprintf("the tamper never fired: %v", rep.fired()))
		}
	}
	switch ps.want {
	case pairOK:
		if !ini.ok || !resp.ok {
			bad = append(bad, fmt.Sprintf("the ceremony failed: initiator %s, responder %s", ini.kind, resp.kind))
		} else if ini.code != resp.code {
			bad = append(bad, fmt.Sprintf("codes differ: %s vs %s", ini.code, resp.code))
		}
	case pairBothFail:
		if ini.ok {
			bad = append(bad, "the initiator stored a record from a tampered ceremony")
		}
		if resp.ok {
			bad = append(bad, "the responder stored a record from a tampered ceremony")
		}
	case pairResponderFails:
		if resp.ok {
			bad = append(bad, "the responder stored a record from a tampered ceremony")
		}
	case pairInitiatorFails:
		if ini.ok {
			bad = append(bad, "the initiator stored a record from a tampered ceremony")
		}
	}
	if !ps.okKind(ini) || !ps.okKind(resp) {
		bad = append(bad, fmt.Sprintf("an end reported an undocumented outcome: initiator %q, responder %q", ini.kind, resp.kind))
	}
	return bad
}

// okKind: a failed end reports a handshake failure or a timeout (section
// 14), never "ok" or a hang.
func (ps *pairScenario) okKind(o pairOutcome) bool {
	if o.ok {
		return ps.want != pairBothFail
	}
	return o.kind == "handshake" || o.kind == kTimeout || o.kind == "rejected" || strings.HasPrefix(o.kind, "other:rc")
}

// TestTamperPairing runs the pairing tamper classes between every pair
// of Go and C peers.
func TestTamperPairing(t *testing.T) {
	only := os.Getenv("TAMPER_ONLY")
	for _, ps := range pairingScenarios() {
		for _, cc := range tamperCombos() {
			name := "pair-" + ps.name + "/" + cc.client + "-" + cc.resp
			if only != "" && !strings.Contains(name, only) {
				continue
			}
			t.Run(name, func(t *testing.T) {
				t.Parallel()
				ini, resp, rep, plan := runPairing(t, ps, cc)
				if bad := pairVerdict(ps, ini, resp, rep); len(bad) > 0 {
					t.Errorf("TAMPER FAIL pair-%s %s\nseed: %d (TAMPER_SEED=%d)\nrerun: TAMPER_SEED=%d GOWORK=off go test -tags csdke2e -count=1 -run 'TestTamperPairing/%s' ./c/test/csdke2e/\nplan: %+v\nfired: %v\nviolations:\n%s\ninitiator: %s, responder: %s",
						ps.name, cc, ps.seed, baseSeed(), baseSeed(), name, plan, rep.fired(), joinBad(bad), ini.kind, resp.kind)
					return
				}
				t.Logf("TAMPER PASS pair-%-26s %s want=%d initiator=%s responder=%s fired=%v", ps.name, cc, ps.want, ini.kind, resp.kind, rep.fired())
			})
		}
	}
}

// --- A recorded session, played to the responder in place of the client ---

// startResponderN registers a responder that accepts len(logs) sessions
// in turn, each into its own log.
func startResponderN(t *testing.T, relay *tamperRelay, bond *interopBond, sdk string, logs []*wlog, bud workloadBudget) <-chan struct{} {
	t.Helper()
	done := make(chan struct{})
	switch sdk {
	case sdkGo:
		ctx, cancel := context.WithTimeout(context.Background(), 90*time.Second)
		t.Cleanup(cancel)
		l, _, err := pigeon.Register(ctx, &pigeon.RegisterArgs{
			Identity: bond.backendID,
			Pairing: func(peer string) (*crypto.PairingRecord, error) {
				if peer == bond.clientID.InstanceID() {
					return bond.backendGo, nil
				}
				return nil, fmt.Errorf("unknown client %s", peer)
			},
			Relay: relay.url, TLS: clientTLS(t), Datagrams: wlDgIDs, Streams: wlAllStreams,
		})
		if err != nil {
			t.Fatalf("pigeon.Register: %v", err)
		}
		t.Cleanup(func() { _ = l.Close() })
		for i := 0; i < 200 && l.ParkedListenCount() == 0; i++ {
			time.Sleep(10 * time.Millisecond)
		}
		go func() {
			defer close(done)
			for _, lg := range logs {
				sess, err := l.Accept(ctx)
				lg.add("CONNECT", "", connectKind(err))
				if err != nil {
					continue
				}
				runWorkload(false, &goPeer{sess}, lg, bud)
				_ = sess.Close()
			}
		}()
	case sdkC:
		resolver := func(id string) (*PairingRecord, bool) {
			if id != bond.clientID.InstanceID() {
				return nil, false
			}
			return bond.backendCView, true
		}
		l, err := registerBackend(relay.host, relay.port, bond.backendID.InstanceID(), wlDgIDs, resolver)
		if err != nil {
			t.Fatalf("registerBackend: %v", err)
		}
		go func() {
			defer close(done)
			defer l.Close()
			for _, lg := range logs {
				sess, rc := l.AcceptRC()
				lg.add("CONNECT", "", rcConnectKind(rc))
				if rc != 0 {
					continue
				}
				p, err := newCPeer(sess, nil, nil)
				if err != nil {
					lg.add("CONNECT", "", "other:"+err.Error())
					sess.Close()
					continue
				}
				runWorkload(false, p, lg, bud)
				sess.Close()
			}
		}()
	}
	return done
}

// TestTamperReplaySession records a genuine session through the relay,
// then plays that recording to the responder in place of a live client.
// The responder must never deliver a session or any data from it, and the
// live client, whose own traffic the relay discards, must not either.
func TestTamperReplaySession(t *testing.T) {
	only := os.Getenv("TAMPER_ONLY")
	for _, cc := range tamperCombos() {
		name := "replay-session/" + cc.client + "-" + cc.resp
		if only != "" && !strings.Contains(name, only) {
			continue
		}
		t.Run(name, func(t *testing.T) {
			t.Parallel()
			relay := startTamperRelay(t)
			bond := mintInteropBond(t, t.TempDir(), relay.url, "replay")
			seed := scenarioSeed("replay-session")
			genuine := &wlog{side: "client#1"}
			genuineResp := &wlog{side: "responder#1"}
			replayCli := &wlog{side: "client#2"}
			replayResp := &wlog{side: "responder#2"}
			bud := defaultBudget

			respDone := startResponderN(t, relay, bond, cc.resp, []*wlog{genuineResp, replayResp}, bud)
			relay.setPlan(&tamperPlan{Seed: seed, Bridge: 1})
			runClient(t, relay, bond, cc.client, genuine, bud)
			// The responder has finished the first session once it logs its end.
			for i := 0; i < 600 && genuineResp.first("SESSION", "") == ""; i++ {
				time.Sleep(50 * time.Millisecond)
			}
			relay.setPlan(&tamperPlan{Seed: seed, Bridge: 1, ReplayFrom: 1})
			runClient(t, relay, bond, cc.client, replayCli, bud)
			select {
			case <-respDone:
			case <-time.After(60 * time.Second):
				t.Errorf("the responder did not finish within 60s: a hang")
			}
			rep := relay.report()

			var bad []string
			bad = append(bad, invariants(genuine, genuineResp)...)
			if k := genuineResp.first("SESSION", ""); !cleanSession(k) {
				bad = append(bad, fmt.Sprintf("the genuine session ended %q, want a clean close", k))
			}
			if rep.count("replay_session") == 0 {
				bad = append(bad, fmt.Sprintf("the recording was never played: %v", rep.fired()))
			}
			if k := replayResp.first("CONNECT", ""); !in(k, "handshake", kTimeout, "unknown-peer") {
				bad = append(bad, fmt.Sprintf("the responder's Accept of the replay: %q, want a handshake failure", k))
			}
			if n := len(replayResp.of("RECV", "")) + len(replayResp.of("DGRECV", "")); n > 0 {
				bad = append(bad, fmt.Sprintf("[invariant] the responder delivered %d messages from a replayed session", n))
			}
			if n := len(replayCli.of("RECV", "")) + len(replayCli.of("DGRECV", "")); n > 0 {
				bad = append(bad, fmt.Sprintf("[invariant] the live client delivered %d messages from a replayed session", n))
			}
			if len(bad) > 0 {
				t.Errorf("TAMPER FAIL replay-session %s\nseed: %d (TAMPER_SEED=%d)\nrerun: TAMPER_SEED=%d GOWORK=off go test -tags csdke2e -count=1 -run 'TestTamperReplaySession/%s' ./c/test/csdke2e/\nfired: %v\nviolations:\n%s\nclient#2 connect=%s responder#2 connect=%s",
					cc, seed, baseSeed(), baseSeed(), cc.client+"-"+cc.resp, rep.fired(), joinBad(bad), replayCli.first("CONNECT", ""), replayResp.first("CONNECT", ""))
				return
			}
			t.Logf("TAMPER PASS replay-session %s: replay rejected: responder Accept=%s, live client connect=%s; %v",
				cc, replayResp.first("CONNECT", ""), replayCli.first("CONNECT", ""), rep.fired())
		})
	}
}
