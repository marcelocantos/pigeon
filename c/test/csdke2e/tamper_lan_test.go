// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build csdke2e && pigeon_tamper

package csdke2e

// 🎯T97.4: the datagram workload on a lossy network, across the move of a
// session from the relay to a LAN path. The relay path runs the tamper
// relay's seeded datagram storm (loss, duplication, reordering, delay);
// the LAN path runs behind a seeded faultproxy that drops, duplicates and
// reorders its packets. Delivered datagrams must be a duplicate-free subset
// of those sent, nothing forged or on the wrong channel, the streams
// complete and the session ends cleanly.

import (
	"context"
	"fmt"
	"os"
	"testing"
	"time"

	"github.com/marcelocantos/pigeon"
	"github.com/marcelocantos/pigeon/crypto"
	"github.com/marcelocantos/pigeon/faultproxy"
)

type lanRates struct {
	name                string
	loss, dup, reorder  float64 // the LAN path's packets
	stormLoss, stormDup float64 // the relay path's datagrams
	stormReorder        float64
	stormDelayMs        int
}

var lanProfiles = []lanRates{
	{name: "realistic", loss: 0.02, dup: 0.01, reorder: 0.05, stormLoss: 0.02, stormDup: 0.01, stormReorder: 0.05, stormDelayMs: 20},
	{name: "extreme", loss: 0.30, dup: 0.30, reorder: 0.30, stormLoss: 0.50, stormDup: 0.50, stormReorder: 0.50, stormDelayMs: 200},
}

func TestTamperLANDatagrams(t *testing.T) {
	for _, rates := range lanProfiles {
		for _, client := range []string{sdkGo, sdkC} {
			rates, client := rates, client
			name := rates.name + "/" + client + "-go"
			if !tamperSelected(os.Getenv("TAMPER_ONLY"), name) {
				continue
			}
			t.Run(name, func(t *testing.T) {
				t.Parallel()
				runLANDatagrams(t, rates, client)
			})
		}
	}
}

