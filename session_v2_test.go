// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"bytes"
	"context"
	"crypto/tls"
	"errors"
	"fmt"
	"sync"
	"testing"
	"time"

	"github.com/marcelocantos/pigeon/crypto"
)

// 🎯T73.4 acceptance oracles at the relay position: a tap on the relay's
// bridge records, replays and rewrites everything that passes between a
// client and a backend after the relay's "ok".

// startTapRelay starts a raw QUIC relay and returns its URL and hub.
func startTapRelay(t *testing.T) (string, *hub) {
	t.Helper()
	tlsCfg := &tls.Config{Certificates: []tls.Certificate{authTestCert(t)}}
	wtConn := listenUDP(t)
	wtSrv, err := NewWebTransportServer(wtConn.LocalAddr().String(), tlsCfg, Auth{})
	if err != nil {
		t.Fatal(err)
	}
	go func() { _ = wtSrv.Serve(wtConn) }()
	qConn := listenUDP(t)
	qSrv := NewQUICServer(qConn.LocalAddr().String(), tlsCfg, Auth{}, wtSrv.Hub())
	go func() { _ = qSrv.ServeWithTLS(qConn, tlsCfg) }()
	t.Cleanup(func() {
		_ = qSrv.Close()
		_ = wtSrv.Close()
	})
	url := "https://" + qConn.LocalAddr().String()
	ctx, cancel := context.WithTimeout(context.Background(), authTestDialTimeout)
	defer cancel()
	if err := ProbeRelayQUIC(ctx, url, &tls.Config{InsecureSkipVerify: true}); err != nil {
		t.Fatalf("probe relay: %v", err)
	}
	return url, wtSrv.Hub()
}

// wireRecord is everything one bridged session carried.
type wireRecord struct {
	mu        sync.Mutex
	toBackend [][]byte   // client → backend primary frames
	toClient  [][]byte   // backend → client primary frames
	streams   [][][]byte // client → backend frames of each client-opened stream
	opened    [][][]byte // backend → client frames of each backend-opened stream
	datagrams [][]byte   // client → backend datagrams
	all       bytes.Buffer

	// rewrite, when set, may change primary frame n in either direction.
	rewrite func(toBackend bool, n int, frame []byte) []byte
}

func (r *wireRecord) add(b []byte) {
	r.all.Write(b)
}

// tapClient wraps the client end of a bridge.
type tapClient struct {
	relaySession
	rec *wireRecord
}

func (c *tapClient) ReadMessage() ([]byte, error) {
	msg, err := c.relaySession.ReadMessage()
	if err != nil {
		return nil, err
	}
	r := c.rec
	r.mu.Lock()
	n := len(r.toBackend)
	r.toBackend = append(r.toBackend, append([]byte(nil), msg...))
	r.add(msg)
	rewrite := r.rewrite
	r.mu.Unlock()
	if rewrite != nil {
		msg = rewrite(true, n, msg)
	}
	return msg, nil
}

func (c *tapClient) WriteMessage(msg []byte) error {
	r := c.rec
	r.mu.Lock()
	n := len(r.toClient)
	r.toClient = append(r.toClient, append([]byte(nil), msg...))
	r.add(msg)
	rewrite := r.rewrite
	r.mu.Unlock()
	if rewrite != nil {
		msg = rewrite(false, n, msg)
	}
	return c.relaySession.WriteMessage(msg)
}

func (c *tapClient) AcceptStream(ctx context.Context) (readWriteCloserPair, error) {
	s, err := c.relaySession.AcceptStream(ctx)
	if err != nil {
		return nil, err
	}
	c.rec.mu.Lock()
	idx := len(c.rec.streams)
	c.rec.streams = append(c.rec.streams, nil)
	c.rec.mu.Unlock()
	return &tapStream{inner: s, rec: c.rec, onRead: func(m []byte) {
		c.rec.streams[idx] = append(c.rec.streams[idx], append([]byte(nil), m...))
	}}, nil
}

