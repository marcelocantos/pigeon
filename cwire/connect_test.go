// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package cwire_test

import (
	"bytes"
	"errors"
	"sync"
	"testing"
	"unsafe"

	"github.com/marcelocantos/pigeon/cwire"
)

// bpipeWire is a blocking in-memory wire shared by two bpipeTransport
// endpoints. Unlike pipeTransport (which returns "empty" immediately),
// each channel blocks until a message is enqueued. This is needed for
// the activation handshake which requires true bidirectional blocking I/O:
// the client sends auth_request then blocks waiting for auth_ok, while
// the backend reads auth_request then sends auth_ok.
type bpipeWire struct {
	// streams is indexed by the same handle pointer used by the sender.
	// Each map value is a buffered channel of byte slices.
	mu      sync.Mutex
	streams map[unsafe.Pointer]chan []byte // per-stream message queue
	accept  chan unsafe.Pointer            // stream accept queue
	dgs     chan []byte                    // datagram queue
}

func newBpipeWire() *bpipeWire {
	return &bpipeWire{
		streams: make(map[unsafe.Pointer]chan []byte),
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
	t.out.streamChan(handle) <- cp
	return nil
}

func (t *bpipeTransport) RecvOnStream(handle unsafe.Pointer) ([]byte, error) {
	msg, ok := <-t.in.streamChan(handle)
	if !ok {
		return nil, errors.New("bpipe: stream closed")
	}
	return msg, nil
}

func (t *bpipeTransport) CloseStream(handle unsafe.Pointer) error {
	return nil
}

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

// TestConnectActivationRoundTrip runs pigeon_connect_on_transport (client) and
// pigeon_v1_accept_on_transport (backend) against each other over the blocking
// in-memory transport pair, then verifies stream and datagram round-trips on
// the resulting v2 sessions.
//
// Topology:
//
//	client side:  ta (bpipeTransport) → refA → Connect
//	backend side: tb (bpipeTransport) → refB → AcceptOnTransport
//
// Both activation functions perform blocking I/O so they run concurrently.
func TestConnectActivationRoundTrip(t *testing.T) {
	// Generate real X25519 key pairs so ECDH produces a real shared secret.
	// The HKDF used by pigeon_connect_on_transport and DeriveSessionChannel
	// is keyed from DH(client_priv, backend_pub) == DH(backend_priv, client_pub),
	// so both sides derive the same session keys when they hold the correct
	// peer public key.
	clientKP, err := cwire.GenerateKeypair()
	if err != nil {
		t.Fatalf("GenerateKeypair (client): %v", err)
	}
	backendKP, err := cwire.GenerateKeypair()
	if err != nil {
		t.Fatalf("GenerateKeypair (backend): %v", err)
	}

	// Client's PairingRecord: local = client keys, peer = backend pubkey.
	clientRec := &cwire.PairingRecordV1{
		PeerInstanceID: "backend-001",
		LocalPrivKey:   clientKP.PrivKey,
		LocalPubKey:    clientKP.PubKey,
		PeerPubKey:     backendKP.PubKey,
	}
	// Backend's PairingRecord: local = backend keys, peer = client pubkey.
	backendRec := &cwire.PairingRecordV1{
		PeerInstanceID: "client-001",
		LocalPrivKey:   backendKP.PrivKey,
		LocalPubKey:    backendKP.PubKey,
		PeerPubKey:     clientKP.PubKey,
	}

	ta, tb := newBpipeTransportPair()

	refA := cwire.NewGoTransportRef(ta)
	defer refA.Close()
	refB := cwire.NewGoTransportRef(tb)
	defer refB.Close()

	const deviceID = "device-abc123"
	const peerIID = "backend-001"

	dgs := []cwire.DatagramChannel{{Name: "events", ID: 5}}

	var (
		clientSess  *cwire.Session
		backendSess *cwire.Session
		backendDev  string
		wg          sync.WaitGroup
		clientErr   error
		backendErr  error
	)

	wg.Add(2)

	go func() {
		defer wg.Done()
		primary, err := ta.OpenStream()
		if err != nil {
			clientErr = err
			return
		}
		clientSess, clientErr = cwire.Connect(&cwire.ConnectArgs{
			Ref:            refA,
			Primary:        primary,
			PeerInstanceID: peerIID,
			DeviceID:       deviceID,
			Record:         clientRec,
			Datagrams:      dgs,
		})
	}()

	go func() {
		defer wg.Done()
		stream, err := tb.AcceptStream()
		if err != nil {
			backendErr = err
			return
		}
		backendSess, backendDev, _, backendErr = cwire.AcceptOnTransport(&cwire.AcceptOnTransportArgs{
			Ref:     refB,
			Primary: stream,
			// Under T45 activation mode writes no primary header — the
			// client's auth_request is the first message on the pipe.
			ResolveFn: func(id string) (*cwire.PairingRecordV1, bool) {
				if id == deviceID {
					return backendRec, true
				}
				return nil, false
			},
			Datagrams: dgs,
		})
	}()

	wg.Wait()

	if clientErr != nil {
		t.Fatalf("Connect: %v", clientErr)
	}
	if backendErr != nil {
		t.Fatalf("AcceptOnTransport: %v", backendErr)
	}
	if backendDev != deviceID {
		t.Fatalf("backend: got device_id %q, want %q", backendDev, deviceID)
	}

	defer clientSess.Close()
	defer backendSess.Close()

	// Client opens a named stream; backend accepts it by name.
	cStream, err := clientSess.OpenStream("chat")
	if err != nil {
		t.Fatalf("client OpenStream: %v", err)
	}
	defer cStream.Free()

	bStream, err := backendSess.AcceptIncomingStream("chat")
	if err != nil {
		t.Fatalf("backend AcceptIncomingStream: %v", err)
	}
	defer bStream.Free()
	if bStream.Name() != "chat" {
		t.Fatalf("stream name: got %q, want %q", bStream.Name(), "chat")
	}

	// Stream round-trip: client → backend.
	if err := cStream.Send([]byte("hello from client")); err != nil {
		t.Fatalf("client Send: %v", err)
	}
	got, err := bStream.Recv()
	if err != nil {
		t.Fatalf("backend Recv: %v", err)
	}
	if !bytes.Equal(got, []byte("hello from client")) {
		t.Fatalf("backend Recv: got %q", got)
	}

	// Stream round-trip: backend → client.
	if err := bStream.Send([]byte("hi from backend")); err != nil {
		t.Fatalf("backend Send: %v", err)
	}
	got, err = cStream.Recv()
	if err != nil {
		t.Fatalf("client Recv: %v", err)
	}
	if !bytes.Equal(got, []byte("hi from backend")) {
		t.Fatalf("client Recv: got %q", got)
	}

	// Datagram round-trip: client → backend.
	cDg, err := clientSess.Datagram("events")
	if err != nil {
		t.Fatalf("client Datagram: %v", err)
	}
	bDg, err := backendSess.Datagram("events")
	if err != nil {
		t.Fatalf("backend Datagram: %v", err)
	}

	if err := cDg.Send([]byte("event-1")); err != nil {
		t.Fatalf("client dg Send: %v", err)
	}
	got, err = bDg.Recv()
	if err != nil {
		t.Fatalf("backend dg Recv: %v", err)
	}
	if !bytes.Equal(got, []byte("event-1")) {
		t.Fatalf("backend dg Recv: got %q", got)
	}

	// Datagram round-trip: backend → client.
	if err := bDg.Send([]byte("ack-1")); err != nil {
		t.Fatalf("backend dg Send: %v", err)
	}
	got, err = cDg.Recv()
	if err != nil {
		t.Fatalf("client dg Recv: %v", err)
	}
	if !bytes.Equal(got, []byte("ack-1")) {
		t.Fatalf("client dg Recv: got %q", got)
	}
}

// TestConnectRequiresRecord verifies that the old plaintext pairing mode
// is gone: Connect without a PairingRecord fails and sends nothing (pairing
// runs on a pairing pipe, not a session).
func TestConnectRequiresRecord(t *testing.T) {
	ta, _ := newBpipeTransportPair()

	refA := cwire.NewGoTransportRef(ta)
	defer refA.Close()

	primary, err := ta.OpenStream()
	if err != nil {
		t.Fatalf("OpenStream: %v", err)
	}

	sess, err := cwire.Connect(&cwire.ConnectArgs{
		Ref:            refA,
		Primary:        primary,
		PeerInstanceID: "backend-002",
		DeviceID:       "",
		Record:         nil,
		Datagrams:      nil,
	})
	if err == nil {
		sess.Close()
		t.Fatal("Connect without a Record must fail: there is no key-less session")
	}
}
