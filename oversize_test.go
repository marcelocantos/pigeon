// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"context"
	"errors"
	"io"
	"sync"
	"sync/atomic"
	"testing"
	"time"

	"github.com/marcelocantos/pigeon/crypto"
	"github.com/marcelocantos/pigeon/cwire"
)

// 🎯T97.11 over the Go transport: the C core's two fixes reach the Go SDK
// only if sessionTransport reports them (docs/protocol-v2.md sections 4, 7
// and 14).

// oversizedHeader is a frame length prefix of 1 MiB + 1: a hostile peer
// or relay rewriting the cleartext prefix (section 4).
var oversizedHeader = []byte{0x00, 0x10, 0x00, 0x01}

func writeRaw(t *testing.T, w io.Writer, b []byte) {
	t.Helper()
	if _, err := w.Write(b); err != nil {
		t.Fatal(err)
	}
}

// A length over 1 MiB aborts the session with application error 0x1,
// whichever stream carries it: an established stream, a peer-opened
// stream's first frame, or the primary stream. A reset of one stream
// does not.
func TestOversizedFrameAbortsSession(t *testing.T) {
	ctx := context.Background()

	t.Run("established stream", func(t *testing.T) {
		var aborts atomic.Int32
		client, backend, cc, _ := testSessionPair(t, &testPairArgs{backendAborts: &aborts})
		client.start()
		backend.start()
		_, b := openPair(t, client, backend, "rpc")
		cc.mu.Lock()
		raw := cc.streams[len(cc.streams)-1]
		cc.mu.Unlock()
		writeRaw(t, raw, oversizedHeader)
		if _, err := b.Recv(ctx); err == nil {
			t.Fatal("Recv of an oversized frame succeeded")
		}
		waitFor(t, "the backend to abort with 0x1", func() bool { return aborts.Load() >= 1 })
		if !backend.core.Aborted() {
			t.Fatal("the session did not abort")
		}
	})

	t.Run("peer stream first frame", func(t *testing.T) {
		var aborts atomic.Int32
		client, backend, cc, _ := testSessionPair(t, &testPairArgs{backendAborts: &aborts})
		client.start()
		backend.start()
		raw, err := cc.OpenStream()
		if err != nil {
			t.Fatal(err)
		}
		writeRaw(t, raw, oversizedHeader)
		waitFor(t, "the backend to abort with 0x1", func() bool { return aborts.Load() >= 1 })
		if !backend.core.Aborted() {
			t.Fatal("the session did not abort")
		}
	})

	t.Run("primary stream", func(t *testing.T) {
		var aborts atomic.Int32
		client, backend, cc, _ := testSessionPair(t, &testPairArgs{backendAborts: &aborts})
		client.start()
		backend.start()
		cc.mu.Lock()
		primary := cc.streams[0] // the client's end of the primary stream
		cc.mu.Unlock()
		writeRaw(t, primary, oversizedHeader)
		waitFor(t, "the backend to abort with 0x1", func() bool { return aborts.Load() >= 1 })
		if !backend.core.Aborted() {
			t.Fatal("the session did not abort")
		}
	})

	t.Run("a reset of one stream does not", func(t *testing.T) {
		var aborts atomic.Int32
		client, backend, cc, _ := testSessionPair(t, &testPairArgs{backendAborts: &aborts})
		client.start()
		backend.start()
		_, b := openPair(t, client, backend, "rpc")
		cc.mu.Lock()
		raw := cc.streams[len(cc.streams)-1]
		cc.mu.Unlock()
		if err := raw.Reset(); err != nil {
			t.Fatal(err)
		}
		if _, err := b.Recv(ctx); !errors.Is(err, ErrStreamReset) {
			t.Fatalf("Recv after a reset: %v, want ErrStreamReset", err)
		}
		if aborts.Load() != 0 || backend.core.Aborted() {
			t.Fatal("a reset aborted the session")
		}
	})
}

// gateStream holds back everything written to it after the first two
// writes (message 1's header and body) until release: the initiator's
// confirm record is on hold while the test sends a datagram.
type gateStream struct {
	*memStream
	mu       sync.Mutex
	writes   int
	held     [][]byte
	released bool
}

func (g *gateStream) Write(p []byte) (int, error) {
	g.mu.Lock()
	defer g.mu.Unlock()
	g.writes++
	if g.writes > 2 && !g.released {
		g.held = append(g.held, append([]byte(nil), p...))
		return len(p), nil
	}
	return g.memStream.Write(p)
}

