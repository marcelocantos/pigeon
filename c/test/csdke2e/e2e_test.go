// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build csdke2e

package csdke2e

import (
	"context"
	"crypto/ecdsa"
	"crypto/elliptic"
	"crypto/rand"
	"crypto/tls"
	"crypto/x509"
	"crypto/x509/pkix"
	"encoding/pem"
	"fmt"
	"math/big"
	"net"
	"sync"
	"testing"
	"time"

	"github.com/marcelocantos/pigeon"
	"github.com/marcelocantos/pigeon/crypto"
)

// 🎯T32.4 live round-trips: the C SDK's pigeon_register /
// pigeon_connect / pigeon_listener_accept driving real QUIC traffic
// against an in-process Go relay (pigeon.NewQUICServer).
//
// Threading model: the C ABI is single-threaded per transport. Each
// test pins backend operations to one goroutine and each client to
// its own goroutine. Under T45 each accepted session rides its own
// QUIC connection, so the backend goroutine drives Accept (which dials
// a fresh listen + runs activation) and the per-session work on the
// same OS thread — any cross-goroutine call on one transport would
// race the ngtcp2 state.

// --- Fixtures (mirror e2e_test.go but tuned for the C SDK) ---

type relayFixture struct {
	host string
	port string
	url  string
	stop func()
}

// startRelay serves the shared test relay certificate, which every C
// dial trusts explicitly (🎯T72.2): verification stays on.
func startRelay(t *testing.T) *relayFixture {
	t.Helper()
	cert, pem := testRelayCert(t)
	trustRelayCert(pem)
	return startRelayWithCert(t, cert)
}

// startRelayWithCert brings up a raw QUIC relay on 127.0.0.1 serving cert.
func startRelayWithCert(t *testing.T, cert tls.Certificate) *relayFixture {
	t.Helper()
	tlsCfg := &tls.Config{Certificates: []tls.Certificate{cert}}

	wtSrv, err := pigeon.NewWebTransportServer("127.0.0.1:0", tlsCfg, pigeon.Auth{})
	if err != nil {
		t.Fatalf("new wt server: %v", err)
	}

	udpAddr, err := net.ResolveUDPAddr("udp", "127.0.0.1:0")
	if err != nil {
		t.Fatalf("resolve: %v", err)
	}
	udpConn, err := net.ListenUDP("udp", udpAddr)
	if err != nil {
		t.Fatalf("listen udp: %v", err)
	}
	port := udpConn.LocalAddr().(*net.UDPAddr).Port
	qSrv := pigeon.NewQUICServer(fmt.Sprintf("127.0.0.1:%d", port), tlsCfg, pigeon.Auth{}, wtSrv.Hub())
	go func() { _ = qSrv.ServeWithTLS(udpConn, tlsCfg) }()

	// Give the QUIC listener a moment to bind before clients dial.
	time.Sleep(200 * time.Millisecond)

	return &relayFixture{
		host: "127.0.0.1",
		port: fmt.Sprintf("%d", port),
		url:  fmt.Sprintf("https://127.0.0.1:%d", port),
		stop: func() {
			_ = qSrv.Close()
			_ = wtSrv.Close()
		},
	}
}

var (
	sharedRelayCertOnce sync.Once
	sharedRelayCert     tls.Certificate
	sharedRelayCertPEM  string
)

// testRelayCert is the package's one self-signed relay certificate
// (localhost, 127.0.0.1, ::1) and its PEM.
func testRelayCert(t *testing.T) (tls.Certificate, string) {
	t.Helper()
	sharedRelayCertOnce.Do(func() {
		c, err := newCert(certSpec{dns: []string{"localhost"}, ips: []net.IP{net.IPv4(127, 0, 0, 1), net.IPv6loopback}})
		if err != nil {
			panic(err)
		}
		sharedRelayCert, sharedRelayCertPEM = c.tls, c.pem
	})
	return sharedRelayCert, sharedRelayCertPEM
}

// clientTLS is the Go clients' config for the shared test relay: its
// certificate as the only root, so verification stays on.
func clientTLS(t *testing.T) *tls.Config {
	t.Helper()
	_, pem := testRelayCert(t)
	pool := x509.NewCertPool()
	pool.AppendCertsFromPEM([]byte(pem))
	return &tls.Config{RootCAs: pool}
}

// certSpec describes a test certificate: its names, and the CA that
// signs it (nil = self-signed). isCA makes it a CA.
type certSpec struct {
	dns    []string
	ips    []net.IP
	isCA   bool
	parent *testCert
}

