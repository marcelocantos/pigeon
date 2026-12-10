// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"bytes"
	"context"
	"crypto/rand"
	"encoding/binary"
	"errors"
	"fmt"
	"net"
	"strings"
	"sync"
	"sync/atomic"
	"testing"
	"time"

	"github.com/marcelocantos/pigeon/crypto"
	"github.com/marcelocantos/pigeon/cwire"
)

// Connect admission (🎯T97.7, docs/protocol-v2.md section 5.5): the relay
// matches a connect to a parked listen only after the backend vouched
// for its message 1, which carries the relay's fresh challenge.

// testChallenge is a random admission challenge for a transport with no
// relay.
func testChallenge(t *testing.T) []byte {
	t.Helper()
	r := make([]byte, admitChallengeLen)
	if _, err := rand.Read(r); err != nil {
		t.Fatal(err)
	}
	return r
}

// testMessage1 is the session message 1 that id would send to rec's
// backend under challenge: the real C core writes it on an in-memory
// carrier, and the carrier is closed before message 2.
func testMessage1(t *testing.T, id crypto.Identity, rec *crypto.PairingRecord, route string, challenge []byte) []byte {
	t.Helper()
	m, err := makeMessage1(id, rec, route, challenge)
	if err != nil {
		t.Fatalf("message 1: %v", err)
	}
	return m
}

// makeMessage1 is testMessage1 for goroutines other than the test's.
func makeMessage1(id crypto.Identity, rec *crypto.PairingRecord, route string, challenge []byte) ([]byte, error) {
	ctr, btr, _, _ := newMemCarrierPair()
	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	st := newSessionTransport(ctx, ctr)
	ref := cwire.NewGoTransportRef(st)
	ph := st.adopt(ctr.primary)
	done := make(chan error, 1)
	go func() {
		s, err := cwire.Connect(&cwire.ConnectArgs{
			Ref: ref, Primary: ph, Identity: id, Record: rec, Route: route, Challenge: challenge,
		})
		if err == nil {
			s.Close()
			err = errors.New("handshake completed")
		}
		done <- err
	}()
	msg, err := readMessage(btr.primary)
	_ = btr.Close()
	<-done
	cancel()
	_ = ctr.abortConn()
	st.waitPumps()
	st.ReleaseStream(ph)
	ref.Close()
	return msg, err
}

// rawConnect dials connect:<id> and reads the relay's challenge.
func rawConnect(t *testing.T, r authTestRelay, id string) *transport {
	t.Helper()
	ctx, cancel := context.WithTimeout(context.Background(), authTestDialTimeout)
	defer cancel()
	tr, err := dialInitiator(ctx, r.url, id, authTestConfig(r, "", ""))
	if err != nil {
		t.Fatalf("%s: connect: %v", r.name, err)
	}
	if len(tr.admitChallenge) != admitChallengeLen {
		t.Fatalf("%s: challenge is %d bytes", r.name, len(tr.admitChallenge))
	}
	return tr
}

// expectRefused fails unless the relay closes tr within d without the
// connect getting anything back.
func expectRefused(t *testing.T, what string, tr *transport, d time.Duration) {
	t.Helper()
	got := make(chan error, 1)
	go func() {
		_, err := readMessage(tr.primary)
		got <- err
	}()
	select {
	case err := <-got:
		if err == nil {
			t.Fatalf("%s: the connect got a frame back (it was bridged)", what)
		}
	case <-time.After(d):
		t.Fatalf("%s: the relay neither refused nor answered within %v", what, d)
	}
	select {
	case <-tr.connDone:
	case <-time.After(d):
		t.Fatalf("%s: the connection is still open %v after the refusal", what, d)
	}
	_ = tr.Close()
}

// expectNoAccept fails if the backend's Accept reports anything: no
// listen was handed a client.
func expectNoAccept(t *testing.T, what string, outcomes chan acceptOutcome, within time.Duration) {
	t.Helper()
	select {
	case o := <-outcomes:
		if o.sess != nil {
			_ = o.sess.Close()
		}
		t.Fatalf("%s: the backend's listen was consumed (Accept: session %v, err %v)", what, o.sess != nil, o.err)
	case <-time.After(within):
	}
}