func (c *tapClient) OpenStream() (readWriteCloserPair, error) {
	s, err := c.relaySession.OpenStream()
	if err != nil {
		return nil, err
	}
	c.rec.mu.Lock()
	idx := len(c.rec.opened)
	c.rec.opened = append(c.rec.opened, nil)
	c.rec.mu.Unlock()
	return &tapStream{inner: s, rec: c.rec, onWrite: func(m []byte) {
		c.rec.opened[idx] = append(c.rec.opened[idx], append([]byte(nil), m...))
	}}, nil
}

func (c *tapClient) ReceiveDatagram(ctx context.Context) ([]byte, error) {
	d, err := c.relaySession.ReceiveDatagram(ctx)
	if err == nil {
		c.rec.mu.Lock()
		c.rec.datagrams = append(c.rec.datagrams, append([]byte(nil), d...))
		c.rec.add(d)
		c.rec.mu.Unlock()
	}
	return d, err
}

func (c *tapClient) SendDatagram(d []byte) error {
	c.rec.mu.Lock()
	c.rec.add(d)
	c.rec.mu.Unlock()
	return c.relaySession.SendDatagram(d)
}

// tapStream records one bridged stream's frames.
type tapStream struct {
	inner   readWriteCloserPair
	rec     *wireRecord
	onRead  func([]byte) // client → backend (client-opened streams)
	onWrite func([]byte) // backend → client (backend-opened streams)
}

func (s *tapStream) ReadMessage() ([]byte, error) {
	m, err := s.inner.ReadMessage()
	if err == nil {
		s.rec.mu.Lock()
		s.rec.add(m)
		if s.onRead != nil {
			s.onRead(m)
		}
		s.rec.mu.Unlock()
	}
	return m, err
}

func (s *tapStream) WriteMessage(m []byte) error {
	s.rec.mu.Lock()
	s.rec.add(m)
	if s.onWrite != nil {
		s.onWrite(m)
	}
	s.rec.mu.Unlock()
	return s.inner.WriteMessage(m)
}

func (s *tapStream) Close() error      { return s.inner.Close() }
func (s *tapStream) CloseWrite() error { closeWritePair(s.inner); return nil }
func (s *tapStream) Reset() error      { resetPair(s.inner); return nil }

// tapHub records every session bridged through h into the returned
// channel, one wireRecord per client connection.
func tapHub(h *hub, configure func(*wireRecord)) chan *wireRecord {
	records := make(chan *wireRecord, 16)
	h.mu.Lock()
	h.tap = func(client, backend relaySession) (relaySession, relaySession) {
		rec := &wireRecord{}
		if configure != nil {
			configure(rec)
		}
		records <- rec
		return &tapClient{relaySession: client, rec: rec}, backend
	}
	h.mu.Unlock()
	return records
}

// v2Backend registers a backend that knows the given client records and
// returns its listener and the Accept results.
type acceptOutcome struct {
	sess *Session
	err  error
}

func v2Backend(t *testing.T, relay string, backend crypto.Identity, records map[string]*crypto.PairingRecord, dgs map[string]uint64) (*Listener, chan acceptOutcome) {
	t.Helper()
	ctx, cancel := context.WithCancel(context.Background())
	t.Cleanup(cancel)
	var mu sync.Mutex
	l, _, err := Register(ctx, &RegisterArgs{
		Identity: backend,
		Pairing: func(peer string) (*crypto.PairingRecord, error) {
			mu.Lock()
			defer mu.Unlock()
			if rec, ok := records[peer]; ok {
				return rec, nil
			}
			return nil, fmt.Errorf("unknown client %s", peer)
		},
		Relay:     relay,
		TLS:       &tls.Config{InsecureSkipVerify: true},
		Datagrams: dgs,
	})
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { _ = l.Close() })
	outcomes := make(chan acceptOutcome, 16)
	go func() {
		for {
			s, err := l.Accept(ctx)
			if ctx.Err() != nil {
				return
			}
			outcomes <- acceptOutcome{s, err}
		}
	}()
	deadline := time.Now().Add(5 * time.Second)
	for l.ParkedListenCount() < listenPoolSize && time.Now().Before(deadline) {
		time.Sleep(5 * time.Millisecond)
	}
	return l, outcomes
}

