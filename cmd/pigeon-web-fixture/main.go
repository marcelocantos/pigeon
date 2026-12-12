// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// pigeon-web-fixture is the Go peer of the web SDK's node test
// (web/src/interop.test.ts, 🎯T73.9). It runs, in one process:
//
//   - a pigeon relay (WebTransport and raw QUIC, sharing one hub) on
//     127.0.0.1;
//   - a v2 pairing responder (package pairing) and, once paired, a v2
//     backend (pigeon.Register), both using the real Go APIs;
//   - a TCP bridge that stands in for the browser's WebTransport: node
//     has no WebTransport, so the TypeScript client speaks a small
//     framed multiplex over TCP, and the bridge carries each of its
//     streams and datagrams on a real WebTransport session to the relay.
//
// The bridge only moves bytes; it never sees a key. Everything the
// TypeScript side sends crosses the relay exactly as a browser's would.
//
// With -bridge-to <WebTransport relay URL> it runs only the bridge,
// toward that relay, and prints BRIDGE=<addr>: the journey
// (cmd/pigeon-journey) uses it to put its node client on the real relay
// binary.
//
// Protocol on stdout (one line each): BRIDGE=<addr>, BACKEND=<instance
// id>, TOKEN=<token text>, CODE=<code>, READY, SESSION <n> OK, then PASS
// or FAIL <reason>. On stdin the test sends CODE=<its code> (the
// fixture accepts the pairing only if it matches) and finally DONE.
//
// Bridge multiplex, TCP in both directions: type u8 || stream id u32 BE
// || length u32 BE || payload. Types: 1 open, 2 data, 3 fin, 4 reset,
// 5 datagram, 6 close (id = application error code). The TypeScript
// side numbers the streams it opens 1, 3, 5, ...; the bridge numbers
// streams the relay side opened 2, 4, 6, ...
package main

import (
	"bufio"
	"context"
	"crypto/ecdsa"
	"crypto/elliptic"
	"crypto/rand"
	"crypto/tls"
	"crypto/x509"
	"encoding/binary"
	"errors"
	"flag"
	"fmt"
	"io"
	"log"
	"math/big"
	"net"
	"net/http"
	"os"
	"path/filepath"
	"sync"
	"time"

	"github.com/quic-go/quic-go"
	"github.com/quic-go/webtransport-go"

	"github.com/marcelocantos/pigeon"
	"github.com/marcelocantos/pigeon/crypto"
	"github.com/marcelocantos/pigeon/internal/proctree"
	"github.com/marcelocantos/pigeon/internal/quicdial"
	"github.com/marcelocantos/pigeon/pairing"
)

// The test's datagram channel and route; web/src/interop.test.ts uses
// the same values.
const (
	datagramChannel   = "dg"
	datagramChannelID = 7
	sessionRoute      = "web-test"
)

func main() {
	timeout := flag.Duration("timeout", 90*time.Second, "hard deadline for the whole run")
	bridgeTo := flag.String("bridge-to", "", "run only the bridge, toward this WebTransport relay URL")
	relayCA := flag.String("relay-ca", "", "with -bridge-to: PEM file of the relay's CA; empty = the system roots")
	flag.Parse()
	// 🎯T100: the fixture ends when the harness that started it is gone.
	proctree.EndWithHarness()
	ctx, cancel := context.WithTimeout(context.Background(), *timeout)
	defer cancel()
	if *bridgeTo != "" {
		ln, err := net.Listen("tcp4", "127.0.0.1:0")
		if err != nil {
			log.Fatal(err)
		}
		fmt.Printf("BRIDGE=%s\n", ln.Addr())
		go func() {
			<-ctx.Done()
			_ = ln.Close()
		}()
		// The bridge stands in for a browser, which verifies the
		// relay's certificate (🎯T72.2); so does the bridge.
		var tlsCfg *tls.Config
		if *relayCA != "" {
			pem, err := os.ReadFile(*relayCA)
			if err != nil {
				log.Fatal(err)
			}
			roots := x509.NewCertPool()
			if !roots.AppendCertsFromPEM(pem) {
				log.Fatalf("%s holds no PEM certificate", *relayCA)
			}
			tlsCfg = &tls.Config{RootCAs: roots}
		}
		serveBridge(ctx, ln, *bridgeTo, tlsCfg)
		return
	}
	if err := run(ctx); err != nil {
		fmt.Printf("FAIL %v\n", err)
		os.Exit(1)
	}
	fmt.Println("PASS")
}

