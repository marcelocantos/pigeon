// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"context"
	"crypto/rand"
	"errors"
	"io"
	"os"
	"sync"
	"sync/atomic"
	"testing"
	"time"

	"github.com/marcelocantos/pigeon/crypto"
	"github.com/marcelocantos/pigeon/cwire"
)

// An in-memory carrier for unit tests: two *transport values joined
// back to back, with unbounded buffered streams that support FIN
// (CloseWrite), reset and read deadlines. The sessions on it are real:
// the C core runs the v2 handshake and every record.

var errMemReset = errors.New("mem stream reset")

// memHalf is one direction of a stream.
type memHalf struct {
	mu       sync.Mutex
	cond     *sync.Cond
	buf      []byte
	fin      bool
	err      error
	deadline time.Time
	timer    *time.Timer
}

func newMemHalf() *memHalf {
	h := &memHalf{}
	h.cond = sync.NewCond(&h.mu)
	return h
}

func (h *memHalf) write(p []byte) (int, error) {
	h.mu.Lock()
	defer h.mu.Unlock()
	if h.err != nil {
		return 0, h.err
	}
	if h.fin {
		return 0, io.ErrClosedPipe
	}
	h.buf = append(h.buf, p...)
	h.cond.Broadcast()
	return len(p), nil
}

func (h *memHalf) read(p []byte) (int, error) {
	h.mu.Lock()
	defer h.mu.Unlock()
	for len(h.buf) == 0 && h.err == nil && !h.fin {
		if !h.deadline.IsZero() && !time.Now().Before(h.deadline) {
			return 0, os.ErrDeadlineExceeded
		}
		h.cond.Wait()
	}
	if len(h.buf) > 0 {
		n := copy(p, h.buf)
		h.buf = h.buf[n:]
		return n, nil
	}
	if h.err != nil {
		return 0, h.err
	}
	return 0, io.EOF
}

func (h *memHalf) finish() {
	h.mu.Lock()
	h.fin = true
	h.cond.Broadcast()
	h.mu.Unlock()
}

func (h *memHalf) fail(err error) {
	h.mu.Lock()
	if h.err == nil {
		h.err = err
	}
	h.buf = nil
	h.cond.Broadcast()
	h.mu.Unlock()
}

func (h *memHalf) setDeadline(t time.Time) {
	h.mu.Lock()
	defer h.mu.Unlock()
	h.deadline = t
	if h.timer != nil {
		h.timer.Stop()
		h.timer = nil
	}
	if !t.IsZero() {
		h.timer = time.AfterFunc(time.Until(t), func() {
			h.mu.Lock()
			h.cond.Broadcast()
			h.mu.Unlock()
		})
	}
}

// memStream is one endpoint of a bidirectional stream.
type memStream struct {
	in, out *memHalf
}

func newMemStreamPair() (*memStream, *memStream) {
	ab, ba := newMemHalf(), newMemHalf()
	return &memStream{in: ba, out: ab}, &memStream{in: ab, out: ba}
}

func (s *memStream) Read(p []byte) (int, error)  { return s.in.read(p) }
func (s *memStream) Write(p []byte) (int, error) { return s.out.write(p) }
func (s *memStream) Close() error                { s.out.finish(); return nil }
func (s *memStream) CloseWrite() error           { s.out.finish(); return nil }

// CancelRead stops reading, as a QUIC stream's CancelRead does: a Read
// blocked on the stream returns an error.
func (s *memStream) CancelRead() { s.in.fail(io.ErrClosedPipe) }
func (s *memStream) Reset() error {
	s.out.fail(errMemReset)
	s.in.fail(errMemReset)
	return nil
}
func (s *memStream) SetReadDeadline(t time.Time) error  { s.in.setDeadline(t); return nil }
func (s *memStream) SetWriteDeadline(t time.Time) error { return nil }

// memConn is one endpoint of a connection: opens streams toward its
// peer, accepts the peer's, and exchanges datagrams.
type memConn struct {
	peer     *memConn
	incoming chan io.ReadWriteCloser
	dgs      chan []byte
	done     chan struct{}
	once     sync.Once

	mu      sync.Mutex
	streams []*memStream

	// tap, when set, sees every datagram this endpoint sends.
	tap func([]byte) []byte
}

func newMemConnPair() (*memConn, *memConn) {
	a := &memConn{incoming: make(chan io.ReadWriteCloser, 64), dgs: make(chan []byte, 256), done: make(chan struct{})}
	b := &memConn{incoming: make(chan io.ReadWriteCloser, 64), dgs: make(chan []byte, 256), done: make(chan struct{})}
	a.peer, b.peer = b, a
	return a, b
}

func (c *memConn) track(s ...*memStream) {
	c.mu.Lock()
	c.streams = append(c.streams, s...)
	c.mu.Unlock()
}

func (c *memConn) OpenStream() (io.ReadWriteCloser, error) {
	select {
	case <-c.done:
		return nil, io.ErrClosedPipe
	default:
	}
	mine, theirs := newMemStreamPair()
	c.track(mine)
	c.peer.track(theirs)
	select {
	case c.peer.incoming <- theirs:
	case <-c.peer.done:
		return nil, io.ErrClosedPipe
	}
	return mine, nil
}

func (c *memConn) AcceptStream(ctx context.Context) (io.ReadWriteCloser, error) {
	select {
	case s := <-c.incoming:
		return s, nil
	case <-c.done:
		return nil, io.ErrClosedPipe
	case <-ctx.Done():
		return nil, ctx.Err()
	}
}