func runLANDatagrams(t *testing.T, rates lanRates, client string) {
	relay := startTamperRelay(t)
	seed := scenarioSeed("lan-" + rates.name + client)
	bond := mintInteropBond(t, t.TempDir(), relay.url, "lan")
	relay.setPlan(&tamperPlan{Seed: seed, Bridge: 1, Storm: &tamperStorm{
		Loss: rates.stormLoss, Dup: rates.stormDup, Reorder: rates.stormReorder, DelayMaxMs: rates.stormDelayMs}})

	lan, err := pigeon.NewLANServer("127.0.0.1:0", nil)
	if err != nil {
		t.Fatal(err)
	}
	defer lan.Close()
	proxy, err := faultproxy.New(lan.Addr(), &faultproxy.Profile{
		Seed: seed, PacketLoss: rates.loss, Duplicate: rates.dup, Reorder: rates.reorder, ReorderDelay: 15 * time.Millisecond})
	if err != nil {
		t.Fatal(err)
	}
	defer proxy.Close()
	lan.SetAdvertisedAddr(proxy.Addr())

	// The Go responder, with the LAN server.
	ctx, cancel := context.WithTimeout(context.Background(), 90*time.Second)
	defer cancel()
	l, _, err := pigeon.Register(ctx, &pigeon.RegisterArgs{
		Identity: bond.backendID,
		Pairing: func(peer string) (*crypto.PairingRecord, error) {
			if peer == bond.clientID.InstanceID() {
				return bond.backendGo, nil
			}
			return nil, fmt.Errorf("unknown client %s", peer)
		},
		Relay: relay.url, TLS: clientTLS(t), Datagrams: wlDgIDs, Streams: wlAllStreams, LAN: lan,
	})
	if err != nil {
		t.Fatal(err)
	}
	defer l.Close()
	for i := 0; i < 200 && l.ParkedListenCount() == 0; i++ {
		time.Sleep(10 * time.Millisecond)
	}
	resp := &wlog{side: "responder"}
	respDone := make(chan struct{})
	go func() {
		defer close(respDone)
		sess, err := l.Accept(ctx)
		resp.add("CONNECT", "", connectKind(err))
		if err != nil {
			return
		}
		runWorkload(false, &goPeer{sess}, resp, defaultBudget)
		_ = sess.Close()
	}()

	cli := &wlog{side: "client"}
	switch client {
	case sdkGo:
		sess, err := pigeon.Connect(ctx, &pigeon.ConnectArgs{Record: bond.clientGo, Identity: bond.clientID, TLS: clientTLS(t), Datagrams: wlDgIDs, PreferLAN: true})
		cli.add("CONNECT", "", connectKind(err))
		if err == nil {
			// Streams open on the relay carrier end when it closes after the
			// move (lan_upgrade.go), so the streams start once the session is
			// on the LAN path; datagrams, which survive the move, are sent
			// across it, over the relay's storm and then the lossy LAN.
			stop := make(chan struct{})
			sent := make(chan struct{})
			go func() {
				defer close(sent)
				for j := 1000; j < 1100; j++ {
					select {
					case <-stop:
						return
					default:
					}
					for _, ch := range wlChannels {
						pl := dgPayload("c", ch, j)
						cli.add("DGSEND", ch, pl)
						_ = sess.Datagram(ch).Send([]byte(pl))
					}
					time.Sleep(4 * time.Millisecond)
				}
			}()
			select {
			case <-sess.LANReady():
			case <-time.After(5 * time.Second):
				t.Errorf("the session did not move to the LAN path within 5s")
			}
			close(stop)
			<-sent
			if !sess.UsingLAN() {
				t.Errorf("the session is not on the LAN path")
			}
			runWorkload(true, &goPeer{sess}, cli, defaultBudget)
			_ = sess.Close()
		}
	case sdkC:
		conn, err := connectClientLAN(relay.host, relay.port, bond.backendID.InstanceID(), bond.clientID.InstanceID(),
			bond.clientCView, "", trustedRelayPEM, wlDgIDs, 3000, 5000)
		cli.add("CONNECT", "", connectKind(err))
		if err == nil {
			t.Logf("C client: using LAN=%v status=%q", conn.usingLAN(), conn.lanStatus())
			p, perr := newCPeer(conn.Session(), conn, nil)
			if perr != nil {
				t.Fatal(perr)
			}
			runWorkload(true, p, cli, defaultBudget)
			p.free()
		}
	}
	select {
	case <-respDone:
	case <-time.After(60 * time.Second):
		t.Errorf("the responder did not finish: a hang")
	}

	var bad []string
	bad = append(bad, invariants(cli, resp)...)
	for _, who := range []struct {
		l *wlog
		n string
	}{{cli, "client"}, {resp, "responder"}} {
		if k := who.l.first("SESSION", ""); !cleanSession(k) {
			bad = append(bad, fmt.Sprintf("%s session ended %q, want a clean close", who.n, k))
		}
		for _, s := range wlStreams {
			if k := who.l.first("END", s); k != kEOF {
				bad = append(bad, fmt.Sprintf("%s stream %s ended %q, want a clean end: streams are reliable on a lossy network", who.n, s, k))
			}
		}
	}
	st := proxy.GetStats()
	if st.PacketsForwarded.Load() == 0 {
		bad = append(bad, "no packet crossed the LAN path: the session never moved there")
	}
	for _, d := range []struct{ from, to *wlog }{{cli, resp}, {resp, cli}} {
		if g, _ := deliveredDatagrams(d.from, d.to); g == 0 {
			bad = append(bad, "no datagram was delivered in one direction: the run proves nothing")
		}
	}
	rep := relay.report()
	if len(bad) > 0 {
		t.Errorf("TAMPER FAIL lan-%s %s→go\nseed: %d (TAMPER_SEED=%d)\nrerun: TAMPER_SEED=%d GOWORK=off go test -tags csdke2e,pigeon_tamper -count=1 -run 'TestTamperLANDatagrams/%s/%s-go' ./c/test/csdke2e/\nviolations:\n%s\nrelay storm events: loss %d dup %d reorder %d; LAN proxy: forwarded %d dropped %d duplicated %d reordered %d",
			rates.name, client, seed, baseSeed(), baseSeed(), rates.name, client, joinBad(bad),
			rep.count("storm-loss"), rep.count("storm-dup"), rep.count("storm-reorder"),
			st.PacketsForwarded.Load(), st.PacketsDropped.Load(), st.PacketsDuplicated.Load(), st.PacketsReordered.Load())
		return
	}
	cd, csent := deliveredDatagrams(cli, resp)
	rd, rsent := deliveredDatagrams(resp, cli)
	t.Logf("TAMPER PASS lan-%s %s→go: datagrams c→b %d/%d b→c %d/%d; relay storm: %d lost %d dup %d reordered; LAN proxy: %d forwarded %d dropped %d duplicated %d reordered",
		rates.name, client, cd, csent, rd, rsent, rep.count("storm-loss"), rep.count("storm-dup"), rep.count("storm-reorder"),
		st.PacketsForwarded.Load(), st.PacketsDropped.Load(), st.PacketsDuplicated.Load(), st.PacketsReordered.Load())
}