func run(ctx context.Context) error {
	wtURL, quicURL, relayTLS, stopRelay, err := startRelay()
	if err != nil {
		return fmt.Errorf("relay: %w", err)
	}
	defer stopRelay()

	ln, err := net.Listen("tcp4", "127.0.0.1:0")
	if err != nil {
		return err
	}
	defer ln.Close()
	go serveBridge(ctx, ln, wtURL, relayTLS)
	fmt.Printf("BRIDGE=%s\n", ln.Addr())

	dir, err := os.MkdirTemp("", "pigeon-web-fixture-*")
	if err != nil {
		return err
	}
	defer os.RemoveAll(dir)
	identity, err := crypto.NewFileIdentity(filepath.Join(dir, "identity.json"))
	if err != nil {
		return err
	}
	fmt.Printf("BACKEND=%s\n", identity.InstanceID())

	stdin := bufio.NewScanner(os.Stdin)
	record, err := pairOnce(ctx, quicURL, relayTLS, identity, stdin)
	if err != nil {
		return err
	}

	listener, id, err := pigeon.Register(ctx, &pigeon.RegisterArgs{
		Identity: identity,
		Relay:    quicURL,
		TLS:      relayTLS,
		Pairing: func(peer string) (*crypto.PairingRecord, error) {
			if peer != record.PeerInstanceID {
				return nil, fmt.Errorf("unpaired peer %q", peer)
			}
			return record, nil
		},
		Datagrams: map[string]uint64{datagramChannel: datagramChannelID},
		Streams:   []string{"chat", "rpc"},
	})
	if err != nil {
		return fmt.Errorf("backend register: %w", err)
	}
	defer listener.Close()
	if id != identity.InstanceID() {
		return fmt.Errorf("backend instance ID %s, want %s", id, identity.InstanceID())
	}
	fmt.Println("READY")

	failures := make(chan error, 8)
	var mu sync.Mutex
	var sessions []*pigeon.Session
	go func() {
		for n := 1; ; n++ {
			sess, err := listener.Accept(ctx)
			if err != nil {
				if ctx.Err() == nil {
					failures <- fmt.Errorf("backend accept: %w", err)
				}
				return
			}
			mu.Lock()
			sessions = append(sessions, sess)
			mu.Unlock()
			go func(n int) {
				if err := serveSession(ctx, n, sess, record); err != nil {
					failures <- fmt.Errorf("session %d: %w", n, err)
					return
				}
				fmt.Printf("SESSION %d OK\n", n)
			}(n)
		}
	}()

	done := make(chan error, 1)
	go func() {
		if stdin.Scan() && stdin.Text() == "DONE" {
			done <- nil
			return
		}
		done <- errors.New("stdin ended before DONE")
	}()
	select {
	case err = <-failures:
	case err = <-done:
	case <-ctx.Done():
		err = ctx.Err()
	}
	mu.Lock()
	for _, s := range sessions {
		_ = s.Close()
	}
	mu.Unlock()
	if err == nil {
		select {
		case err = <-failures:
		default:
		}
	}
	return err
}

// pairOnce runs one pairing as the responder. It accepts only if the
// code the test reports on stdin matches its own.
func pairOnce(ctx context.Context, relay string, relayTLS *tls.Config, identity crypto.Identity, stdin *bufio.Scanner) (*crypto.PairingRecord, error) {
	pairer, err := pairing.Register(ctx, &pairing.Args{Relay: relay, Identity: identity, TLS: relayTLS})
	if err != nil {
		return nil, err
	}
	defer pairer.Close()
	cer, err := pairer.Accept(ctx)
	if err != nil {
		return nil, fmt.Errorf("pair accept: %w", err)
	}
	defer cer.Close()
	fmt.Printf("TOKEN=%s\n", cer.Token)
	code, err := cer.Code(ctx)
	if err != nil {
		return nil, fmt.Errorf("pair code: %w", err)
	}
	fmt.Printf("CODE=%s\n", code)
	if !stdin.Scan() {
		return nil, errors.New("stdin ended before the test's code")
	}
	if got := stdin.Text(); got != "CODE="+code {
		_ = cer.Reject(ctx)
		return nil, fmt.Errorf("the web client showed %q, the backend %q", got, code)
	}
	record, err := cer.Confirm(ctx)
	if err != nil {
		return nil, fmt.Errorf("pair confirm: %w", err)
	}
	return record, nil
}