func nextOutcome(t *testing.T, outcomes chan acceptOutcome, within time.Duration) acceptOutcome {
	t.Helper()
	select {
	case o := <-outcomes:
		return o
	case <-time.After(within):
		t.Fatalf("no Accept result within %v", within)
		return acceptOutcome{}
	}
}

func connectV2(ctx context.Context, relay string, id crypto.Identity, rec *crypto.PairingRecord, route string, dgs map[string]uint64) (*Session, error) {
	return Connect(ctx, &ConnectArgs{
		Record:    rec,
		Identity:  id,
		Route:     route,
		Relay:     relay,
		TLS:       &tls.Config{InsecureSkipVerify: true},
		Datagrams: dgs,
	})
}

// A full session: message 1, message 2, the confirm record, a stream
// with one message each way, a datagram, and a clean close.
func runGenuineSession(t *testing.T, relay string, cid crypto.Identity, crec *crypto.PairingRecord,
	outcomes chan acceptOutcome, route, streamName string, dgs map[string]uint64) {
	t.Helper()
	ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()
	client, err := connectV2(ctx, relay, cid, crec, route, dgs)
	if err != nil {
		t.Fatalf("connect: %v", err)
	}
	o := nextOutcome(t, outcomes, 5*time.Second)
	if o.err != nil {
		t.Fatalf("accept: %v", o.err)
	}
	backend := o.sess
	if backend.Route() != route || backend.PeerID() != cid.InstanceID() {
		t.Fatalf("backend sees route %q peer %q", backend.Route(), backend.PeerID())
	}
	st, err := client.OpenStream(ctx, streamName)
	if err != nil {
		t.Fatal(err)
	}
	if err := st.Send([]byte("hello backend")); err != nil {
		t.Fatal(err)
	}
	bst, err := backend.AcceptStream(ctx, streamName)
	if err != nil {
		t.Fatal(err)
	}
	if got, err := bst.Recv(ctx); err != nil || string(got) != "hello backend" {
		t.Fatalf("backend recv: %q %v", got, err)
	}
	if err := bst.Send([]byte("hello client")); err != nil {
		t.Fatal(err)
	}
	if got, err := st.Recv(ctx); err != nil || string(got) != "hello client" {
		t.Fatalf("client recv: %q %v", got, err)
	}
	for name := range dgs {
		if err := client.Datagram(name).Send([]byte("datagram payload")); err != nil {
			t.Fatal(err)
		}
		if _, err := backend.Datagram(name).Recv(ctx); err != nil {
			t.Fatal(err)
		}
	}
	_ = st.CloseWrite()
	_ = client.Close()
	_ = backend.Close()
}