type testCert struct {
	tls  tls.Certificate
	x509 *x509.Certificate
	key  *ecdsa.PrivateKey
	pem  string
}

func newCert(spec certSpec) (*testCert, error) {
	key, err := ecdsa.GenerateKey(elliptic.P256(), rand.Reader)
	if err != nil {
		return nil, err
	}
	serial, _ := rand.Int(rand.Reader, new(big.Int).Lsh(big.NewInt(1), 128))
	notBefore := time.Now().Add(-time.Hour)
	tmpl := &x509.Certificate{
		SerialNumber: serial,
		Subject:      pkix.Name{CommonName: "pigeon csdke2e test"},
		DNSNames:     spec.dns,
		IPAddresses:  spec.ips,
		NotBefore:    notBefore,
		NotAfter:     notBefore.Add(24 * time.Hour),
		KeyUsage:     x509.KeyUsageDigitalSignature,
		ExtKeyUsage:  []x509.ExtKeyUsage{x509.ExtKeyUsageServerAuth},
	}
	if spec.isCA {
		tmpl.Subject.CommonName = "pigeon csdke2e test CA"
		tmpl.IsCA = true
		tmpl.BasicConstraintsValid = true
		tmpl.KeyUsage = x509.KeyUsageCertSign | x509.KeyUsageDigitalSignature
		tmpl.ExtKeyUsage = nil
	}
	parent, signer := tmpl, key
	chain := [][]byte{}
	if spec.parent != nil {
		parent, signer = spec.parent.x509, spec.parent.key
	}
	der, err := x509.CreateCertificate(rand.Reader, tmpl, parent, &key.PublicKey, signer)
	if err != nil {
		return nil, err
	}
	cert, err := x509.ParseCertificate(der)
	if err != nil {
		return nil, err
	}
	chain = append(chain, der)
	if spec.parent != nil {
		chain = append(chain, spec.parent.x509.Raw)
	}
	return &testCert{
		tls:  tls.Certificate{Certificate: chain, PrivateKey: key},
		x509: cert,
		key:  key,
		pem:  string(pem.EncodeToMemory(&pem.Block{Type: "CERTIFICATE", Bytes: der})),
	}, nil
}

type bond struct {
	backendID   crypto.Identity
	clientID    crypto.Identity
	backendView *PairingRecord
	clientView  *PairingRecord
}

func mintBond(t *testing.T, tmp, relayURL, suffix string) *bond {
	t.Helper()
	bid, err := newBackendIdentity(tmp + "/backend-" + suffix + ".json")
	if err != nil {
		t.Fatalf("backend identity: %v", err)
	}
	cid, err := newIdentity(tmp + "/client-" + suffix + ".json")
	if err != nil {
		t.Fatalf("client identity: %v", err)
	}
	bv, cv, err := mintRecords(bid, cid, relayURL)
	if err != nil {
		t.Fatal(err)
	}
	return &bond{backendID: bid, clientID: cid, backendView: bv, clientView: cv}
}

// pumpAcceptStream blocks until the peer-opened sub-stream identified
// by `name` arrives on the session's own QUIC pipe (T45: each accepted
// client rides its own connection, so the session accepts directly
// from its transport — there is no listener demux to pump).
//
// transport_accept_stream has an internal timeout; in a healthy
// round-trip the sub-stream packets have already arrived by the time
// we call here. The l / deadline args are retained for signature
// compatibility with the call sites.
func pumpAcceptStream(l *listenerHandle, sess *sessionHandle, name string, deadline time.Duration) (*streamHandle, error) {
	_ = l
	_ = deadline
	st, err := sess.acceptStream(name)
	if err != nil {
		return nil, fmt.Errorf("acceptStream(%q): %w", name, err)
	}
	return st, nil
}

// --- Test 1: single client ↔ single backend, named-stream round-trip ---

