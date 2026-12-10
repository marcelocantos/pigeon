// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package main

import (
	"context"
	"crypto/tls"
	"encoding/binary"
	"errors"
	"fmt"
	"io"
	"path/filepath"
	"sync"
	"time"

	"github.com/quic-go/quic-go"

	"github.com/marcelocantos/pigeon"
	"github.com/marcelocantos/pigeon/crypto"
	"github.com/marcelocantos/pigeon/internal/quicdial"
	"github.com/marcelocantos/pigeon/pairing"
)

// The relay position. The relay terminates each peer's QUIC connection
// and sees every frame after the greetings in the clear, exactly what
// pigeon's end-to-end encryption must protect against. The front below
// stands in that position in front of the real relay binary: a client
// dials the front as its relay; the front dials the real relay with the
// client's greeting and forwards everything, recording each frame and
// optionally rewriting one. It can also replay a recording to the real
// relay as a fresh connection.
//
// The front stands before the real relay, so the relay's connect
// admission (docs/protocol-v2.md section 5.5) still applies to what it
// forwards: a replayed or tampered message 1 is refused there, before
// it reaches the backend's listen. A relay that skipped admission would
// hand it to the backend's handshake instead, which fails it as well
// (the in-process relay tests, session_v2_test.go, cover that path).

const pigeonALPN = "pigeon"

// maxFrame is the protocol's frame limit (docs/protocol-v2.md section 4).
const maxFrame = 1 << 20

func readFrame(r io.Reader) ([]byte, error) {
	var hdr [4]byte
	if _, err := io.ReadFull(r, hdr[:]); err != nil {
		return nil, err
	}
	n := binary.BigEndian.Uint32(hdr[:])
	if n > maxFrame {
		return nil, fmt.Errorf("frame of %d bytes", n)
	}
	b := make([]byte, n)
	if _, err := io.ReadFull(r, b); err != nil {
		return nil, err
	}
	return b, nil
}

func writeFrame(w io.Writer, b []byte) error {
	var hdr [4]byte
	binary.BigEndian.PutUint32(hdr[:], uint32(len(b)))
	if _, err := w.Write(hdr[:]); err != nil {
		return err
	}
	_, err := w.Write(b)
	return err
}

// recording is what one client connection carried toward the backend.
type recording struct {
	mu        sync.Mutex
	greeting  []byte
	toBackend [][]byte // primary frames the relay bridged (message 1 first)
	streams   [][]byte // raw bytes of each client-opened stream
	datagrams [][]byte
}

// tamper flips one byte of primary frame 0 in one direction.
type tamper struct {
	toBackend bool
	flipped   bool
}

type front struct {
	ln       *quic.Listener
	upstream string
	pki      *journeyPKI
	url      string

	mu     sync.Mutex
	tamper *tamper
	recs   chan *recording
}

var upstreamQUIC = &quic.Config{EnableDatagrams: true, MaxIdleTimeout: 60 * time.Second, KeepAlivePeriod: 10 * time.Second}

func startFront(upstream string, pki *journeyPKI) (*front, error) {
	cert, err := pki.leaf()
	if err != nil {
		return nil, err
	}
	ln, err := quic.ListenAddr("127.0.0.1:0", &tls.Config{Certificates: []tls.Certificate{cert}, NextProtos: []string{pigeonALPN}}, upstreamQUIC)
	if err != nil {
		return nil, err
	}
	f := &front{ln: ln, upstream: upstream, pki: pki, url: "https://" + ln.Addr().String(), recs: make(chan *recording, 8)}
	go func() {
		for {
			conn, err := ln.Accept(context.Background())
			if err != nil {
				return
			}
			go f.handle(conn)
		}
	}()
	return f, nil
}

func (f *front) close() { _ = f.ln.Close() }

func (f *front) setTamper(t *tamper) {
	f.mu.Lock()
	f.tamper = t
	f.mu.Unlock()
}