// serveSession: echo every "chat" message until the client's close
// record, close "chat", then open "notify" with one message and close
// it. Datagram "dg-ping" is answered with "dg-pong".
func serveSession(ctx context.Context, n int, sess *pigeon.Session, record *crypto.PairingRecord) error {
	if sess.PeerID() != record.PeerInstanceID {
		return fmt.Errorf("peer %s, want %s", sess.PeerID(), record.PeerInstanceID)
	}
	if sess.Route() != sessionRoute {
		return fmt.Errorf("route %q, want %q", sess.Route(), sessionRoute)
	}
	dg := sess.Datagram(datagramChannel)
	go func() {
		for {
			part, err := dg.Recv(ctx)
			if err != nil {
				return
			}
			if string(part.Payload) == "dg-ping" {
				_ = dg.Send([]byte("dg-pong"))
			}
		}
	}()

	go serveRPC(ctx, sess)

	chat, err := sess.AcceptStream(ctx, "chat")
	if err != nil {
		return fmt.Errorf("accept chat: %w", err)
	}
	for {
		msg, err := chat.Recv(ctx)
		if errors.Is(err, io.EOF) {
			break
		}
		if err != nil {
			return fmt.Errorf("chat recv: %w", err)
		}
		if err := chat.Send(append([]byte("echo: "), msg...)); err != nil {
			return fmt.Errorf("chat send: %w", err)
		}
	}
	if err := chat.CloseWrite(); err != nil {
		return fmt.Errorf("chat close: %w", err)
	}
	notify, err := sess.OpenStream(ctx, "notify")
	if err != nil {
		return fmt.Errorf("open notify: %w", err)
	}
	if err := notify.Send([]byte(fmt.Sprintf("bye %d", n))); err != nil {
		return fmt.Errorf("notify send: %w", err)
	}
	return notify.CloseWrite()
}

// serveRPC answers each "rpc" stream with one reply and closes the stream,
// never reading the client's end: the shape of a request/response
// responder (🎯T97.12). A session runs far more of them than a QUIC peer
// allows open at once, so the stream must release its slot on close.
func serveRPC(ctx context.Context, sess *pigeon.Session) {
	for {
		st, err := sess.AcceptStream(ctx, "rpc")
		if err != nil {
			return
		}
		req, err := st.Recv(ctx)
		if err == nil && string(req) == "tick" {
			// The client wants a stream from this side: open "tick", send one
			// message and finish it, never reading the client's end. The
			// client's reading it to the end is not required.
			var tick *pigeon.Stream
			if tick, err = sess.OpenStream(ctx, "tick"); err == nil {
				if err = tick.Send([]byte("tick")); err == nil {
					err = tick.Close()
				}
			}
		}
		if err == nil {
			err = st.Send(append([]byte("rpc: "), req...))
		}
		if cerr := st.Close(); err != nil || cerr != nil {
			return
		}
	}
}

// --- Relay ---------------------------------------------------------------

// startRelay runs an in-process relay with a fresh self-signed
// certificate; clientTLS trusts that certificate and nothing else.
func startRelay() (wtURL, quicURL string, clientTLS *tls.Config, stop func(), err error) {
	cert, err := selfSignedCert()
	if err != nil {
		return "", "", nil, nil, err
	}
	leaf, err := x509.ParseCertificate(cert.Certificate[0])
	if err != nil {
		return "", "", nil, nil, err
	}
	roots := x509.NewCertPool()
	roots.AddCert(leaf)
	clientTLS = &tls.Config{RootCAs: roots}
	tlsCfg := &tls.Config{Certificates: []tls.Certificate{cert}}
	wtConn, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1)})
	if err != nil {
		return "", "", nil, nil, err
	}
	qConn, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1)})
	if err != nil {
		wtConn.Close()
		return "", "", nil, nil, err
	}
	wtSrv, err := pigeon.NewWebTransportServer(wtConn.LocalAddr().String(), tlsCfg, pigeon.Auth{})
	if err != nil {
		wtConn.Close()
		qConn.Close()
		return "", "", nil, nil, err
	}
	qSrv := pigeon.NewQUICServer(qConn.LocalAddr().String(), tlsCfg, pigeon.Auth{}, wtSrv.Hub())
	go func() { _ = wtSrv.Serve(wtConn) }()
	go func() { _ = qSrv.ServeWithTLS(qConn, tlsCfg) }()
	stop = func() {
		_ = qSrv.Close()
		_ = wtSrv.Close()
	}
	return "https://" + wtConn.LocalAddr().String(), "https://" + qConn.LocalAddr().String(), clientTLS, stop, nil
}