// No plaintext device ID, route or stream name crosses the relay
// (sections 4 and 6.7; audit M5).
func TestV2NoPlaintextIdentityRouteOrNameOnTheWire(t *testing.T) {
	relay, h := startTapRelay(t)
	records := tapHub(h, nil)
	bid, cid := testIdentity(t, "backend"), testIdentity(t, "client")
	crec, brec := testRecords(t, cid, bid, relay)
	dgs := map[string]uint64{"telemetry-channel": 7}
	_, outcomes := v2Backend(t, relay, bid, map[string]*crypto.PairingRecord{cid.InstanceID(): brec}, dgs)

	const route = "secret-route-alpha"
	const streamName = "secret-stream-bravo"
	runGenuineSession(t, relay, cid, crec, outcomes, route, streamName, dgs)
	rec := <-records

	rec.mu.Lock()
	defer rec.mu.Unlock()
	if len(rec.toBackend) == 0 || len(rec.toBackend[0]) != 96+1+len(route) {
		t.Fatalf("first client frame is not message 1 (%d frames)", len(rec.toBackend))
	}
	wire := rec.all.Bytes()
	for what, needle := range map[string][]byte{
		"client instance ID":      []byte(cid.InstanceID()),
		"client static key":       cid.PublicKey(),
		"route":                   []byte(route),
		"stream name":             []byte(streamName),
		"datagram channel name":   []byte("telemetry-channel"),
		"stream message":          []byte("hello backend"),
		"datagram payload":        []byte("datagram payload"),
		"reserved library labels": []byte("pigeon."),
	} {
		if bytes.Contains(wire, needle) {
			t.Errorf("%s appears in cleartext on the wire", what)
		}
	}
}

// Audit H1: a relay that records a whole client session and replays it
// to the backend never gets a session accepted, and nothing reaches the
// backend application.
func TestV2ReplayedSessionNeverAccepted(t *testing.T) {
	relay, h := startTapRelay(t)
	records := tapHub(h, nil)
	bid, cid := testIdentity(t, "backend"), testIdentity(t, "client")
	crec, brec := testRecords(t, cid, bid, relay)
	dgs := map[string]uint64{"events": 3}
	_, outcomes := v2Backend(t, relay, bid, map[string]*crypto.PairingRecord{cid.InstanceID(): brec}, dgs)

	runGenuineSession(t, relay, cid, crec, outcomes, "game-1", "chat", dgs)
	rec := <-records
	rec.mu.Lock()
	primary := append([][]byte(nil), rec.toBackend...)
	streams := append([][][]byte(nil), rec.streams...)
	datagrams := append([][]byte(nil), rec.datagrams...)
	rec.mu.Unlock()
	if len(primary) < 2 || len(streams) == 0 {
		t.Fatalf("recording too short: %d primary frames, %d streams", len(primary), len(streams))
	}

	// Replay it, byte for byte, as a fresh client connection.
	ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()
	tr, err := dialInitiator(ctx, relay, bid.InstanceID(), Config{TLS: &tls.Config{InsecureSkipVerify: true}})
	if err != nil {
		t.Fatal(err)
	}
	defer tr.Close()
	<-records // the replay's own recording
	for _, f := range primary {
		if err := writeMessage(tr.primary, f); err != nil {
			break // the backend aborted
		}
	}
	for _, frames := range streams {
		rwc, err := tr.OpenStream()
		if err != nil {
			break
		}
		for _, f := range frames {
			if writeMessage(rwc, f) != nil {
				break
			}
		}
	}
	for _, d := range datagrams {
		_ = tr.SendDatagram(d)
	}

	o := nextOutcome(t, outcomes, 2*DefaultHandshakeDeadline)
	if o.sess != nil {
		_ = o.sess.Close()
		t.Fatal("the backend accepted a replayed session")
	}
	if !errors.Is(o.err, ErrHandshake) {
		t.Fatalf("replay: Accept error %v, want ErrHandshake", o.err)
	}
	// The backend aborted the connection without delivering anything.
	if _, err := readMessage(tr.primary); err == nil {
		// Message 2 (fresh) may arrive first; after it the connection ends.
		if _, err := readMessage(tr.primary); err == nil {
			t.Fatal("the backend kept talking to the replay")
		}
	}
	select {
	case o := <-outcomes:
		t.Fatalf("a second Accept result after the replay: %+v", o)
	case <-time.After(200 * time.Millisecond):
	}
}