func TestCSDKSingleClientChat(t *testing.T) {
	relay := startRelay(t)
	defer relay.stop()

	p := mintBond(t, t.TempDir(), relay.url, "1")

	backendDone := make(chan error, 1)
	backendReady := make(chan struct{}, 1)
	backendShutdown := make(chan struct{})

	go runBackendSingle(t, relay, p, backendReady, backendShutdown, backendDone)
	<-backendReady // wait for the backend to be registered before connecting

	conn, err := connectClient(relay.host, relay.port,
		p.backendID.InstanceID(), p.clientID.InstanceID(),
		p.clientView, nil)
	if err != nil {
		t.Fatalf("connectClient: %v", err)
	}

	st, err := conn.Session().openStream("chat")
	if err != nil {
		t.Fatalf("client openStream: %v", err)
	}
	if err := st.Send([]byte("hello backend")); err != nil {
		t.Fatalf("client Send: %v", err)
	}
	got, err := st.Recv()
	if err != nil {
		t.Fatalf("client Recv: %v", err)
	}
	if string(got) != "hello client" {
		t.Fatalf("client got %q want %q", got, "hello client")
	}

	// Close the client BEFORE signalling backend shutdown so the
	// session's primary stream closes cleanly while the bridge is
	// still running, then let the backend tear down.
	conn.Close()
	close(backendShutdown)

	select {
	case err := <-backendDone:
		if err != nil {
			t.Fatalf("backend: %v", err)
		}
	case <-time.After(15 * time.Second):
		t.Fatalf("backend did not finish within 15s")
	}
}

// runBackendSingle pins the backend's listener + session work to this
// goroutine and signals completion via backendDone. The shutdown
// channel lets the test's main goroutine hold the listener open
// until the client side has confirmed all expected I/O — closing
// the listener prematurely tears the QUIC connection down before
// the relay can finish flushing the reply bytes to the client.
func runBackendSingle(t *testing.T, relay *relayFixture, p *bond, ready chan<- struct{}, shutdown <-chan struct{}, done chan<- error) {
	resolver := func(deviceID string) (*PairingRecord, bool) {
		if deviceID != p.clientID.InstanceID() {
			return nil, false
		}
		return p.backendView, true
	}
	l, err := registerBackend(relay.host, relay.port,
		p.backendID.InstanceID(), nil, resolver)
	if err != nil {
		ready <- struct{}{}
		done <- fmt.Errorf("registerBackend: %w", err)
		return
	}
	defer func() {
		<-shutdown
		l.Close()
	}()
	ready <- struct{}{} // backend is registered; client may now connect

	sess, err := l.Accept()
	if err != nil {
		done <- fmt.Errorf("listener Accept: %w", err)
		return
	}
	// Until the client has the reply (runs before the listener's close).
	defer sess.driveUntil(shutdown)
	st, err := pumpAcceptStream(l, sess, "chat", 10*time.Second)
	if err != nil {
		done <- fmt.Errorf("backend pumpAcceptStream: %w", err)
		return
	}
	got, err := st.Recv()
	if err != nil {
		done <- fmt.Errorf("backend Recv: %w", err)
		return
	}
	if string(got) != "hello backend" {
		done <- fmt.Errorf("backend got %q want %q", got, "hello backend")
		return
	}
	if err := st.Send([]byte("hello client")); err != nil {
		done <- fmt.Errorf("backend Send: %w", err)
		return
	}
	done <- nil
}

// --- Test 2: one session, two named streams + two datagram channels ---