func (f *front) flipped(t *tamper) bool {
	f.mu.Lock()
	defer f.mu.Unlock()
	return t.flipped
}

// rewrite applies the tamper, if any, to primary frame n.
func (f *front) rewrite(toBackend bool, n int, frame []byte) []byte {
	f.mu.Lock()
	defer f.mu.Unlock()
	t := f.tamper
	if t == nil || t.toBackend != toBackend || n != 0 || len(frame) == 0 {
		return frame
	}
	out := append([]byte(nil), frame...)
	out[len(out)/2] ^= 0x01
	t.flipped = true
	return out
}

func dialUpstream(ctx context.Context, addr string, pki *journeyPKI) (*quic.Conn, *quic.Stream, error) {
	tlsCfg := pki.clientTLS()
	tlsCfg.NextProtos = []string{pigeonALPN}
	conn, err := quicdial.DialAddr(ctx, addr, tlsCfg, upstreamQUIC, false)
	if err != nil {
		return nil, nil, err
	}
	st, err := conn.OpenStreamSync(ctx)
	if err != nil {
		_ = conn.CloseWithError(0, "")
		return nil, nil, err
	}
	return conn, st, nil
}

func (f *front) handle(client *quic.Conn) {
	ctx, cancel := context.WithTimeout(context.Background(), time.Minute)
	defer cancel()
	defer client.CloseWithError(0, "")
	cs, err := client.AcceptStream(ctx)
	if err != nil {
		return
	}
	greeting, err := readFrame(cs)
	if err != nil {
		return
	}
	up, us, err := dialUpstream(ctx, f.upstream, f.pki)
	if err != nil {
		return
	}
	defer up.CloseWithError(0, "")
	if err := writeFrame(us, greeting); err != nil {
		return
	}
	ack, err := readFrame(us)
	if err != nil {
		return
	}
	// The relay's reply: the admission challenge for a connect.
	if err := writeFrame(cs, ack); err != nil {
		return
	}
	rec := &recording{greeting: greeting}
	f.recs <- rec

	var wg sync.WaitGroup
	wg.Add(2)
	go func() { // client → backend
		defer wg.Done()
		for n := 0; ; n++ {
			frame, err := readFrame(cs)
			if err != nil {
				_ = us.Close()
				return
			}
			rec.mu.Lock()
			rec.toBackend = append(rec.toBackend, frame)
			rec.mu.Unlock()
			if writeFrame(us, f.rewrite(true, n, frame)) != nil {
				return
			}
		}
	}()
	go func() { // backend → client
		defer wg.Done()
		for n := 0; ; n++ {
			frame, err := readFrame(us)
			if err != nil {
				_ = cs.Close()
				return
			}
			if writeFrame(cs, f.rewrite(false, n, frame)) != nil {
				return
			}
		}
	}()
	go func() {
		for {
			s, err := client.AcceptStream(ctx)
			if err != nil {
				return
			}
			d, err := up.OpenStreamSync(ctx)
			if err != nil {
				return
			}
			rec.mu.Lock()
			idx := len(rec.streams)
			rec.streams = append(rec.streams, nil)
			rec.mu.Unlock()
			go copyStream(d, s, func(b []byte) {
				rec.mu.Lock()
				rec.streams[idx] = append(rec.streams[idx], b...)
				rec.mu.Unlock()
			})
			go copyStream(s, d, nil)
		}
	}()
	go func() {
		for {
			s, err := up.AcceptStream(ctx)
			if err != nil {
				return
			}
			d, err := client.OpenStreamSync(ctx)
			if err != nil {
				return
			}
			go copyStream(d, s, nil)
			go copyStream(s, d, nil)
		}
	}()
	go func() {
		for {
			b, err := client.ReceiveDatagram(ctx)
			if err != nil {
				return
			}
			rec.mu.Lock()
			rec.datagrams = append(rec.datagrams, b)
			rec.mu.Unlock()
			_ = up.SendDatagram(b)
		}
	}()
	go func() {
		for {
			b, err := up.ReceiveDatagram(ctx)
			if err != nil {
				return
			}
			_ = client.SendDatagram(b)
		}
	}()

	// Like the relay: close only after both primary directions ended
	// and a peer has gone, or a bound after either connection ended.
	primaries := make(chan struct{})
	go func() {
		wg.Wait()
		close(primaries)
	}()
	select {
	case <-primaries:
		select {
		case <-client.Context().Done():
		case <-up.Context().Done():
		case <-time.After(2 * time.Second):
		}
	case <-client.Context().Done():
		select {
		case <-primaries:
		case <-time.After(2 * time.Second):
		}
	case <-up.Context().Done():
		select {
		case <-primaries:
		case <-time.After(2 * time.Second):
		}
	case <-ctx.Done():
	}
}