// TestAdmissionRefusals: a silent connect, garbage, a message 1 that
// does not decrypt, one under another R (a wrong R, and one replayed
// from another connection), one from a key the backend has no record
// for, and one of a pairing length, are each refused on both transports
// without a parked listen being consumed: the backend's Accept reports
// nothing, the relay's listen gauge is unchanged, and a paired client
// still gets a session afterwards.
func TestAdmissionRefusals(t *testing.T) {
	const firstMessage = 500 * time.Millisecond
	relays := startLimitedTestRelays(t, Auth{}, RelayLimits{FirstMessageTimeout: firstMessage})
	bid, cid, stranger := testIdentity(t, "backend"), testIdentity(t, "client"), testIdentity(t, "stranger")
	crec, brec := testRecords(t, cid, bid, relays[0].url)
	srec, _ := testRecords(t, stranger, bid, relays[0].url)
	l, outcomes := v2Backend(t, relays[0].url, bid, map[string]*crypto.PairingRecord{cid.InstanceID(): brec}, nil)
	h := relays[0].hub
	waitGauge(t, "parked", &h.listens, listenPoolSize)
	window := firstMessage + refusalWindow

	// Each case dials its own connect, sends what it sends (nil: nothing)
	// and expects the refusal; none may reach a parked listen.
	cases := []struct {
		name string
		send func(r authTestRelay, tr *transport) []byte
	}{
		{"silent", func(authTestRelay, *transport) []byte { return nil }},
		{"garbage", func(authTestRelay, *transport) []byte {
			m := make([]byte, 140)
			_, _ = rand.Read(m)
			return m
		}},
		{"does not decrypt", func(_ authTestRelay, tr *transport) []byte {
			m := testMessage1(t, cid, crec, "", tr.admitChallenge)
			m[len(m)-1] ^= 0x01
			return m
		}},
		{"wrong R", func(authTestRelay, *transport) []byte {
			return testMessage1(t, cid, crec, "", testChallenge(t))
		}},
		{"R from another connection", func(r authTestRelay, _ *transport) []byte {
			// A message 1 made for (as if captured from) connection A,
			// replayed on this connection under its own R.
			a := rawConnect(t, r, bid.InstanceID())
			defer a.Close()
			return testMessage1(t, cid, crec, "", a.admitChallenge)
		}},
		{"unpaired key", func(_ authTestRelay, tr *transport) []byte {
			return testMessage1(t, stranger, srec, "", tr.admitChallenge)
		}},
		{"pairing length", func(_ authTestRelay, tr *transport) []byte {
			return testMessage1(t, cid, crec, "", tr.admitChallenge)[:pairMessage1Len]
		}},
	}
	for _, r := range relays {
		for _, c := range cases {
			t.Run(r.name+"/"+c.name, func(t *testing.T) {
				tr := rawConnect(t, r, bid.InstanceID())
				start := time.Now()
				if m := c.send(r, tr); m != nil {
					if err := writeMessage(tr.primary, m); err != nil {
						t.Fatalf("write: %v", err)
					}
				}
				expectRefused(t, c.name, tr, window)
				if c.name == "silent" && time.Since(start) < firstMessage/2 {
					t.Fatalf("silent connect refused after %v, before FirstMessageTimeout", time.Since(start))
				}
				expectNoAccept(t, c.name, outcomes, 200*time.Millisecond)
			})
		}
	}

	expectNoAccept(t, "after the refusals", outcomes, 300*time.Millisecond)
	if n := h.listens.n.Load(); n != listenPoolSize {
		t.Fatalf("relay holds %d parked listens, want %d", n, listenPoolSize)
	}
	if n := l.ParkedListenCount(); n != listenPoolSize {
		t.Fatalf("backend has %d parked listens, want %d", n, listenPoolSize)
	}
	// The pool is intact: a paired client on each transport gets in.
	for _, r := range relays {
		ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
		s, err := Connect(ctx, &ConnectArgs{
			Record: crec, Identity: cid, Relay: r.url, TLS: authTestClientTLS(), WebTransport: r.webTransport,
		})
		cancel()
		if err != nil {
			t.Fatalf("%s: paired client after the refusals: %v", r.name, err)
		}
		o := nextOutcome(t, outcomes, 5*time.Second)
		if o.err != nil {
			t.Fatalf("%s: accept: %v", r.name, o.err)
		}
		_ = s.Close()
		_ = o.sess.Close()
	}
}