func TestCSDKMultiStreamMultiDatagram(t *testing.T) {
	relay := startRelay(t)
	defer relay.stop()

	p := mintBond(t, t.TempDir(), relay.url, "2")
	dgs := map[string]uint64{"ping": 1, "metric": 2}

	backendDone := make(chan error, 1)
	backendReady := make(chan struct{}, 1)
	backendShutdown := make(chan struct{})
	chatReady := make(chan struct{}, 1)

	go runBackendMulti(t, relay, p, dgs, backendReady, backendShutdown, chatReady, backendDone)
	<-backendReady

	conn, err := connectClient(relay.host, relay.port,
		p.backendID.InstanceID(), p.clientID.InstanceID(),
		p.clientView, dgs)
	if err != nil {
		t.Fatalf("connectClient: %v", err)
	}
	sess := conn.Session()

	// --- chat round-trip ---
	chat, err := sess.openStream("chat")
	if err != nil {
		t.Fatalf("openStream(chat): %v", err)
	}
	if err := chat.Send([]byte("hi")); err != nil {
		t.Fatalf("chat Send: %v", err)
	}
	gotChat, err := chat.Recv()
	if err != nil {
		t.Fatalf("chat Recv: %v", err)
	}
	if string(gotChat) != "echo: hi" {
		t.Fatalf("chat got %q want %q", gotChat, "echo: hi")
	}
	chatReady <- struct{}{} // signal backend to open control phase

	// --- control round-trip ---
	ctrl, err := sess.openStream("control")
	if err != nil {
		t.Fatalf("openStream(control): %v", err)
	}
	if err := ctrl.Send([]byte("ping")); err != nil {
		t.Fatalf("control Send: %v", err)
	}
	gotCtrl, err := ctrl.Recv()
	if err != nil {
		t.Fatalf("control Recv: %v", err)
	}
	if string(gotCtrl) != "ack:ping" {
		t.Fatalf("control got %q want %q", gotCtrl, "ack:ping")
	}

	// --- ping datagram round-trip (strictly serialised with metric) ---
	pingDg, err := sess.datagram("ping")
	if err != nil {
		t.Fatalf("get ping: %v", err)
	}
	// Force encrypted receive to overlap the send on this same session.
	// A shared scratch buffer corrupts the ciphertext during the blocking
	// transport receive; the in-process relay fixture must actually reply.
	type pingReply struct {
		data []byte
		err  error
	}
	pingResult := make(chan pingReply, 1)
	go func() { data, e := pingDg.Recv(); pingResult <- pingReply{data, e} }()
	time.Sleep(100 * time.Millisecond)
	if err := pingDg.Send([]byte("p1")); err != nil {
		t.Fatalf("ping Send: %v", err)
	}
	var gotPing []byte
	select {
	case reply := <-pingResult:
		gotPing, err = reply.data, reply.err
	case <-time.After(4 * time.Second):
		t.Fatal("ping recv blocked concurrent encrypted send")
	}
	if err != nil {
		t.Fatalf("ping Recv: %v", err)
	}
	if string(gotPing) != "pong:p1" {
		t.Fatalf("ping got %q want %q", gotPing, "pong:p1")
	}

	// --- metric datagram round-trip ---
	metricDg, err := sess.datagram("metric")
	if err != nil {
		t.Fatalf("get metric: %v", err)
	}
	if err := metricDg.Send([]byte("42")); err != nil {
		t.Fatalf("metric Send: %v", err)
	}
	gotMetric, err := metricDg.Recv()
	if err != nil {
		t.Fatalf("metric Recv: %v", err)
	}
	if string(gotMetric) != "n=42" {
		t.Fatalf("metric got %q want %q", gotMetric, "n=42")
	}

	// All assertions complete — close the client connection
	// cleanly while the bridge is still alive, then release the
	// backend's listener shutdown.
	conn.Close()
	close(backendShutdown)

	select {
	case err := <-backendDone:
		if err != nil {
			t.Fatalf("backend: %v", err)
		}
	case <-time.After(20 * time.Second):
		t.Fatalf("backend did not finish within 20s")
	}
}

func runBackendMulti(t *testing.T, relay *relayFixture, p *bond, dgs map[string]uint64, ready chan<- struct{}, shutdown <-chan struct{}, chatReady <-chan struct{}, done chan<- error) {
	resolver := func(deviceID string) (*PairingRecord, bool) {
		if deviceID != p.clientID.InstanceID() {
			return nil, false
		}
		return p.backendView, true
	}
	l, err := registerBackend(relay.host, relay.port,
		p.backendID.InstanceID(), dgs, resolver)
	if err != nil {
		ready <- struct{}{}
		done <- fmt.Errorf("registerBackend: %w", err)
		return
	}
	defer func() {
		<-shutdown
		l.Close()
	}()
	ready <- struct{}{}

	sess, err := l.Accept()
	if err != nil {
		done <- fmt.Errorf("Accept: %w", err)
		return
	}
	// Until the client has the replies (runs before the listener's close).
	defer sess.driveUntil(shutdown)

	// chat: echo with prefix.
	chat, err := pumpAcceptStream(l, sess, "chat", 10*time.Second)
	if err != nil {
		done <- fmt.Errorf("accept chat: %w", err)
		return
	}
	got, err := chat.Recv()
	if err != nil {
		done <- fmt.Errorf("chat Recv: %w", err)
		return
	}
	if err := chat.Send([]byte("echo: " + string(got))); err != nil {
		done <- fmt.Errorf("chat Send: %w", err)
		return
	}

	<-chatReady // pause so the client can verify chat before control opens

	// control: respond ack:msg.
	ctrl, err := pumpAcceptStream(l, sess, "control", 10*time.Second)
	if err != nil {
		done <- fmt.Errorf("accept control: %w", err)
		return
	}
	got, err = ctrl.Recv()
	if err != nil {
		done <- fmt.Errorf("control Recv: %w", err)
		return
	}
	if err := ctrl.Send([]byte("ack:" + string(got))); err != nil {
		done <- fmt.Errorf("control Send: %w", err)
		return
	}

	// ping datagram round-trip (matched 1-for-1 with client).
	pingDg, err := sess.datagram("ping")
	if err != nil {
		done <- fmt.Errorf("get ping: %w", err)
		return
	}
	pmsg, err := pingDg.Recv()
	if err != nil {
		done <- fmt.Errorf("ping Recv: %w", err)
		return
	}
	if err := pingDg.Send([]byte("pong:" + string(pmsg))); err != nil {
		done <- fmt.Errorf("ping Send: %w", err)
		return
	}

	// metric datagram round-trip.
	metricDg, err := sess.datagram("metric")
	if err != nil {
		done <- fmt.Errorf("get metric: %w", err)
		return
	}
	mmsg, err := metricDg.Recv()
	if err != nil {
		done <- fmt.Errorf("metric Recv: %w", err)
		return
	}
	if err := metricDg.Send([]byte("n=" + string(mmsg))); err != nil {
		done <- fmt.Errorf("metric Send: %w", err)
		return
	}

	done <- nil
}