func selfSignedCert() (tls.Certificate, error) {
	key, err := ecdsa.GenerateKey(elliptic.P256(), rand.Reader)
	if err != nil {
		return tls.Certificate{}, err
	}
	serial, err := rand.Int(rand.Reader, new(big.Int).Lsh(big.NewInt(1), 128))
	if err != nil {
		return tls.Certificate{}, err
	}
	tmpl := &x509.Certificate{
		SerialNumber: serial,
		DNSNames:     []string{"localhost"},
		IPAddresses:  []net.IP{net.IPv4(127, 0, 0, 1)},
		NotBefore:    time.Now().Add(-time.Hour),
		NotAfter:     time.Now().Add(24 * time.Hour),
		KeyUsage:     x509.KeyUsageDigitalSignature,
		ExtKeyUsage:  []x509.ExtKeyUsage{x509.ExtKeyUsageServerAuth},
	}
	der, err := x509.CreateCertificate(rand.Reader, tmpl, tmpl, &key.PublicKey, key)
	if err != nil {
		return tls.Certificate{}, err
	}
	return tls.Certificate{Certificate: [][]byte{der}, PrivateKey: key}, nil
}

// --- Bridge ----------------------------------------------------------------

const (
	muxOpen     = 1
	muxData     = 2
	muxFin      = 3
	muxReset    = 4
	muxDatagram = 5
	muxClose    = 6
	muxStop     = 7
	muxStopped  = 8

	muxHeaderLen = 9
	// Larger than any v2 frame (1 MiB + prefix) or QUIC datagram.
	muxMaxPayload = 2 << 20
	// The stream reset code the bridge uses; pigeon gives resets no meaning.
	resetCode = 1
)

func serveBridge(ctx context.Context, ln net.Listener, wtURL string, relayTLS *tls.Config) {
	for {
		c, err := ln.Accept()
		if err != nil {
			return
		}
		go func() {
			if err := bridgeConn(ctx, c, wtURL, relayTLS); err != nil && ctx.Err() == nil {
				log.Printf("bridge: %v", err)
			}
		}()
	}
}

type bridge struct {
	tcp  net.Conn
	sess *webtransport.Session

	wmu sync.Mutex // serialises TCP writes

	mu      sync.Mutex
	streams map[uint32]*webtransport.Stream
	nextID  uint32 // even: streams the relay side opened
}

func bridgeConn(ctx context.Context, tcp net.Conn, wtURL string, relayTLS *tls.Config) error {
	defer tcp.Close()
	if relayTLS == nil {
		relayTLS = &tls.Config{}
	}
	d := webtransport.Transport{
		TLSClientConfig: relayTLS.Clone(),
		DialAddr: func(ctx context.Context, addr string, tlsConf *tls.Config, conf *quic.Config) (*quic.Conn, error) {
			return quicdial.DialAddr(ctx, addr, tlsConf, conf, true) // loopback bind: see package quicdial
		},
	}
	_, sess, err := d.Dial(ctx, wtURL+"/pigeon", http.Header{})
	if err != nil {
		return fmt.Errorf("dial relay: %w", err)
	}
	b := &bridge{tcp: tcp, sess: sess, streams: make(map[uint32]*webtransport.Stream), nextID: 2}
	go b.acceptLoop(ctx)
	go b.datagramLoop(ctx)
	go func() {
		<-sess.Context().Done()
		code := uint32(0)
		var se *webtransport.SessionError
		if errors.As(context.Cause(sess.Context()), &se) {
			code = uint32(se.ErrorCode)
		}
		_ = b.send(muxClose, code, nil)
		_ = tcp.Close()
	}()
	err = b.tcpLoop()
	_ = sess.CloseWithError(0, "")
	return err
}