// testBackend is a raw registered instance whose admission answers a
// test controls, with one listen parked.
type testBackend struct {
	control *transport
	listen  *transport
	id      string
}

func newTestBackend(t *testing.T, r authTestRelay) *testBackend {
	t.Helper()
	identity := newAuthTestIdentity(t, "raw-backend")
	control, err := tryRegister(t, r, "", identity.InstanceID(), identity)
	if err != nil {
		t.Fatalf("register: %v", err)
	}
	t.Cleanup(func() { _ = control.Close() })
	listen, err := tryListen(t, r, "", identity.InstanceID(), relayCredential{identity: identity})
	if err != nil {
		t.Fatalf("listen: %v", err)
	}
	t.Cleanup(func() { _ = listen.Close() })
	return &testBackend{control: control, listen: listen, id: identity.InstanceID()}
}

// answer serves admit requests with reply(request) as the verdict frame
// (nil: no answer) until the control stream ends.
func (b *testBackend) answer(reply func(req []byte) []byte) {
	go func() {
		for {
			req, err := readMessage(b.control.primary)
			if err != nil {
				return
			}
			if v := reply(req); v != nil {
				if writeMessage(b.control.primary, v) != nil {
					return
				}
			}
		}
	}()
}

// TestAdmissionBackendVerdicts: the relay bridges only on the backend's
// accept for the request's own sequence number. A backend that never
// answers, answers another sequence number, rejects, or sends a
// malformed verdict leaves the connect refused and the parked listen
// untouched; an accept bridges it, and the listen's first frame is
// exactly the client's message 1.
func TestAdmissionBackendVerdicts(t *testing.T) {
	const admitTimeout = 300 * time.Millisecond
	relays := startLimitedTestRelays(t, Auth{}, RelayLimits{AdmitTimeout: admitTimeout})
	r := relays[0]
	seqOf := func(req []byte) uint64 { return binary.LittleEndian.Uint64(req[:admitSeqLen]) }
	verdict := func(seq uint64, v byte) []byte {
		return append(binary.LittleEndian.AppendUint64(nil, seq), v)
	}
	msg1 := make([]byte, sessionMessage1Min+3)
	_, _ = rand.Read(msg1)

	for _, c := range []struct {
		name  string
		reply func(req []byte) []byte
	}{
		{"never answers", func([]byte) []byte { return nil }},
		{"answers another seq", func(req []byte) []byte { return verdict(seqOf(req)+1, admitAccept) }},
		{"rejects", func(req []byte) []byte { return verdict(seqOf(req), admitReject) }},
		{"verdict byte 0x02", func(req []byte) []byte { return verdict(seqOf(req), 0x02) }},
		{"short verdict", func(req []byte) []byte { return req[:admitSeqLen] }},
		{"long verdict", func(req []byte) []byte { return append(verdict(seqOf(req), admitAccept), 0) }},
	} {
		b := newTestBackend(t, r)
		waitGauge(t, c.name, &r.hub.listens, 1)
		var requests atomic.Int32
		b.answer(func(req []byte) []byte {
			requests.Add(1)
			return c.reply(req)
		})
		for _, rr := range relays {
			tr := rawConnect(t, rr, b.id)
			if err := writeMessage(tr.primary, msg1); err != nil {
				t.Fatal(err)
			}
			expectRefused(t, rr.name+": "+c.name, tr, admitTimeout+refusalWindow)
		}
		if requests.Load() != int32(len(relays)) {
			t.Fatalf("%s: backend saw %d admit requests, want %d", c.name, requests.Load(), len(relays))
		}
		select {
		case <-b.listen.connDone:
			t.Fatalf("%s: the parked listen was closed", c.name)
		default:
		}
		if n := r.hub.listens.n.Load(); n != 1 {
			t.Fatalf("%s: relay holds %d parked listens, want 1", c.name, n)
		}
		_ = b.listen.Close()
		_ = b.control.Close()
		waitGauge(t, c.name+" teardown", &r.hub.listens, 0)
	}

	// The positive control: an accept for the request's own seq bridges,
	// and message 1 is the listen's first frame.
	b := newTestBackend(t, r)
	waitGauge(t, "accept", &r.hub.listens, 1)
	var got []byte
	var mu sync.Mutex
	b.answer(func(req []byte) []byte {
		mu.Lock()
		got = append([]byte(nil), req...)
		mu.Unlock()
		return verdict(seqOf(req), admitAccept)
	})
	tr := rawConnect(t, r, b.id)
	defer tr.Close()
	if err := writeMessage(tr.primary, msg1); err != nil {
		t.Fatal(err)
	}
	first, err := readMessage(b.listen.primary)
	if err != nil {
		t.Fatalf("accept: listen read: %v", err)
	}
	if !bytes.Equal(first, msg1) {
		t.Fatal("accept: the listen's first frame is not the client's message 1")
	}
	mu.Lock()
	defer mu.Unlock()
	if len(got) != admitSeqLen+admitChallengeLen+len(msg1) ||
		!bytes.Equal(got[admitSeqLen:admitSeqLen+admitChallengeLen], tr.admitChallenge) ||
		!bytes.Equal(got[admitSeqLen+admitChallengeLen:], msg1) {
		t.Fatal("accept: the admit request is not seq || R || message 1")
	}
}