// --- Test 3: one backend, two concurrent clients, demux by clientTag ---

func TestCSDKTwoConcurrentClients(t *testing.T) {
	relay := startRelay(t)
	defer relay.stop()

	const numClients = 2

	tmp := t.TempDir()
	bid, err := newBackendIdentity(tmp + "/backend.json")
	if err != nil {
		t.Fatalf("backend id: %v", err)
	}
	type clientBond struct {
		id     crypto.Identity
		client *PairingRecord
	}
	clients := make([]clientBond, numClients)
	resolveTable := map[string]*PairingRecord{}

	for i := range numClients {
		ci, err := newIdentity(fmt.Sprintf("%s/client-%d.json", tmp, i))
		if err != nil {
			t.Fatalf("client %d id: %v", i, err)
		}
		bv, cv, err := mintRecords(bid, ci, relay.url)
		if err != nil {
			t.Fatal(err)
		}
		clients[i] = clientBond{id: ci, client: cv}
		resolveTable[ci.InstanceID()] = bv
	}

	backendDone := make(chan error, 1)
	backendReady := make(chan struct{}, 1)
	backendShutdown := make(chan struct{})
	go runBackendTwoClients(t, relay, bid, resolveTable, numClients, backendReady, backendShutdown, backendDone)
	<-backendReady

	// Spin up both clients concurrently. Each opens its own
	// pigeon_connection (separate ngtcp2 transport per goroutine —
	// no per-client race) and round-trips one message on "chat".
	// The backend serves them sequentially in tag-arrival order
	// and tags the reply with the message so we can verify per-
	// client demux didn't cross-talk.
	var wg sync.WaitGroup
	errs := make(chan error, numClients)
	for i := range numClients {
		wg.Add(1)
		go func(i int) {
			defer wg.Done()
			conn, err := connectClient(relay.host, relay.port,
				bid.InstanceID(), clients[i].id.InstanceID(),
				clients[i].client, nil)
			if err != nil {
				errs <- fmt.Errorf("client %d connect: %w", i, err)
				return
			}

			st, err := conn.Session().openStream("chat")
			if err != nil {
				conn.Close()
				errs <- fmt.Errorf("client %d openStream: %w", i, err)
				return
			}
			msg := fmt.Sprintf("c%d", i)
			if err := st.Send([]byte(msg)); err != nil {
				conn.Close()
				errs <- fmt.Errorf("client %d Send: %w", i, err)
				return
			}
			got, err := st.Recv()
			if err != nil {
				conn.Close()
				errs <- fmt.Errorf("client %d Recv: %w", i, err)
				return
			}
			conn.Close()
			want := fmt.Sprintf("ack[%s]", msg)
			if string(got) != want {
				errs <- fmt.Errorf("client %d got %q want %q (cross-talk between clients)", i, got, want)
				return
			}
		}(i)
	}
	wg.Wait()
	close(errs)
	for e := range errs {
		t.Error(e)
	}
	close(backendShutdown)

	select {
	case err := <-backendDone:
		if err != nil {
			t.Fatalf("backend: %v", err)
		}
	case <-time.After(20 * time.Second):
		t.Fatalf("backend did not finish within 20s")
	}
}