func (c *memConn) SendDatagram(data []byte) error {
	select {
	case <-c.done:
		return io.ErrClosedPipe
	default:
	}
	if c.tap != nil {
		data = c.tap(data)
	}
	cp := append([]byte(nil), data...)
	select {
	case c.peer.dgs <- cp:
	default:
	}
	return nil
}

func (c *memConn) ReceiveDatagram(ctx context.Context) ([]byte, error) {
	select {
	case d := <-c.dgs:
		return d, nil
	case <-c.done:
		return nil, io.ErrClosedPipe
	case <-ctx.Done():
		return nil, ctx.Err()
	}
}

// Close ends the connection on both ends, like a QUIC connection close.
func (c *memConn) Close() error {
	for _, e := range []*memConn{c, c.peer} {
		e.once.Do(func() {
			close(e.done)
			e.mu.Lock()
			for _, s := range e.streams {
				s.in.fail(io.ErrClosedPipe)
				s.out.fail(io.ErrClosedPipe)
			}
			e.mu.Unlock()
		})
	}
	return nil
}

// newMemCarrierPair returns two transports joined back to back; the
// client's primary stream is already open on both ends.
func newMemCarrierPair() (client, backend *transport, cc, bc *memConn) {
	cc, bc = newMemConnPair()
	cp, bp := newMemStreamPair()
	cc.track(cp)
	bc.track(bp)
	client = &transport{primary: cp, opener: cc, acceptor: cc, dg: cc, closer: cc, abort: cc.Close}
	backend = &transport{primary: bp, opener: bc, acceptor: bc, dg: bc, closer: bc, abort: bc.Close}
	return client, backend, cc, bc
}

// testIdentity is a crypto.Identity over a fresh file identity.
func testIdentity(t *testing.T, name string) crypto.Identity {
	t.Helper()
	id, err := crypto.NewFileIdentity(t.TempDir() + "/" + name + ".json")
	if err != nil {
		t.Fatal(err)
	}
	return id
}

// testRecords mints the two records a pairing between client and backend
// would have stored, skipping the ceremony.
func testRecords(t *testing.T, client, backend crypto.Identity, relay string) (clientRec, backendRec *crypto.PairingRecord) {
	t.Helper()
	secret := make([]byte, 32)
	if _, err := rand.Read(secret); err != nil {
		t.Fatal(err)
	}
	clientRec = &crypto.PairingRecord{
		Role:              crypto.RoleInitiator,
		LocalStaticPublic: client.PublicKey(),
		PeerStaticPublic:  backend.PublicKey(),
		PeerInstanceID:    backend.InstanceID(),
		PairingSecret:     secret,
		RelayURL:          relay,
	}
	backendRec = &crypto.PairingRecord{
		Role:              crypto.RoleResponder,
		LocalStaticPublic: backend.PublicKey(),
		PeerStaticPublic:  client.PublicKey(),
		PeerInstanceID:    client.InstanceID(),
		PairingSecret:     append([]byte(nil), secret...),
	}
	return clientRec, backendRec
}

// testSessionPair runs the real session handshake over an in-memory
// carrier and returns both Sessions (not started), with the backend's
// datagram and stream policies from the arguments.
type testPairArgs struct {
	datagrams map[string]uint64
	streams   []string // backend allowlist
	route     string
	// backendAborts, when set, counts the times the backend's session
	// closes its carrier with the v2 abort (application error 0x1).
	backendAborts *atomic.Int32
}

func testSessionPair(t *testing.T, a *testPairArgs) (client, backend *Session, cc, bc *memConn) {
	t.Helper()
	if a == nil {
		a = &testPairArgs{}
	}
	cid, bid := testIdentity(t, "client"), testIdentity(t, "backend")
	crec, brec := testRecords(t, cid, bid, "mem://relay")
	ctr, btr, cc, bc := newMemCarrierPair()
	if a.backendAborts != nil {
		prev := btr.abort
		btr.abort = func() error { a.backendAborts.Add(1); return prev() }
	}

	cctx, ccancel := context.WithCancel(context.Background())
	bctx, bcancel := context.WithCancel(context.Background())
	cst := newSessionTransport(cctx, ctr)
	bst := newSessionTransport(bctx, btr)
	cref, bref := cwire.NewGoTransportRef(cst), cwire.NewGoTransportRef(bst)
	cph, bph := cst.adopt(ctr.primary), bst.adopt(btr.primary)

	var bcore *cwire.Session
	var berr error
	done := make(chan struct{})
	go func() {
		defer close(done)
		bcore, berr = cwire.Accept(&cwire.AcceptArgs{
			Ref: bref, Primary: bph, Identity: bid,
			Lookup: func(peer []byte) (*crypto.PairingRecord, bool) {
				return brec, string(peer) == string(brec.PeerStaticPublic)
			},
			Datagrams: datagramList(a.datagrams),
		})
	}()
	ccore, cerr := cwire.Connect(&cwire.ConnectArgs{
		Ref: cref, Primary: cph, Identity: cid, Record: crec, Route: a.route,
		Challenge: testChallenge(t), // no relay: any R (section 5.5)
		Datagrams: datagramList(a.datagrams),
	})
	<-done
	if cerr != nil || berr != nil {
		t.Fatalf("handshake: client %v, backend %v", cerr, berr)
	}
	client = newSession(cctx, ccancel, cst, ccore, false)
	client.primaryHandle = cph
	client.dgConfig = cloneDatagrams(a.datagrams)
	backend = newSession(bctx, bcancel, bst, bcore, true)
	backend.primaryHandle = bph
	backend.dgConfig = cloneDatagrams(a.datagrams)
	backend.applyStreamPolicy(a.streams)
	t.Cleanup(func() {
		_ = client.Close()
		_ = backend.Close()
	})
	return client, backend, cc, bc
}
