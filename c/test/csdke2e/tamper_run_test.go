// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build csdke2e && pigeon_tamper

package csdke2e

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"hash/fnv"
	"os"
	"regexp"
	"strconv"
	"strings"
	"testing"
	"time"

	"github.com/marcelocantos/pigeon"
	"github.com/marcelocantos/pigeon/crypto"
)

// 🎯T97.4: one tampered session between a client and a responder, each
// over the Go or the C SDK, through the tamper relay.

// scenario is one tamper class on one direction.
type scenario struct {
	name   string
	rules  []tamperRule
	storm  *tamperStorm
	want   want
	stream string // the tampered stream, for truncated/reset
	recv   string // the receiver of the tampered direction: "b" or "c"
	fires  []string
	// datagram delivery bounds (given the datagrams sent in the tampered direction)
	minDg, maxDg func(sent int) int
	budget       *workloadBudget
	seed         int64
	known        []knownDefect
}

type runResult struct {
	cli, resp *wlog
	report    tamperReport
	plan      *tamperPlan
	relayLog  string
	// notes are facts the verdict relied on that a passing run should still
	// show (a datagram the transport's queue dropped).
	notes []string
}

// baseSeed is TAMPER_SEED (default 1); every random choice of a run
// derives from it and the scenario's name, and a failure prints it.
func baseSeed() int64 {
	if s := os.Getenv("TAMPER_SEED"); s != "" {
		if n, err := strconv.ParseInt(s, 10, 64); err == nil {
			return n
		}
	}
	return 1
}

func scenarioSeed(name string) int64 {
	h := fnv.New32a()
	_, _ = h.Write([]byte(name))
	return baseSeed()*1_000_003 + int64(h.Sum32()%100_003)
}

var reRC = regexp.MustCompile(`\((-?\d+)\)`)

// connectKind classifies the error of a connect or an accept.
func connectKind(err error) string {
	switch {
	case err == nil:
		return "ok"
	case errors.Is(err, pigeon.ErrUnknownPeer):
		return "unknown-peer"
	case errors.Is(err, pigeon.ErrHandshake):
		return "handshake"
	case errors.Is(err, context.DeadlineExceeded):
		return kTimeout
	}
	if m := reRC.FindStringSubmatch(err.Error()); m != nil {
		rc, _ := strconv.Atoi(m[1])
		return rcConnectKind(rc)
	}
	return "other:" + err.Error()
}

func rcConnectKind(rc int) string {
	switch rc {
	case 0:
		return "ok"
	case cErrHandshake:
		return "handshake"
	case cErrTimeout:
		return kTimeout
	case cErrUnknownPeer:
		return "unknown-peer"
	}
	return fmt.Sprintf("other:rc%d", rc)
}

const (
	sdkGo = "go"
	sdkC  = "c"
)

// combo is the client's and the responder's SDK.
type combo struct{ client, resp string }

func (c combo) String() string { return c.client + "→" + c.resp }

// startResponder registers a responder on the relay and runs its side of
// one session in the background. The returned channel closes when it is
// done.
func startResponder(t *testing.T, relay *tamperRelay, bond *interopBond, sdk string, lg *wlog, bud workloadBudget) <-chan struct{} {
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
			Relay:     relay.url,
			TLS:       clientTLS(t),
			Datagrams: wlDgIDs,
			Streams:   wlAllStreams,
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
			sess, err := l.Accept(ctx)
			k := connectKind(err)
			lg.add("CONNECT", "", k)
			if err != nil {
				return
			}
			runWorkload(false, &goPeer{sess}, lg, bud)
			_ = sess.Close()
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
			sess, rc := l.AcceptRC()
			lg.add("CONNECT", "", rcConnectKind(rc))
			if rc != 0 {
				l.Close()
				return
			}
			p, err := newCPeer(sess, nil, l)
			if err != nil {
				lg.add("CONNECT", "", "other:"+err.Error())
				sess.Close()
				l.Close()
				return
			}
			runWorkload(false, p, lg, bud)
			p.free()
		}()
	default:
		t.Fatalf("unknown responder SDK %q", sdk)
	}
	return done
}