// runBackendTwoClients single-threaded backend driver. Holds the
// listener and serves N clients in tag-arrival order. The clients
// connect and send on their own goroutines; the backend's pump
// state-machine accepts each session, drains its "chat" sub-stream
// (which may be already buffered if the client raced ahead), and
// echoes back a tagged reply.
func runBackendTwoClients(t *testing.T, relay *relayFixture, bid crypto.Identity, resolveTable map[string]*PairingRecord, n int, ready chan<- struct{}, shutdown <-chan struct{}, done chan<- error) {
	resolver := func(deviceID string) (*PairingRecord, bool) {
		rec, ok := resolveTable[deviceID]
		return rec, ok
	}
	l, err := registerBackend(relay.host, relay.port,
		bid.InstanceID(), nil, resolver)
	if err != nil {
		ready <- struct{}{}
		done <- fmt.Errorf("registerBackend: %w", err)
		return
	}
	defer func() {
		<-shutdown
		l.Close()
	}()
	ready <- struct{}{}

	for i := 0; i < n; i++ {
		sess, err := l.Accept()
		if err != nil {
			done <- fmt.Errorf("Accept #%d: %w", i, err)
			return
		}
		// Keep this session's reply moving while the next is served.
		go sess.driveUntil(shutdown)
		st, err := pumpAcceptStream(l, sess, "chat", 15*time.Second)
		if err != nil {
			done <- fmt.Errorf("pumpAcceptStream #%d: %w", i, err)
			return
		}
		got, err := st.Recv()
		if err != nil {
			done <- fmt.Errorf("backend Recv #%d: %w", i, err)
			return
		}
		reply := fmt.Appendf(nil, "ack[%s]", got)
		if err := st.Send(reply); err != nil {
			done <- fmt.Errorf("backend Send #%d: %w", i, err)
			return
		}
	}
	done <- nil
}

// A blocked encrypted receive must neither monopolize the ngtcp2 connection
// nor share its ciphertext buffer with a concurrent encrypted send.
func TestCSDKFullDuplexRecvFirst(t *testing.T) {
	for _, distinct := range []bool{false, true} {
		t.Run(fmt.Sprintf("distinct=%t", distinct), func(t *testing.T) {
			relay := startRelay(t)
			defer relay.stop()
			p := mintBond(t, t.TempDir(), relay.url, "duplex")
			ready := make(chan struct{})
			done := make(chan error, 1)
			shutdown := make(chan struct{})
			go func() {
				l, err := registerBackend(relay.host, relay.port, p.backendID.InstanceID(), nil,
					func(id string) (*PairingRecord, bool) { return p.backendView, id == p.clientID.InstanceID() })
				close(ready)
				if err != nil {
					done <- err
					return
				}
				defer l.Close()
				sess, err := l.Accept()
				if err != nil {
					done <- err
					return
				}
				defer sess.Close()
				a, err := sess.acceptStream("a")
				if err != nil {
					done <- err
					return
				}
				if distinct {
					b, e := sess.acceptStream("b")
					if e != nil {
						done <- e
						return
					}
					_, err = b.Recv()
				} else {
					_, err = a.Recv()
				}
				if err == nil {
					err = a.Send([]byte("reply"))
				}
				done <- err
				sess.driveUntil(shutdown) // until the client has the reply
			}()
			<-ready
			conn, err := connectClient(relay.host, relay.port, p.backendID.InstanceID(), p.clientID.InstanceID(), p.clientView, nil)
			if err != nil {
				t.Fatal(err)
			}
			defer conn.Close()
			a, err := conn.Session().openStream("a")
			if err != nil {
				t.Fatal(err)
			}
			var b *streamHandle
			if distinct {
				b, err = conn.Session().openStream("b")
				if err != nil {
					t.Fatal(err)
				}
			} else {
				b = a
			}
			received := make(chan error, 1)
			go func() {
				msg, e := a.Recv()
				if e == nil && string(msg) != "reply" {
					e = fmt.Errorf("reply = %q", msg)
				}
				received <- e
			}()
			time.Sleep(100 * time.Millisecond) // recv enters C before the send
			if err := b.Send([]byte("request")); err != nil {
				t.Fatal(err)
			}
			select {
			case e := <-received:
				if e != nil {
					t.Fatal(e)
				}
			case <-time.After(4 * time.Second):
				t.Fatal("recv blocked concurrent send")
			}
			select {
			case e := <-done:
				if e != nil {
					t.Fatal(e)
				}
			case <-time.After(4 * time.Second):
				t.Fatal("backend blocked")
			}
			close(shutdown)
		})
	}
}