// A relay that rewrites any one byte of message 1 or message 2 makes the
// handshake fail on both sides.
func TestV2HandshakeTamperFailsBothSides(t *testing.T) {
	relay, h := startTapRelay(t)
	bid, cid := testIdentity(t, "backend"), testIdentity(t, "client")
	crec, brec := testRecords(t, cid, bid, relay)
	_, outcomes := v2Backend(t, relay, bid, map[string]*crypto.PairingRecord{cid.InstanceID(): brec}, nil)

	const route = "r"
	cases := []struct {
		toBackend bool
		pos       int
	}{
		{true, 0}, {true, 40}, {true, 80}, {true, 96 + 1 + len(route) - 1}, // message 1: e, s, payload, tag
		{false, 0}, {false, 32}, {false, 47}, // message 2: e, tag
	}
	for _, c := range cases {
		tapHub(h, func(r *wireRecord) {
			r.rewrite = func(toBackend bool, n int, frame []byte) []byte {
				if toBackend != c.toBackend || n != 0 || c.pos >= len(frame) {
					return frame
				}
				out := append([]byte(nil), frame...)
				out[c.pos] ^= 0x01
				return out
			}
		})
		ctx, cancel := context.WithTimeout(context.Background(), 2*DefaultHandshakeDeadline)
		client, err := connectV2(ctx, relay, cid, crec, route, nil)
		cancel()
		if err == nil {
			_ = client.Close()
			t.Fatalf("message %d byte %d tampered: client got a session", map[bool]int{true: 1, false: 2}[c.toBackend], c.pos)
		}
		o := nextOutcome(t, outcomes, 2*DefaultHandshakeDeadline)
		if o.sess != nil {
			_ = o.sess.Close()
			t.Fatalf("tampered handshake: backend accepted a session")
		}
	}
}

// Two sessions from one record share no traffic key in either
// direction (section 10). The confirm record (client → backend, counter
// 0, empty) and the first frame of a backend-opened stream with the same
// name are deterministic functions of the keys, so equal keys would make
// them equal.
func TestV2TwoSessionsFromOneRecordHaveDistinctKeys(t *testing.T) {
	relay, h := startTapRelay(t)
	records := tapHub(h, nil)
	bid, cid := testIdentity(t, "backend"), testIdentity(t, "client")
	crec, brec := testRecords(t, cid, bid, relay)
	_, outcomes := v2Backend(t, relay, bid, map[string]*crypto.PairingRecord{cid.InstanceID(): brec}, nil)

	var confirms, opens [][]byte
	for range 2 {
		ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
		client, err := connectV2(ctx, relay, cid, crec, "", nil)
		if err != nil {
			t.Fatal(err)
		}
		o := nextOutcome(t, outcomes, 5*time.Second)
		if o.err != nil {
			t.Fatal(o.err)
		}
		bst, err := o.sess.OpenStream(ctx, "same-name")
		if err != nil {
			t.Fatal(err)
		}
		if _, err := client.AcceptStream(ctx, "same-name"); err != nil {
			t.Fatal(err)
		}
		_ = bst.Close()
		rec := <-records
		rec.mu.Lock()
		confirms = append(confirms, rec.toBackend[1])
		opens = append(opens, rec.opened[0][0])
		rec.mu.Unlock()
		_ = client.Close()
		_ = o.sess.Close()
		cancel()
	}
	if len(confirms[0]) != 17 {
		t.Fatalf("confirm record is %d bytes, want 17", len(confirms[0]))
	}
	if bytes.Equal(confirms[0], confirms[1]) {
		t.Fatal("client → backend keys repeat across sessions")
	}
	if bytes.Equal(opens[0], opens[1]) {
		t.Fatal("backend → client keys repeat across sessions")
	}
}