// TestAdmissionPerSourceLimit: one source holds at most MaxPerSource
// unauthenticated connections; the next is refused at once, and a freed
// slot is reused.
func TestAdmissionPerSourceLimit(t *testing.T) {
	relays := startLimitedTestRelays(t, Auth{}, RelayLimits{MaxPerSource: 2, GreetingTimeout: time.Minute})
	for _, r := range relays {
		a, b := dialRawRelay(t, r), dialRawRelay(t, r)
		deadline := time.Now().Add(5 * time.Second)
		for sourceCount(r.hub, "127.0.0.1") < 2 {
			if time.Now().After(deadline) {
				t.Fatalf("%s: source count is %d, want 2", r.name, sourceCount(r.hub, "127.0.0.1"))
			}
			time.Sleep(10 * time.Millisecond)
		}
		start := time.Now()
		if tr, err := tryRegister(t, r, "", "", nil); err == nil {
			_ = tr.Close()
			t.Fatalf("%s: a third connection from one source was served", r.name)
		}
		if d := time.Since(start); d > refusalWindow {
			t.Fatalf("%s: refusal took %v", r.name, d)
		}
		a.close()
		deadline = time.Now().Add(5 * time.Second)
		for sourceCount(r.hub, "127.0.0.1") > 1 {
			if time.Now().After(deadline) {
				t.Fatalf("%s: the closed connection's slot was not freed", r.name)
			}
			time.Sleep(10 * time.Millisecond)
		}
		tr, err := tryRegister(t, r, "", "", nil)
		if err != nil {
			t.Fatalf("%s: register after a slot freed: %v", r.name, err)
		}
		// A registered instance is authenticated: it holds no source slot.
		if n := sourceCount(r.hub, "127.0.0.1"); n != 1 {
			t.Fatalf("%s: source count %d after register, want 1", r.name, n)
		}
		_ = tr.Close()
		b.close()
	}
}

func sourceCount(h *hub, key string) int {
	h.sources.mu.Lock()
	defer h.sources.mu.Unlock()
	return h.sources.n[key]
}