func (b *bridge) send(kind byte, id uint32, payload []byte) error {
	var hdr [muxHeaderLen]byte
	hdr[0] = kind
	binary.BigEndian.PutUint32(hdr[1:5], id)
	binary.BigEndian.PutUint32(hdr[5:9], uint32(len(payload)))
	b.wmu.Lock()
	defer b.wmu.Unlock()
	if _, err := b.tcp.Write(hdr[:]); err != nil {
		return err
	}
	_, err := b.tcp.Write(payload)
	return err
}

func (b *bridge) stream(id uint32) *webtransport.Stream {
	b.mu.Lock()
	defer b.mu.Unlock()
	return b.streams[id]
}

func (b *bridge) tcpLoop() error {
	r := bufio.NewReader(b.tcp)
	var hdr [muxHeaderLen]byte
	for {
		if _, err := io.ReadFull(r, hdr[:]); err != nil {
			if errors.Is(err, io.EOF) {
				return nil
			}
			return err
		}
		kind, id, n := hdr[0], binary.BigEndian.Uint32(hdr[1:5]), binary.BigEndian.Uint32(hdr[5:9])
		if n > muxMaxPayload {
			return fmt.Errorf("mux payload %d too large", n)
		}
		payload := make([]byte, n)
		if _, err := io.ReadFull(r, payload); err != nil {
			return err
		}
		switch kind {
		case muxOpen:
			s, err := b.sess.OpenStream()
			if err != nil {
				return fmt.Errorf("open stream: %w", err)
			}
			b.mu.Lock()
			b.streams[id] = s
			b.mu.Unlock()
			go b.readLoop(id, s)
		case muxData:
			if s := b.stream(id); s != nil {
				if _, err := s.Write(payload); err != nil {
					// The peer stopped reading this stream (STOP_SENDING): the
					// client's writes fail, its reads go on. A reset here would
					// discard a reply still on its way to the client.
					// (webtransport-go has the application release the stream's place
					// explicitly: end the write side here, as a browser would.)
					s.CancelWrite(resetCode)
					_ = b.send(muxStopped, id, nil)
				}
			}
		case muxFin:
			if s := b.stream(id); s != nil {
				_ = s.Close()
			}
		case muxStop:
			// The client stopped reading: STOP_SENDING, write side untouched.
			if s := b.stream(id); s != nil {
				s.CancelRead(resetCode)
			}
		case muxReset:
			if s := b.stream(id); s != nil {
				s.CancelWrite(resetCode)
				s.CancelRead(resetCode)
			}
		case muxDatagram:
			_ = b.sess.SendDatagram(payload)
		case muxClose:
			// A graceful close (code 0) follows the client's close record:
			// let the relay end the session first, or a moment pass, so
			// the record is not discarded with the session (section 13).
			if id == 0 {
				select {
				case <-b.sess.Context().Done():
				case <-time.After(time.Second):
				}
			}
			return b.sess.CloseWithError(webtransport.SessionErrorCode(id), "")
		default:
			return fmt.Errorf("unknown mux type %d", kind)
		}
	}
}

func (b *bridge) readLoop(id uint32, s *webtransport.Stream) {
	buf := make([]byte, 32<<10)
	for {
		n, err := s.Read(buf)
		if n > 0 {
			if b.send(muxData, id, buf[:n]) != nil {
				return
			}
		}
		if errors.Is(err, io.EOF) {
			_ = b.send(muxFin, id, nil)
			return
		}
		if err != nil {
			_ = b.send(muxReset, id, nil)
			return
		}
	}
}

func (b *bridge) acceptLoop(ctx context.Context) {
	for {
		s, err := b.sess.AcceptStream(ctx)
		if err != nil {
			return
		}
		b.mu.Lock()
		id := b.nextID
		b.nextID += 2
		b.streams[id] = s
		b.mu.Unlock()
		if b.send(muxOpen, id, nil) != nil {
			return
		}
		go b.readLoop(id, s)
	}
}

func (b *bridge) datagramLoop(ctx context.Context) {
	for {
		d, err := b.sess.ReceiveDatagram(ctx)
		if err != nil {
			return
		}
		if b.send(muxDatagram, 0, d) != nil {
			return
		}
	}
}