func (g *gateStream) release() {
	g.mu.Lock()
	defer g.mu.Unlock()
	for _, p := range g.held {
		_, _ = g.memStream.Write(p)
	}
	g.held = nil
	g.released = true
}

// Datagrams that arrive before the confirm record verifies are dropped,
// not delivered once the session exists (section 7).
func TestDatagramBeforeConfirmIsNotDelivered(t *testing.T) {
	cid, bid := testIdentity(t, "client"), testIdentity(t, "backend")
	crec, brec := testRecords(t, cid, bid, "mem://relay")
	ctr, btr, _, _ := newMemCarrierPair()
	gate := &gateStream{memStream: ctr.primary.(*memStream)}
	ctr.primary = gate
	dgs := map[string]uint64{"ping": 1}

	cctx, ccancel := context.WithCancel(context.Background())
	bctx, bcancel := context.WithCancel(context.Background())
	cst, bst := newSessionTransport(cctx, ctr), newSessionTransport(bctx, btr)
	cref, bref := cwire.NewGoTransportRef(cst), cwire.NewGoTransportRef(bst)
	cph, bph := cst.adopt(ctr.primary), bst.adopt(btr.primary)

	type accepted struct {
		core *cwire.Session
		err  error
	}
	done := make(chan accepted, 1)
	go func() {
		core, err := cwire.Accept(&cwire.AcceptArgs{
			Ref: bref, Primary: bph, Identity: bid,
			Lookup: func(peer []byte) (*crypto.PairingRecord, bool) {
				return brec, string(peer) == string(brec.PeerStaticPublic)
			},
			Datagrams: datagramList(dgs),
		})
		done <- accepted{core, err}
	}()
	ccore, err := cwire.Connect(&cwire.ConnectArgs{
		Ref: cref, Primary: cph, Identity: cid, Record: crec, Datagrams: datagramList(dgs),
		Challenge: testChallenge(t), // no relay: any R (section 5.5)
	})
	if err != nil {
		t.Fatal(err)
	}
	client := newSession(cctx, ccancel, cst, ccore, false)
	t.Cleanup(func() { _ = client.Close() })

	// The initiator's session exists and its confirm record is on hold:
	// the datagram it sends now reaches the backend first.
	ping, err := ccore.Datagram("ping")
	if err != nil {
		t.Fatal(err)
	}
	if err := ping.Send([]byte("early")); err != nil {
		t.Fatal(err)
	}
	waitFor(t, "the early datagram to reach the backend", func() bool { return len(bst.datagrams) == 1 })
	gate.release()
	r := <-done
	if r.err != nil {
		t.Fatalf("Accept: %v", r.err)
	}
	backend := newSession(bctx, bcancel, bst, r.core, true)
	t.Cleanup(func() { _ = backend.Close() })

	if err := ping.Send([]byte("late")); err != nil {
		t.Fatal(err)
	}
	bping, err := r.core.Datagram("ping")
	if err != nil {
		t.Fatal(err)
	}
	got := make(chan []byte, 1)
	go func() {
		b, _ := bping.Recv()
		got <- b
	}()
	select {
	case b := <-got:
		if string(b) != "late" {
			t.Fatalf("first datagram delivered: %q, want %q (the early one must be dropped)", b, "late")
		}
	case <-time.After(5 * time.Second):
		t.Fatal("no datagram delivered")
	}
}

// DiscardDatagrams drops what arrived before the last frame the core read
// (the confirm record) and keeps what arrived after it, in order.
func TestDiscardDatagramsKeepsLaterArrivals(t *testing.T) {
	tr := &sessionTransport{datagrams: make(chan stampedDatagram, 8)}
	for i := uint64(1); i <= 5; i++ {
		tr.datagrams <- stampedDatagram{data: []byte{byte(i)}, seq: i}
	}
	tr.readMark.Store(3) // the confirm record was read after three datagrams had arrived
	tr.DiscardDatagrams()
	var got []byte
	for len(tr.datagrams) > 0 {
		got = append(got, (<-tr.datagrams).data...)
	}
	if string(got) != string([]byte{4, 5}) {
		t.Fatalf("kept datagrams %v, want [4 5]", got)
	}
}