// floodBound is how long a paired client may take to get a session
// while strangers flood its backend's instance ID.
const floodBound = 10 * time.Second

// TestAdmissionFlood: strangers who know the backend's instance ID but
// hold no pairing flood connects (silent ones, garbage, and well-formed
// message 1s from unpaired keys, which cost the backend its DH) on both
// transports, while a paired client connects. The paired client gets a
// session within floodBound, and no stranger ever reaches a parked
// listen: the backend's Accept reports the paired session and nothing
// else.
func TestAdmissionFlood(t *testing.T) {
	if testing.Short() {
		t.Skip("flood")
	}
	// Every connection here comes from 127.0.0.1, so the per-source
	// ceiling (tested above) is lifted to exercise admission alone.
	relays := startLimitedTestRelays(t, Auth{}, RelayLimits{
		FirstMessageTimeout: 500 * time.Millisecond,
		MaxPerSource:        4096,
	})
	runAdmissionFlood(t, relays)
}

// runAdmissionFlood is the flood of TestAdmissionFlood against relays,
// which may be in this process or the relay binary
// (TestAdmissionFloodRelayBinary). Their first-message timeout must be
// short and their per-source ceiling high.
func runAdmissionFlood(t *testing.T, relays []authTestRelay) {
	t.Helper()
	bid, cid := testIdentity(t, "backend"), testIdentity(t, "client")
	crec, brec := testRecords(t, cid, bid, relays[0].url)
	_, outcomes := v2Backend(t, relays[0].url, bid, map[string]*crypto.PairingRecord{cid.InstanceID(): brec}, nil)

	const strangers = 24
	stop := make(chan struct{})
	var attempts atomic.Int64
	var wg sync.WaitGroup
	for i := range strangers {
		r := relays[i%len(relays)]
		sid := testIdentity(t, "stranger")
		srec, _ := testRecords(t, sid, bid, r.url)
		wg.Add(1)
		go func() {
			defer wg.Done()
			for {
				select {
				case <-stop:
					return
				default:
				}
				ctx, cancel := context.WithTimeout(context.Background(), authTestDialTimeout)
				tr, err := dialInitiator(ctx, r.url, bid.InstanceID(), authTestConfig(r, "", ""))
				cancel()
				if err != nil {
					continue
				}
				attempts.Add(1)
				switch i % 3 {
				case 0: // silent
				case 1: // garbage
					m := make([]byte, sessionMessage1Min+8)
					_, _ = rand.Read(m)
					_ = writeMessage(tr.primary, m)
				case 2: // a well-formed message 1 from an unpaired key
					if m, err := makeMessage1(sid, srec, "", tr.admitChallenge); err == nil {
						_ = writeMessage(tr.primary, m)
					}
				}
				select {
				case <-tr.connDone:
				case <-stop:
				}
				_ = tr.Close()
			}
		}()
	}
	defer func() {
		close(stop)
		wg.Wait()
	}()

	// Let the flood build before the paired client tries.
	deadline := time.Now().Add(10 * time.Second)
	for attempts.Load() < 2*strangers && time.Now().Before(deadline) {
		time.Sleep(20 * time.Millisecond)
	}
	for _, r := range relays {
		start := time.Now()
		ctx, cancel := context.WithTimeout(context.Background(), floodBound)
		s, err := Connect(ctx, &ConnectArgs{
			Record: crec, Identity: cid, Relay: r.url, TLS: authTestClientTLS(), WebTransport: r.webTransport,
		})
		cancel()
		if err != nil {
			t.Fatalf("%s: paired client under the flood (%d stranger connects so far): %v", r.name, attempts.Load(), err)
		}
		t.Logf("%s: paired client got a session in %v during %d stranger connects", r.name, time.Since(start), attempts.Load())
		o := nextOutcome(t, outcomes, 5*time.Second)
		if o.err != nil {
			t.Fatalf("%s: a stranger reached a parked listen: Accept %v", r.name, o.err)
		}
		_ = s.Close()
		_ = o.sess.Close()
	}
	expectNoAccept(t, "under the flood", outcomes, time.Second)
}

