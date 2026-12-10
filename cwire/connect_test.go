// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package cwire_test

import (
	"bytes"
	"crypto/rand"
	"errors"
	"io"
	"path/filepath"
	"strings"
	"sync"
	"testing"
	"unsafe"

	"github.com/marcelocantos/pigeon/crypto"
	"github.com/marcelocantos/pigeon/cwire"
)

// bpipeWire is a blocking in-memory wire shared by two bpipeTransport
// endpoints. Unlike pipeTransport (which returns "empty" immediately),
// each channel blocks until a message is enqueued, as the session
// handshake's two sides need: each blocks reading the other's message.
type bpipeWire struct {
	// streams is indexed by the same handle pointer used by the sender.
	// Each map value is a buffered channel of byte slices.
	mu      sync.Mutex
	streams map[unsafe.Pointer]chan []byte // per-stream message queue
	closed  map[unsafe.Pointer]bool
	accept  chan unsafe.Pointer // stream accept queue
	dgs     chan []byte         // datagram queue
}

func newBpipeWire() *bpipeWire {
	return &bpipeWire{
		streams: make(map[unsafe.Pointer]chan []byte),
		closed:  make(map[unsafe.Pointer]bool),
		accept:  make(chan unsafe.Pointer, 64),
		dgs:     make(chan []byte, 64),
	}
}

func (w *bpipeWire) streamChan(h unsafe.Pointer) chan []byte {
	w.mu.Lock()
	defer w.mu.Unlock()
	ch, ok := w.streams[h]
	if !ok {
		ch = make(chan []byte, 128)
		w.streams[h] = ch
	}
	return ch
}

// bpipeTransport implements GoTransport over two bpipeWires.
// Writes go to `out`; reads come from `in`.
type bpipeTransport struct {
	in  *bpipeWire
	out *bpipeWire
}

func newBpipeTransportPair() (a, b *bpipeTransport) {
	wireA := newBpipeWire()
	wireB := newBpipeWire()
	a = &bpipeTransport{in: wireA, out: wireB}
	b = &bpipeTransport{in: wireB, out: wireA}
	return
}

func (t *bpipeTransport) OpenStream() (unsafe.Pointer, error) {
	h := mintPipeHandle() // reuse the BSS-backed handle allocator from gotransport_test.go
	t.out.accept <- h
	return h, nil
}

func (t *bpipeTransport) AcceptStream() (unsafe.Pointer, error) {
	h, ok := <-t.in.accept
	if !ok {
		return nil, errors.New("bpipe: accept channel closed")
	}
	return h, nil
}

func (t *bpipeTransport) SendOnStream(handle unsafe.Pointer, msg []byte) error {
	cp := make([]byte, len(msg))
	copy(cp, msg)
	t.out.mu.Lock()
	closed := t.out.closed[handle]
	t.out.mu.Unlock()
	if closed {
		return errors.New("bpipe: stream closed")
	}
	t.out.streamChan(handle) <- cp
	return nil
}

func (t *bpipeTransport) RecvOnStream(handle unsafe.Pointer) ([]byte, error) {
	msg, ok := <-t.in.streamChan(handle)
	if !ok {
		return nil, io.EOF
	}
	return msg, nil
}

// CloseStream ends this side's direction: the peer's reads return EOF.
func (t *bpipeTransport) CloseStream(handle unsafe.Pointer) error {
	ch := t.out.streamChan(handle)
	t.out.mu.Lock()
	defer t.out.mu.Unlock()
	if !t.out.closed[handle] {
		t.out.closed[handle] = true
		close(ch)
	}
	return nil
}

func (t *bpipeTransport) ResetStream(handle unsafe.Pointer) error { return t.CloseStream(handle) }

func (t *bpipeTransport) SendDatagram(payload []byte) error {
	cp := make([]byte, len(payload))
	copy(cp, payload)
	t.out.dgs <- cp
	return nil
}

func (t *bpipeTransport) RecvDatagram() ([]byte, error) {
	d, ok := <-t.in.dgs
	if !ok {
		return nil, errors.New("bpipe: datagram channel closed")
	}
	return d, nil
}