func TestCSDKBlockedRecvResetBounded(t *testing.T) {
	for _, closeWrite := range []bool{false, true} {
		t.Run(fmt.Sprintf("closeWrite=%t", closeWrite), func(t *testing.T) {
			relay := startRelay(t)
			defer relay.stop()
			p := mintBond(t, t.TempDir(), relay.url, "cancel")
			ready := make(chan struct{})
			done := make(chan error, 1)
			go func() {
				l, err := registerBackend(relay.host, relay.port, p.backendID.InstanceID(), nil,
					func(id string) (*PairingRecord, bool) { return p.backendView, id == p.clientID.InstanceID() })
				close(ready)
				if err != nil {
					done <- err
					return
				}
				defer l.Close()
				sess, err := l.Accept()
				if err != nil {
					done <- err
					return
				}
				defer sess.Close()
				st, err := sess.acceptStream("cancel")
				if err != nil {
					done <- err
					return
				}
				done <- st.Send([]byte("ready"))
				time.Sleep(500 * time.Millisecond)
			}()
			<-ready
			conn, err := connectClient(relay.host, relay.port, p.backendID.InstanceID(), p.clientID.InstanceID(), p.clientView, nil)
			if err != nil {
				t.Fatal(err)
			}
			defer conn.Close()
			st, err := conn.Session().openStream("cancel")
			if err != nil {
				t.Fatal(err)
			}
			if _, err = st.Recv(); err != nil {
				t.Fatal(err)
			}
			blocked := make(chan error, 1)
			go func() { _, e := st.Recv(); blocked <- e }()
			time.Sleep(100 * time.Millisecond)
			if closeWrite {
				err = st.CloseWrite()
			} else {
				err = st.Reset()
			}
			if err != nil {
				t.Fatal(err)
			}
			select {
			case e := <-blocked:
				if e == nil {
					t.Fatal("cancelled recv succeeded")
				}
			case <-time.After(time.Second):
				t.Fatal("reset did not wake recv")
			}
			if err := <-done; err != nil {
				t.Fatal(err)
			}
		})
	}
}

// Closing the transport itself must wake an already-blocked vtable receive
// before ngtcp2 and its socket are freed. No session box is freed until the
// receiver has joined; application teardown has the same quiescence contract.
func TestCSDKTransportCloseWakesBlockedRecv(t *testing.T) {
	relay := startRelay(t)
	defer relay.stop()
	p := mintBond(t, t.TempDir(), relay.url, "transport-close")
	ready := make(chan struct{})
	done := make(chan error, 1)
	go func() {
		l, err := registerBackend(relay.host, relay.port, p.backendID.InstanceID(), nil,
			func(id string) (*PairingRecord, bool) { return p.backendView, id == p.clientID.InstanceID() })
		close(ready)
		if err != nil {
			done <- err
			return
		}
		defer l.Close()
		sess, err := l.Accept()
		if err != nil {
			done <- err
			return
		}
		defer sess.Close()
		st, err := sess.acceptStream("close")
		if err != nil {
			done <- err
			return
		}
		if err = st.Send([]byte("ready")); err != nil {
			done <- err
			return
		}
		time.Sleep(500 * time.Millisecond)
		done <- nil
	}()
	<-ready
	conn, err := connectClient(relay.host, relay.port, p.backendID.InstanceID(), p.clientID.InstanceID(), p.clientView, nil)
	if err != nil {
		t.Fatal(err)
	}
	defer conn.Close()
	st, err := conn.Session().openStream("close")
	if err != nil {
		t.Fatal(err)
	}
	if _, err = st.Recv(); err != nil {
		t.Fatal(err)
	}
	blocked := make(chan error, 1)
	go func() { _, e := st.Recv(); blocked <- e }()
	time.Sleep(100 * time.Millisecond)
	closed := make(chan struct{})
	go func() { conn.closeTransportOnly(); close(closed) }()
	select {
	case <-closed:
	case <-time.After(time.Second):
		t.Fatal("transport close blocked on receive")
	}
	select {
	case e := <-blocked:
		if e == nil {
			t.Fatal("closed recv succeeded")
		}
	case <-time.After(time.Second):
		t.Fatal("closed recv did not return")
	}
	if err := <-done; err != nil {
		t.Fatal(err)
	}
}

// 🎯T64: C ngtcp2 CloseWrite is STREAM FIN and Reset is RESET_STREAM,
// distinguished on a Go peer Recv via IsStreamReset. Fail-closed: the
// wrong signal fails the test.