// runClient connects a client and runs its side of the workload.
func runClient(t *testing.T, relay *tamperRelay, bond *interopBond, sdk string, lg *wlog, bud workloadBudget) {
	t.Helper()
	switch sdk {
	case sdkGo:
		ctx, cancel := context.WithTimeout(context.Background(), 30*time.Second)
		defer cancel()
		sess, err := pigeon.Connect(ctx, &pigeon.ConnectArgs{Record: bond.clientGo, Identity: bond.clientID, TLS: clientTLS(t), Datagrams: wlDgIDs})
		lg.add("CONNECT", "", connectKind(err))
		if err != nil {
			return
		}
		runWorkload(true, &goPeer{sess}, lg, bud)
		_ = sess.Close()
	case sdkC:
		conn, err := connectClient(relay.host, relay.port, bond.backendID.InstanceID(), bond.clientID.InstanceID(), bond.clientCView, wlDgIDs)
		lg.add("CONNECT", "", connectKind(err))
		if err != nil {
			return
		}
		p, err := newCPeer(conn.Session(), conn, nil)
		if err != nil {
			lg.add("CONNECT", "", "other:"+err.Error())
			conn.Close()
			return
		}
		runWorkload(true, p, lg, bud)
		p.free()
	default:
		t.Fatalf("unknown client SDK %q", sdk)
	}
}

// runScenario runs sc once between cc.client and cc.resp.
func runScenario(t *testing.T, sc *scenario, cc combo) (*runResult, []string) {
	t.Helper()
	t0 := time.Now()
	lap := func(what string) { t.Logf("lap %-10s +%dms", what, time.Since(t0).Milliseconds()) }
	relay := startTamperRelay(t)
	lap("relay")
	bond := mintInteropBond(t, t.TempDir(), relay.url, "tamper")
	bud := defaultBudget
	if sc.budget != nil {
		bud = *sc.budget
	}
	plan := &tamperPlan{Seed: sc.seed, Bridge: 1, Rules: sc.rules, Storm: sc.storm}
	relay.setPlan(plan)
	res := &runResult{cli: &wlog{side: "client"}, resp: &wlog{side: "responder"}, plan: plan}

	respDone := startResponder(t, relay, bond, cc.resp, res.resp, bud)
	lap("responder")
	runClient(t, relay, bond, cc.client, res.cli, bud)
	lap("client")
	select {
	case <-respDone:
	case <-time.After(60 * time.Second):
		res.resp.add("CONNECT", "", "HANG")
		t.Errorf("the responder did not finish within 60s after the client: a hang")
	}
	lap("resp done")
	res.report = relay.report()
	if b, err := os.ReadFile(relay.log); err == nil {
		res.relayLog = string(b)
	}
	fail, known := partition(sc, cc, verdict(sc, cc, res))
	for _, k := range known {
		t.Log(k)
	}
	for _, n := range res.notes {
		t.Log("TAMPER NOTE " + sc.name + ": " + n)
	}
	return res, fail
}

// failReport is what a failing run prints: enough to rerun it.
func failReport(t *testing.T, sc *scenario, cc combo, res *runResult, bad []string, runName string) {
	t.Helper()
	pj, _ := json.Marshal(res.plan)
	var b strings.Builder
	fmt.Fprintf(&b, "TAMPER FAIL %s %s\n", sc.name, cc)
	fmt.Fprintf(&b, "seed: %d (TAMPER_SEED=%d)\n", sc.seed, baseSeed())
	fmt.Fprintf(&b, "rerun: TAMPER_SEED=%d GOWORK=off go test -tags csdke2e -count=1 -run '%s' ./c/test/csdke2e/\n", baseSeed(), runName)
	fmt.Fprintf(&b, "plan: %s\n", pj)
	fmt.Fprintf(&b, "fired: %v\n", res.report.fired())
	fmt.Fprintf(&b, "violations:\n%s\n", joinBad(bad))
	fmt.Fprintf(&b, "client connect=%s session=%s; responder connect=%s session=%s\n",
		res.cli.first("CONNECT", ""), res.cli.first("SESSION", ""), res.resp.first("CONNECT", ""), res.resp.first("SESSION", ""))
	for _, side := range []*wlog{res.cli, res.resp} {
		for _, name := range wlStreams {
			fmt.Fprintf(&b, "  %s stream %s: sent %d, delivered %d, end=%s\n", side.side, name, len(side.of("SEND", name)),
				len(side.of("RECV", name)), side.first("END", name))
		}
	}
	if os.Getenv("TAMPER_RELAY_LOG") != "" {
		fmt.Fprintf(&b, "relay log:\n%s\n", res.relayLog)
	}
	t.Error(b.String())
}

// summary is the run's delivery counts: streams and datagrams each way.
func (r *runResult) summary() string {
	cs, _ := deliveredStreams(r.cli, r.resp)
	rs, _ := deliveredStreams(r.resp, r.cli)
	cd, sd := deliveredDatagrams(r.cli, r.resp)
	rd, sd2 := deliveredDatagrams(r.resp, r.cli)
	return fmt.Sprintf("streams c→b %d b→c %d, datagrams c→b %d/%d b→c %d/%d; client %s, responder %s", cs, rs, cd, sd, rd, sd2,
		r.cli.first("SESSION", ""), r.resp.first("SESSION", ""))
}