// TestAdmissionRelayChecksLength: the relay refuses a message 1 whose
// length is wrong for the instance's purpose, or over its cap, without
// asking the backend (which here would admit anything).
func TestAdmissionRelayChecksLength(t *testing.T) {
	relays := startLimitedTestRelays(t, Auth{}, RelayLimits{})
	r := relays[0]
	b := newTestBackend(t, r)
	waitGauge(t, "parked", &r.hub.listens, 1)
	var requests atomic.Int32
	b.answer(func(req []byte) []byte {
		requests.Add(1)
		return append(req[:admitSeqLen:admitSeqLen], admitAccept)
	})
	for _, n := range []int{0, 96, pairMessage1Len, sessionMessage1Max + 1, maxAdmitMessage1 + 1} {
		tr := rawConnect(t, r, b.id)
		if err := writeMessage(tr.primary, make([]byte, n)); err != nil {
			t.Fatal(err)
		}
		expectRefused(t, "length", tr, refusalWindow)
	}
	if n := requests.Load(); n != 0 {
		t.Fatalf("the backend was asked %d times about message 1s of the wrong length", n)
	}
	if n := r.hub.listens.n.Load(); n != 1 {
		t.Fatalf("relay holds %d parked listens, want 1", n)
	}
}

// sendsRetry sends a QUIC v1 Initial from a fresh UDP socket to addr and
// reports whether the listener answered with a Retry (RFC 9000 section
// 17.2.5: a long header with packet type 3). A listener that validates
// every new source answers an unvalidated Initial with a Retry and
// nothing else; one that does not tries the handshake instead (and,
// for this undecryptable Initial, sends nothing).
func sendsRetry(t *testing.T, addr string) bool {
	t.Helper()
	raddr, err := net.ResolveUDPAddr("udp", addr)
	if err != nil {
		t.Fatal(err)
	}
	c, err := net.DialUDP("udp", nil, raddr)
	if err != nil {
		t.Fatal(err)
	}
	defer c.Close()
	const minInitial = 1200         // RFC 9000 section 14.1
	pkt := []byte{0xc3, 0, 0, 0, 1} // long header, Initial, 4-byte packet number; version 1
	dcid, scid := make([]byte, 8), make([]byte, 8)
	_, _ = rand.Read(dcid)
	_, _ = rand.Read(scid)
	pkt = append(pkt, byte(len(dcid)))
	pkt = append(pkt, dcid...)
	pkt = append(pkt, byte(len(scid)))
	pkt = append(pkt, scid...)
	pkt = append(pkt, 0) // no token
	rest := minInitial - len(pkt) - 2
	pkt = append(pkt, 0x40|byte(rest>>8), byte(rest)) // 2-byte varint length
	body := make([]byte, rest)
	_, _ = rand.Read(body)
	pkt = append(pkt, body...)
	if _, err := c.Write(pkt); err != nil {
		t.Fatal(err)
	}
	_ = c.SetReadDeadline(time.Now().Add(2 * time.Second))
	buf := make([]byte, 2048)
	n, err := c.Read(buf)
	if err != nil {
		return false
	}
	return n > 0 && buf[0]&0xf0 == 0xf0
}

// TestListenersValidateSourceAddresses: both relay listeners and the
// backend's LAN listener answer a first Initial from an unvalidated
// source with a Retry (🎯T97.7), so a spoofed source gets no handshake
// work, no state and no amplification.
func TestListenersValidateSourceAddresses(t *testing.T) {
	relays := startLimitedTestRelays(t, Auth{}, RelayLimits{})
	for _, r := range relays {
		host := strings.TrimPrefix(r.url, "https://")
		if !sendsRetry(t, host) {
			t.Errorf("%s: no Retry for an unvalidated source", r.name)
		}
	}
	lan, err := NewLANServer("127.0.0.1:0", nil)
	if err != nil {
		t.Fatal(err)
	}
	defer lan.Close()
	if !sendsRetry(t, lan.listener.Addr().String()) {
		t.Error("LAN listener: no Retry for an unvalidated source")
	}
}