// copyStream copies raw bytes from src to dst, FINs dst at src's clean
// end and resets it otherwise; seen, if set, sees every chunk.
func copyStream(dst, src *quic.Stream, seen func([]byte)) {
	buf := make([]byte, 32<<10)
	for {
		n, err := src.Read(buf)
		if n > 0 {
			if seen != nil {
				seen(append([]byte(nil), buf[:n]...))
			}
			if _, werr := dst.Write(buf[:n]); werr != nil {
				src.CancelRead(0)
				return
			}
		}
		if errors.Is(err, io.EOF) {
			_ = dst.Close()
			return
		}
		if err != nil {
			dst.CancelWrite(0)
			return
		}
	}
}

// replay sends a recording to the real relay as a fresh connection,
// byte for byte, and returns how many primary frames came back before
// the connection ended.
func replay(ctx context.Context, upstream string, pki *journeyPKI, rec *recording) (int, error) {
	conn, st, err := dialUpstream(ctx, upstream, pki)
	if err != nil {
		return 0, err
	}
	defer conn.CloseWithError(0, "")
	rec.mu.Lock()
	greeting := rec.greeting
	primary := append([][]byte(nil), rec.toBackend...)
	streams := append([][]byte(nil), rec.streams...)
	datagrams := append([][]byte(nil), rec.datagrams...)
	rec.mu.Unlock()
	if err := writeFrame(st, greeting); err != nil {
		return 0, err
	}
	if _, err := readFrame(st); err != nil {
		return 0, fmt.Errorf("relay admission challenge: %w", err)
	}
	for _, fr := range primary {
		if writeFrame(st, fr) != nil {
			break // the backend aborted
		}
	}
	for _, b := range streams {
		s, err := conn.OpenStreamSync(ctx)
		if err != nil {
			break
		}
		_, _ = s.Write(b)
		_ = s.Close()
	}
	for _, d := range datagrams {
		_ = conn.SendDatagram(d)
	}
	got := 0
	for {
		if _, err := readFrame(st); err != nil {
			return got, nil
		}
		got++
	}
}