// pairedIdentities returns a client and a backend identity and the two
// records a pairing between them would have stored.
func pairedIdentities(t *testing.T) (client, backend crypto.Identity, crec, brec *crypto.PairingRecord) {
	t.Helper()
	dir := t.TempDir()
	client, err := crypto.NewFileIdentity(filepath.Join(dir, "client.json"))
	if err != nil {
		t.Fatal(err)
	}
	backend, err = crypto.NewFileIdentity(filepath.Join(dir, "backend.json"))
	if err != nil {
		t.Fatal(err)
	}
	secret := make([]byte, 32)
	if _, err := rand.Read(secret); err != nil {
		t.Fatal(err)
	}
	crec = &crypto.PairingRecord{
		Role: crypto.RoleInitiator, LocalStaticPublic: client.PublicKey(),
		PeerStaticPublic: backend.PublicKey(), PeerInstanceID: backend.InstanceID(),
		PairingSecret: secret, RelayURL: "https://relay.example",
	}
	brec = &crypto.PairingRecord{
		Role: crypto.RoleResponder, LocalStaticPublic: backend.PublicKey(),
		PeerStaticPublic: client.PublicKey(), PeerInstanceID: client.InstanceID(),
		PairingSecret: append([]byte(nil), secret...),
	}
	return client, backend, crec, brec
}

type handshakeResult struct {
	client, backend       *cwire.Session
	clientErr, backendErr error
}

// runHandshake runs Connect and Accept concurrently over a blocking
// in-memory transport pair.
func runHandshake(t *testing.T, client, backend crypto.Identity, crec *crypto.PairingRecord,
	lookup func([]byte) (*crypto.PairingRecord, bool), route string, dgs []cwire.DatagramChannel) handshakeResult {
	t.Helper()
	ta, tb := newBpipeTransportPair()
	refA, refB := cwire.NewGoTransportRef(ta), cwire.NewGoTransportRef(tb)
	var r handshakeResult
	var wg sync.WaitGroup
	wg.Add(2)
	go func() {
		defer wg.Done()
		primary, _ := ta.OpenStream()
		r.client, r.clientErr = cwire.Connect(&cwire.ConnectArgs{
			Ref: refA, Primary: primary, Identity: client, Record: crec, Route: route, Datagrams: dgs,
			Challenge: testChallenge,
		})
		if r.clientErr != nil {
			_ = ta.CloseStream(primary) // releases a backend waiting for the confirm
		}
	}()
	go func() {
		defer wg.Done()
		primary, _ := tb.AcceptStream()
		r.backend, r.backendErr = cwire.Accept(&cwire.AcceptArgs{
			Ref: refB, Primary: primary, Identity: backend, Lookup: lookup, Datagrams: dgs,
		})
		if r.backendErr != nil {
			_ = tb.CloseStream(primary) // the abort: the client's read ends
		}
	}()
	wg.Wait()
	t.Cleanup(func() {
		r.client.Close()
		r.backend.Close()
		refA.Close()
		refB.Close()
	})
	return r
}

// TestConnectAcceptRoundTrip runs the v2 session handshake (Connect as
// the initiator, Accept as the responder) over a blocking in-memory
// transport, then a stream and a datagram on the resulting sessions.
func TestConnectAcceptRoundTrip(t *testing.T) {
	client, backend, crec, brec := pairedIdentities(t)
	dgs := []cwire.DatagramChannel{{Name: "events", ID: 5}}
	var lookedUp []byte
	r := runHandshake(t, client, backend, crec, func(peer []byte) (*crypto.PairingRecord, bool) {
		lookedUp = append([]byte(nil), peer...)
		return brec, true
	}, "game-7", dgs)
	if r.clientErr != nil || r.backendErr != nil {
		t.Fatalf("handshake: client %v, backend %v", r.clientErr, r.backendErr)
	}
	// The backend found the record by the client's authenticated key.
	if !bytes.Equal(lookedUp, client.PublicKey()) {
		t.Fatal("lookup was not keyed by the client's static key")
	}
	if r.backend.PeerInstanceID() != client.InstanceID() || r.client.PeerInstanceID() != backend.InstanceID() {
		t.Fatalf("peer IDs: backend sees %q, client sees %q", r.backend.PeerInstanceID(), r.client.PeerInstanceID())
	}
	if r.backend.Route() != "game-7" {
		t.Fatalf("route: %q", r.backend.Route())
	}

	st, err := r.client.OpenStream("chat")
	if err != nil {
		t.Fatal(err)
	}
	if err := st.Send([]byte("hello")); err != nil {
		t.Fatal(err)
	}
	bst, err := r.backend.AcceptIncomingStream("chat")
	if err != nil {
		t.Fatal(err)
	}
	if got, err := bst.Recv(); err != nil || !bytes.Equal(got, []byte("hello")) {
		t.Fatalf("recv: %q %v", got, err)
	}
	d, err := r.client.Datagram("events")
	if err != nil {
		t.Fatal(err)
	}
	if err := d.Send([]byte("e1")); err != nil {
		t.Fatal(err)
	}
	payload, part, err := r.backend.RecvDatagram()
	if err != nil || string(payload) != "e1" || part.ChannelID != 5 || part.Total != 1 {
		t.Fatalf("datagram: %q %+v %v", payload, part, err)
	}
}