// TestListenerAdmissionEnded (🎯T97.16): when the register control stream
// ends under a live Listener, the relay can no longer admit connects for
// it, so a parked listen would never be matched. Accept, blocked or
// next, fails with ErrAdmissionEnded and the listener stops re-parking
// listens; it does not wait for ever. The ListenPairing listener behaves
// the same.
//
// The relay drops the instance's parked listens with its control
// stream, and a blocked Accept can report that first (a failed listen,
// returned at once); the call after it then reports ErrAdmissionEnded.
// So an Accept loop must reach ErrAdmissionEnded in a few calls, none of
// which waits.
func TestListenerAdmissionEnded(t *testing.T) {
	relays := startLimitedTestRelays(t, Auth{}, RelayLimits{})
	r := relays[0]
	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()

	endControl := func(id string) {
		t.Helper()
		r.hub.mu.RLock()
		inst := r.hub.instances[id]
		r.hub.mu.RUnlock()
		if inst == nil {
			t.Fatalf("instance %s is not registered", id)
		}
		_ = inst.control.Close()
	}
	// reachesEnded runs accept until it reports ErrAdmissionEnded, at
	// most listenPoolSize+2 times (one failed listen each), each within the wait window.
	reachesEnded := func(what string, accept func(context.Context) error) error {
		var last error
		for range listenPoolSize + 2 {
			actx, acancel := context.WithTimeout(ctx, 5*time.Second)
			last = accept(actx)
			timedOut := actx.Err() != nil
			acancel()
			if errors.Is(last, ErrAdmissionEnded) {
				return nil
			}
			if timedOut {
				return fmt.Errorf("%s: Accept stayed parked after admission ended (last: %v)", what, last)
			}
		}
		return fmt.Errorf("%s: Accept never reported ErrAdmissionEnded (last: %v)", what, last)
	}
	run := func(endAfter func(), blocked func(context.Context) error, next func(context.Context) error) {
		t.Helper()
		done := make(chan error, 1)
		go func() { done <- reachesEnded("blocked", blocked) }()
		time.Sleep(150 * time.Millisecond) // let it block in Accept
		endAfter()
		select {
		case err := <-done:
			if err != nil {
				t.Fatal(err)
			}
		case <-time.After(20 * time.Second):
			t.Fatal("the blocked Accept never returned")
		}
		actx, acancel := context.WithTimeout(ctx, 5*time.Second)
		defer acancel()
		if err := next(actx); !errors.Is(err, ErrAdmissionEnded) {
			t.Fatalf("next Accept: %v, want ErrAdmissionEnded", err)
		}
	}

	t.Run("listener", func(t *testing.T) {
		bid := testIdentity(t, "backend")
		l, id, err := Register(ctx, &RegisterArgs{
			Identity: bid,
			Pairing:  func(string) (*crypto.PairingRecord, error) { return nil, errors.New("none") },
			Relay:    r.url,
			TLS:      authTestClientTLS(),
		})
		if err != nil {
			t.Fatal(err)
		}
		defer l.Close()
		deadline := time.Now().Add(5 * time.Second)
		for l.ParkedListenCount() < listenPoolSize && time.Now().Before(deadline) {
			time.Sleep(5 * time.Millisecond)
		}
		acc := func(c context.Context) error { _, err := l.Accept(c); return err }
		run(func() { endControl(id) }, acc, acc)
	})

	t.Run("pairing listener", func(t *testing.T) {
		pl, err := ListenPairing(ctx, &PairingListenArgs{
			Relay: r.url,
			TLS:   authTestClientTLS(),
			Admit: func(_, _ []byte) bool { return true },
		})
		if err != nil {
			t.Fatal(err)
		}
		defer pl.Close()
		acc := func(c context.Context) error { _, err := pl.Accept(c); return err }
		run(func() { endControl(pl.InstanceID()) }, acc, acc)
	})
}