// runRelayPosition runs the recorded-session replay and the two
// handshake tampers against the real relay.
func runRelayPosition(ctx context.Context, relay *relayProc, be *backend, runDir string, v *verdicts) {
	fr, err := startFront(relay.quicAdr, relay.pki)
	if err != nil {
		v.failf("relay-position: front: %v", err)
		return
	}
	defer fr.close()
	fmt.Printf("relay position: front %s forwarding to the relay %s\n", fr.url, relay.quicURL)

	// A Go client paired through the real relay for this phase.
	id, rec, err := pairGoClient(ctx, be, runDir)
	if err != nil {
		v.failf("relay-position: pair: %v", err)
		return
	}
	dgs := map[string]uint64{datagramName: datagramID}
	connect := func(ctx context.Context) (*pigeon.Session, error) {
		// The client trusts the front: it holds the relay position
		// (TLS to the relay is not what this phase tests).
		return pigeon.Connect(ctx, &pigeon.ConnectArgs{Record: rec, Identity: id, Relay: fr.url, TLS: relay.pki.clientTLS(), Datagrams: dgs})
	}

	// 1. Record a complete genuine session through the front.
	rec1, err := genuineSession(ctx, fr, be, connect)
	if err != nil {
		v.failf("relay-position: genuine session: %v", err)
		return
	}
	rec1.mu.Lock()
	nPrimary, nStreams, nDgs := len(rec1.toBackend), len(rec1.streams), len(rec1.datagrams)
	rec1.mu.Unlock()
	// Message 1, the confirm record and the close record at least.
	if nPrimary < 3 || nStreams == 0 || nDgs == 0 {
		v.failf("relay-position: recording incomplete: %d primary frames, %d streams, %d datagrams", nPrimary, nStreams, nDgs)
		return
	}
	v.pass("relay-position genuine session recorded: %d primary frames, %d streams, %d datagrams; backend saw a clean close", nPrimary, nStreams, nDgs)

	// 2. Replay it to the real relay as a fresh connection. Its message 1
	// carries the recorded connection's admission challenge, not this
	// one's, so the backend refuses it at admission: nothing comes back
	// and no parked listen is touched (section 5.5).
	rctx, rcancel := context.WithTimeout(ctx, 30*time.Second)
	back, rerr := replay(rctx, relay.quicAdr, relay.pki, rec1)
	rcancel()
	o, err := be.nextOutcome(ctx, 2*time.Second)
	switch {
	case rerr != nil:
		v.failf("relay-position replay: %v", rerr)
	case err == nil && o.sess != nil:
		_ = o.sess.Close()
		v.failf("relay-position replay: the backend ACCEPTED a replayed session")
	case err == nil:
		v.failf("relay-position replay: the replay reached a parked listen (backend Accept error %v); admission must refuse it", o.err)
	case back > 0:
		v.failf("relay-position replay: %d frame(s) came back to the replay; admission must refuse it before any", back)
	default:
		v.pass("relay-position replay refused at admission: no frame back, no parked listen touched")
	}

	// 3. One flipped byte in message 1, then in message 2.
	for _, c := range []struct {
		name      string
		toBackend bool
	}{{"message 1", true}, {"message 2", false}} {
		t := &tamper{toBackend: c.toBackend}
		fr.setTamper(t)
		cctx, ccancel := context.WithTimeout(ctx, 3*pigeon.DefaultHandshakeDeadline)
		sess, cerr := connect(cctx)
		ccancel()
		fr.setTamper(nil)
		// A flipped message 1 fails the backend's admission check, so
		// no listen is handed it; a flipped message 2 fails both
		// handshakes.
		within := 3 * pigeon.DefaultHandshakeDeadline
		if c.toBackend {
			within = 2 * time.Second
		}
		o, oerr := be.nextOutcome(ctx, within)
		switch {
		case !fr.flipped(t):
			v.failf("relay-position tamper %s: no byte was flipped", c.name)
		case cerr == nil:
			_ = sess.Close()
			v.failf("relay-position tamper %s: the client got a session", c.name)
		case c.toBackend && oerr == nil:
			if o.sess != nil {
				_ = o.sess.Close()
			}
			v.failf("relay-position tamper %s: it reached a parked listen (backend Accept: %v); admission must refuse it", c.name, o.err)
		case c.toBackend:
			v.pass("relay-position tamper %s (1 byte): client failed (%v); refused at admission, no parked listen touched", c.name, cerr)
		case oerr != nil:
			v.failf("relay-position tamper %s: %v", c.name, oerr)
		case o.sess != nil:
			_ = o.sess.Close()
			v.failf("relay-position tamper %s: the backend accepted a session", c.name)
		case o.err == nil:
			v.failf("relay-position tamper %s: the backend reported no failure", c.name)
		default:
			v.pass("relay-position tamper %s (1 byte): client failed (%v); backend failed (%v)", c.name, cerr, o.err)
		}
	}
}