func TestAcceptUnknownPeer(t *testing.T) {
	client, backend, crec, _ := pairedIdentities(t)
	r := runHandshake(t, client, backend, crec, func([]byte) (*crypto.PairingRecord, bool) {
		return nil, false
	}, "", nil)
	if !errors.Is(r.backendErr, cwire.ErrUnknownPeer) || r.backend != nil {
		t.Fatalf("backend: %v, want ErrUnknownPeer", r.backendErr)
	}
	if !errors.Is(r.clientErr, cwire.ErrHandshake) || r.client != nil {
		t.Fatalf("client: %v, want ErrHandshake", r.clientErr)
	}
}

// A lookup that returns a record for another peer, or a non-responder
// record, is refused: the record must belong to the authenticated key.
func TestAcceptRefusesMismatchedRecord(t *testing.T) {
	client, backend, crec, brec := pairedIdentities(t)
	for name, bad := range map[string]*crypto.PairingRecord{
		"wrong peer": func() *crypto.PairingRecord {
			r := *brec
			r.PeerStaticPublic = append([]byte(nil), brec.PeerStaticPublic...)
			r.PeerStaticPublic[0] ^= 1
			return &r
		}(),
		"initiator record": crec,
	} {
		r := runHandshake(t, client, backend, crec, func([]byte) (*crypto.PairingRecord, bool) {
			return bad, true
		}, "", nil)
		if r.backend != nil || r.client != nil || !errors.Is(r.backendErr, cwire.ErrUnknownPeer) {
			t.Fatalf("%s: backend %v, client %v", name, r.backendErr, r.clientErr)
		}
	}
}

// The wrong pairing secret fails the handshake on both sides.
func TestWrongPairingSecretFails(t *testing.T) {
	client, backend, crec, brec := pairedIdentities(t)
	other := *brec
	other.PairingSecret = make([]byte, 32)
	r := runHandshake(t, client, backend, crec, func([]byte) (*crypto.PairingRecord, bool) {
		return &other, true
	}, "", nil)
	if r.client != nil || r.backend != nil {
		t.Fatal("a session was built with mismatched pairing secrets")
	}
	if !errors.Is(r.clientErr, cwire.ErrHandshake) || !errors.Is(r.backendErr, cwire.ErrHandshake) {
		t.Fatalf("client %v, backend %v", r.clientErr, r.backendErr)
	}
}

// testChallenge stands in for the relay's admission challenge
// (docs/protocol-v2.md section 5.5): these tests have no relay.
var testChallenge = []byte("pigeon-test-admission-challenge!")

func TestConnectRejectsBadArguments(t *testing.T) {
	client, _, crec, brec := pairedIdentities(t)
	ta, _ := newBpipeTransportPair()
	ref := cwire.NewGoTransportRef(ta)
	defer ref.Close()
	primary, _ := ta.OpenStream()
	for name, args := range map[string]*cwire.ConnectArgs{
		"responder record": {Ref: ref, Primary: primary, Identity: client, Record: brec, Challenge: testChallenge},
		"long route":       {Ref: ref, Primary: primary, Identity: client, Record: crec, Route: strings.Repeat("r", cwire.MaxRoute+1), Challenge: testChallenge},
		"NUL in route":     {Ref: ref, Primary: primary, Identity: client, Record: crec, Route: "a\x00b", Challenge: testChallenge},
		"no identity":      {Ref: ref, Primary: primary, Record: crec, Challenge: testChallenge},
		"no challenge":     {Ref: ref, Primary: primary, Identity: client, Record: crec},
		"short challenge":  {Ref: ref, Primary: primary, Identity: client, Record: crec, Challenge: testChallenge[:31]},
	} {
		if s, err := cwire.Connect(args); err == nil {
			s.Close()
			t.Fatalf("%s: Connect succeeded", name)
		}
	}
}