func TestCSDKCloseWriteIsStreamFIN(t *testing.T) {
	relay := startRelay(t)
	defer relay.stop()
	p := mintInteropBond(t, t.TempDir(), relay.url, "c-fin")

	ctx, cancel := context.WithTimeout(context.Background(), 20*time.Second)
	defer cancel()
	tlsCfg := clientTLS(t)

	listener, _, err := pigeon.Register(ctx, &pigeon.RegisterArgs{
		Identity: p.backendID,
		Pairing: func(id string) (*crypto.PairingRecord, error) {
			if id != p.clientID.InstanceID() {
				return nil, fmt.Errorf("unknown client %q", id)
			}
			return p.backendGo, nil
		},
		Relay: relay.url,
		TLS:   tlsCfg,
	})
	if err != nil {
		t.Fatalf("register: %v", err)
	}
	defer listener.Close()

	errCh := make(chan error, 1)
	keepOpen := make(chan struct{})
	defer close(keepOpen)
	go func() {
		sess, err := listener.Accept(ctx)
		if err != nil {
			errCh <- err
			return
		}
		defer func() { <-keepOpen; _ = sess.Close() }()
		st, err := sess.AcceptStream(ctx, "rpc")
		if err != nil {
			errCh <- err
			return
		}
		req, err := st.Recv(ctx)
		if err != nil {
			errCh <- fmt.Errorf("backend recv: %w", err)
			return
		}
		if string(req) != "ping" {
			errCh <- fmt.Errorf("got %q", req)
			return
		}
		if err := st.Send([]byte("pong")); err != nil {
			errCh <- err
			return
		}
		_, err = st.Recv(ctx)
		if err == nil {
			errCh <- fmt.Errorf("Recv succeeded after CloseWrite; want FIN/EOF")
			return
		}
		if pigeon.IsStreamReset(err) {
			errCh <- fmt.Errorf("CloseWrite surfaced as RESET_STREAM: %v", err)
			return
		}
		errCh <- nil
	}()

	conn, err := connectClient(relay.host, relay.port,
		p.backendID.InstanceID(), p.clientID.InstanceID(),
		p.clientCView, nil)
	if err != nil {
		t.Fatalf("connectClient: %v", err)
	}
	defer conn.Close()
	st, err := conn.Session().openStream("rpc")
	if err != nil {
		t.Fatalf("openStream: %v", err)
	}
	if err := st.Send([]byte("ping")); err != nil {
		t.Fatalf("Send: %v", err)
	}
	if err := st.CloseWrite(); err != nil {
		t.Fatalf("CloseWrite: %v", err)
	}
	got, err := st.Recv()
	if err != nil {
		t.Fatalf("Recv reply: %v", err)
	}
	if string(got) != "pong" {
		t.Fatalf("reply %q", got)
	}
	select {
	case err := <-errCh:
		if err != nil {
			t.Fatal(err)
		}
	case <-time.After(8 * time.Second):
		t.Fatal("backend did not observe FIN")
	}
}

func TestCSDKResetIsRESETSTREAM(t *testing.T) {
	relay := startRelay(t)
	defer relay.stop()
	p := mintInteropBond(t, t.TempDir(), relay.url, "c-rst")

	ctx, cancel := context.WithTimeout(context.Background(), 20*time.Second)
	defer cancel()
	tlsCfg := clientTLS(t)

	listener, _, err := pigeon.Register(ctx, &pigeon.RegisterArgs{
		Identity: p.backendID,
		Pairing: func(id string) (*crypto.PairingRecord, error) {
			if id != p.clientID.InstanceID() {
				return nil, fmt.Errorf("unknown client %q", id)
			}
			return p.backendGo, nil
		},
		Relay: relay.url,
		TLS:   tlsCfg,
	})
	if err != nil {
		t.Fatalf("register: %v", err)
	}
	defer listener.Close()

	errCh := make(chan error, 1)
	go func() {
		sess, err := listener.Accept(ctx)
		if err != nil {
			errCh <- err
			return
		}
		defer sess.Close()
		st, err := sess.AcceptStream(ctx, "abort")
		if err != nil {
			errCh <- err
			return
		}
		_, err = st.Recv(ctx)
		if err == nil {
			errCh <- fmt.Errorf("Recv succeeded after Reset")
			return
		}
		if !pigeon.IsStreamReset(err) {
			errCh <- fmt.Errorf("Recv error is not a stream reset: %v", err)
			return
		}
		errCh <- nil
	}()

	conn, err := connectClient(relay.host, relay.port,
		p.backendID.InstanceID(), p.clientID.InstanceID(),
		p.clientCView, nil)
	if err != nil {
		t.Fatalf("connectClient: %v", err)
	}
	defer conn.Close()
	st, err := conn.Session().openStream("abort")
	if err != nil {
		t.Fatalf("openStream: %v", err)
	}
	time.Sleep(100 * time.Millisecond)
	if err := st.Reset(); err != nil {
		t.Fatalf("Reset: %v", err)
	}
	select {
	case err := <-errCh:
		if err != nil {
			t.Fatal(err)
		}
	case <-time.After(8 * time.Second):
		t.Fatal("backend did not observe RESET_STREAM")
	}
}