// pairGoClient pairs a fresh in-process Go client with the backend
// through the real relay.
func pairGoClient(ctx context.Context, be *backend, runDir string) (crypto.Identity, *crypto.PairingRecord, error) {
	id, err := crypto.NewFileIdentity(filepath.Join(runDir, "relay-position-client.json"))
	if err != nil {
		return nil, nil, err
	}
	cer, err := be.pairer.Accept(ctx)
	if err != nil {
		return nil, nil, err
	}
	defer cer.Close()
	ini, err := pairing.Initiate(ctx, &pairing.InitiateArgs{Rendezvous: cer.Token, Identity: id, TLS: be.tls})
	if err != nil {
		return nil, nil, err
	}
	defer ini.Close()
	a, err := cer.Code(ctx)
	if err != nil {
		return nil, nil, err
	}
	b, err := ini.Code(ctx)
	if err != nil {
		return nil, nil, err
	}
	if a != b {
		return nil, nil, fmt.Errorf("codes differ: %s vs %s", a, b)
	}
	type res struct {
		rec *crypto.PairingRecord
		err error
	}
	backCh := make(chan res, 1)
	go func() {
		r, err := cer.Confirm(ctx)
		backCh <- res{r, err}
	}()
	crec, err := ini.Confirm(ctx)
	if err != nil {
		return nil, nil, err
	}
	br := <-backCh
	if br.err != nil {
		return nil, nil, br.err
	}
	be.addRecord(br.rec)
	return id, crec, nil
}

// genuineSession runs one complete session through the front (a stream
// message each way, a datagram each way, a clean close) and returns its
// recording.
func genuineSession(ctx context.Context, fr *front, be *backend, connect func(context.Context) (*pigeon.Session, error)) (*recording, error) {
	const sdk = "relay-position"
	gctx, cancel := context.WithTimeout(ctx, time.Minute)
	defer cancel()
	sess, err := connect(gctx)
	if err != nil {
		return nil, err
	}
	defer sess.Close()
	var rec *recording
	select {
	case rec = <-fr.recs:
	case <-gctx.Done():
		return nil, errors.New("the front recorded nothing")
	}
	o, err := be.nextOutcome(gctx, 30*time.Second)
	if err != nil {
		return nil, err
	}
	if o.err != nil {
		return nil, fmt.Errorf("backend accept: %w", o.err)
	}
	served := make(chan error, 1)
	go func() { served <- serve(gctx, o.sess, sdk) }()

	st, err := sess.OpenStream(gctx, streamName)
	if err != nil {
		return nil, err
	}
	if err := st.Send([]byte(upMsg(sdk))); err != nil {
		return nil, err
	}
	if reply, err := st.Recv(gctx); err != nil || string(reply) != downMsg(sdk) {
		return nil, fmt.Errorf("stream reply %q, %v", reply, err)
	}
	if _, err := st.Recv(gctx); !errors.Is(err, io.EOF) {
		return nil, fmt.Errorf("stream end: %v", err)
	}
	dg := sess.Datagram(datagramName)
	got := ""
	for i := 0; i < 20 && got == ""; i++ {
		_ = dg.Send([]byte(dgUpMsg(sdk)))
		rctx, rcancel := context.WithTimeout(gctx, 500*time.Millisecond)
		if part, err := dg.Recv(rctx); err == nil {
			got = string(part.Payload)
		}
		rcancel()
	}
	if got != dgDownMsg(sdk) {
		return nil, fmt.Errorf("datagram reply %q", got)
	}
	_ = st.CloseWrite()
	if err := sess.Close(); err != nil {
		return nil, err
	}
	if err := <-served; err != nil {
		return nil, err
	}
	return rec, nil
}