// A client that stops part-way through the handshake is dropped at the
// handshake deadline, and its listen-pool worker re-parks: with every
// worker so stalled, a real client still connects. The relay forwards
// whole frames, so the stall a relay or client can produce is a valid
// message 1 (here a replayed one) followed by silence instead of the
// confirm record.
func TestV2SilentConnectionDroppedAtDeadline(t *testing.T) {
	const deadline = 300 * time.Millisecond
	prev := handshakeDeadlineNs.Swap(int64(deadline))
	defer handshakeDeadlineNs.Store(prev)

	relay, h := startTapRelay(t)
	records := tapHub(h, nil)
	bid, cid := testIdentity(t, "backend"), testIdentity(t, "client")
	crec, brec := testRecords(t, cid, bid, relay)
	l, outcomes := v2Backend(t, relay, bid, map[string]*crypto.PairingRecord{cid.InstanceID(): brec}, nil)

	ctx, cancel := context.WithTimeout(context.Background(), 20*time.Second)
	defer cancel()
	genuine, err := connectV2(ctx, relay, cid, crec, "", nil)
	if err != nil {
		t.Fatal(err)
	}
	if o := nextOutcome(t, outcomes, 5*time.Second); o.err != nil {
		t.Fatal(o.err)
	} else {
		_ = o.sess.Close()
	}
	_ = genuine.Close()
	rec := <-records
	rec.mu.Lock()
	msg1 := append([]byte(nil), rec.toBackend[0]...)
	rec.mu.Unlock()
	waitFor(t, "the pool to re-park", func() bool { return l.ParkedListenCount() == listenPoolSize })

	var stalled []*transport
	for range listenPoolSize {
		tr, err := dialInitiator(ctx, relay, bid.InstanceID(), Config{TLS: &tls.Config{InsecureSkipVerify: true}})
		if err != nil {
			t.Fatal(err)
		}
		stalled = append(stalled, tr)
		<-records
		if err := writeMessage(tr.primary, msg1); err != nil {
			t.Fatal(err)
		}
	}
	defer func() {
		for _, tr := range stalled {
			_ = tr.Close()
		}
	}()
	start := time.Now()
	for range listenPoolSize {
		o := nextOutcome(t, outcomes, 10*deadline)
		if o.sess != nil || !errors.Is(o.err, ErrHandshake) {
			t.Fatalf("stalled client: %+v, want ErrHandshake", o)
		}
	}
	if took := time.Since(start); took > 5*deadline {
		t.Fatalf("stalled clients were dropped after %v, deadline %v", took, deadline)
	}
	// Each stalled connection was aborted: after message 2 it ends.
	for _, tr := range stalled {
		_, _ = readMessage(tr.primary)
		if _, err := readMessage(tr.primary); err == nil {
			t.Fatal("a stalled connection was left open")
		}
	}
	// Every worker re-parked: a real client gets a session.
	waitFor(t, "the pool to re-park", func() bool { return l.ParkedListenCount() == listenPoolSize })
	client, err := connectV2(ctx, relay, cid, crec, "", nil)
	if err != nil {
		t.Fatalf("connect after the stalls: %v", err)
	}
	defer client.Close()
	o := nextOutcome(t, outcomes, 5*time.Second)
	if o.err != nil {
		t.Fatal(o.err)
	}
	_ = o.sess.Close()
}

// A client with no record on the backend gets no session; the backend
// reports the unknown peer and tells the client nothing.
func TestV2UnknownClientRefused(t *testing.T) {
	relay, _ := startTapRelay(t)
	bid, cid := testIdentity(t, "backend"), testIdentity(t, "client")
	crec, _ := testRecords(t, cid, bid, relay)
	_, outcomes := v2Backend(t, relay, bid, map[string]*crypto.PairingRecord{}, nil)
	ctx, cancel := context.WithTimeout(context.Background(), 2*DefaultHandshakeDeadline)
	defer cancel()
	if s, err := connectV2(ctx, relay, cid, crec, "", nil); err == nil {
		_ = s.Close()
		t.Fatal("an unpaired client got a session")
	}
	o := nextOutcome(t, outcomes, 5*time.Second)
	if o.sess != nil || !errors.Is(o.err, ErrUnknownPeer) {
		t.Fatalf("Accept: %+v, want ErrUnknownPeer", o)
	}
}
