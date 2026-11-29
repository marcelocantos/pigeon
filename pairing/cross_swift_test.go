// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pairing_test

import (
	"bufio"
	"context"
	"crypto/tls"
	"crypto/x509"
	"encoding/pem"
	"errors"
	"fmt"
	"io"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"strings"
	"sync"
	"testing"
	"time"

	"github.com/marcelocantos/pigeon"
	"github.com/marcelocantos/pigeon/crypto"
	"github.com/marcelocantos/pigeon/pairing"
)

// The Swift relay E2E tests (Tests/PigeonRelayE2ETests) run this test
// binary as their Go peer: with swiftPeerRelayEnv set to a relay URL,
// TestMain runs runGoPeerForSwift instead of the tests.
const (
	swiftPeerRelayEnv   = "PIGEON_GO_PEER_RELAY"
	swiftPeerModeEnv    = "PIGEON_GO_PEER_MODE"     // "pair": stop after pairing
	swiftPeerRelayCAEnv = "PIGEON_GO_PEER_RELAY_CA" // PEM file of the relay's certificate
)

func TestMain(m *testing.M) {
	if relay := os.Getenv(swiftPeerRelayEnv); relay != "" {
		os.Exit(runGoPeerForSwift(relay, os.Getenv(swiftPeerModeEnv), os.Getenv(swiftPeerRelayCAEnv)))
	}
	os.Exit(m.Run())
}

// datagramChannels is the channel list both sides declare.
var datagramChannels = map[string]uint64{"dg": 1}

// TestCrossLanguagePairingGoAcceptorSwiftInitiator pairs a Go responder
// (pairing.Pairer) with the Swift initiator in e2e/pairing-peer-swift
// through an in-process relay, then reconnects: the Swift client reloads
// its identity and record from a FileCredentialStore and dials a Go
// backend (pigeon.Register) with the session handshake. Both sides run
// the handshakes in the C core. Asserts:
//   - both sides derive the same 6-digit code;
//   - each record names the other side by its key-derived instance ID;
//   - the reconnected session carries a stream message each way and a
//     datagram each way.
func TestCrossLanguagePairingGoAcceptorSwiftInitiator(t *testing.T) {
	t.Parallel()
	if runtime.GOOS != "darwin" {
		t.Skip("cross-language Swift test requires the macOS Swift toolchain")
	}
	repoRoot, err := findRepoRoot()
	if err != nil {
		t.Fatalf("find repo root: %v", err)
	}

	// swift build is incremental, so repeated runs are fast once the
	// package is built.
	buildCtx, buildCancel := context.WithTimeout(context.Background(), 300*time.Second)
	defer buildCancel()
	build := exec.CommandContext(buildCtx, "swift", "build", "--product", "pairing-peer-swift")
	build.Dir = repoRoot
	if out, err := build.CombinedOutput(); err != nil {
		t.Fatalf("swift build pairing-peer-swift: %v\n%s", err, out)
	}
	binPath := filepath.Join(repoRoot, ".build", "debug", "pairing-peer-swift")

	relayURL := startTestRelay(t)
	// The Swift client trusts the test relay's certificate (🎯T72.2).
	caFile := filepath.Join(t.TempDir(), "relay-ca.pem")
	caPEM := pem.EncodeToMemory(&pem.Block{Type: "CERTIFICATE", Bytes: selfSignedCert(t).Certificate[0]})
	if err := os.WriteFile(caFile, caPEM, 0o600); err != nil {
		t.Fatal(err)
	}
	goID := newTestIdentity(t, "go-backend")
	ctx, cancel := context.WithTimeout(context.Background(), 60*time.Second)
	defer cancel()
	_, cer := acceptOne(t, ctx, relayURL, goID, 0)
	accCh := make(chan pairResult, 1)
	go func() { accCh <- decide(ctx, cer, true) }()

	cmd := exec.CommandContext(ctx, binPath, "--token="+cer.Token, "--store="+t.TempDir(), "--ca="+caFile)
	stdin, err := cmd.StdinPipe()
	if err != nil {
		t.Fatalf("stdin pipe: %v", err)
	}
	stdout, err := cmd.StdoutPipe()
	if err != nil {
		t.Fatalf("stdout pipe: %v", err)
	}
	var stderr safeBuf
	cmd.Stderr = &stderr
	if err := cmd.Start(); err != nil {
		t.Fatalf("start pairing-peer-swift: %v", err)
	}
	defer func() {
		_ = cmd.Process.Kill()
		_ = cmd.Wait()
	}()
	lines := readLines(stdout)
	expect := func(prefix string) string {
		t.Helper()
		v, err := expectLine(lines, prefix, 30*time.Second)
		if err != nil {
			t.Fatalf("%v\nswift stderr:\n%s", err, stderr.String())
		}
		return v
	}

	swiftID := expect("IDENTITY")
	swiftCode := expect("CODE")
	swiftPeer := expect("PAIRED")
	res := <-accCh
	if res.err != nil {
		t.Fatalf("go responder: %v\nswift stderr:\n%s", res.err, stderr.String())
	}
	if res.code != swiftCode || len(res.code) != 6 {
		t.Fatalf("confirmation codes: go=%q swift=%q", res.code, swiftCode)
	}
	if res.rec.PeerInstanceID != swiftID || res.rec.PeerInstanceID != crypto.InstanceIDFromPublicKey(res.rec.PeerStaticPublic) {
		t.Fatalf("go record peer = %q, want the Swift identity %q", res.rec.PeerInstanceID, swiftID)
	}
	if swiftPeer != goID.InstanceID() {
		t.Fatalf("swift record peer = %q, want the Go identity %q", swiftPeer, goID.InstanceID())
	}

	// Reconnect: the Go backend accepts the Swift client's session.
	listener, err := registerBackend(ctx, relayURL, relayTLS(t), goID, res.rec)
	if err != nil {
		t.Fatalf("pigeon.Register: %v", err)
	}
	defer listener.Close()
	if _, err := io.WriteString(stdin, "READY\n"); err != nil {
		t.Fatalf("signal READY: %v", err)
	}
	sess, err := listener.Accept(ctx)
	if err != nil {
		t.Fatalf("accept swift session: %v\nswift stderr:\n%s", err, stderr.String())
	}
	defer sess.Close()
	if sess.PeerID() != swiftID {
		t.Fatalf("session peer = %q, want %q", sess.PeerID(), swiftID)
	}
	gotStream, gotDgram, err := serveSwiftClient(ctx, sess)
	if err != nil {
		t.Fatalf("serve swift client: %v\nswift stderr:\n%s", err, stderr.String())
	}
	if gotStream != "hello from swift" || gotDgram != "dgram from swift" {
		t.Fatalf("go received stream %q, datagram %q", gotStream, gotDgram)
	}
	if v := expect("STREAM"); v != "hello from go" {
		t.Fatalf("swift received stream %q", v)
	}
	if v := expect("DGRAM"); v != "dgram from go" {
		t.Fatalf("swift received datagram %q", v)
	}
	expect("DONE")
	if err := cmd.Wait(); err != nil {
		t.Fatalf("pairing-peer-swift exit: %v\nstderr:\n%s", err, stderr.String())
	}
}

// registerBackend publishes a Go backend that knows exactly one client,
// the one rec was made with.
func registerBackend(ctx context.Context, relayURL string, tlsCfg *tls.Config, id crypto.Identity, rec *crypto.PairingRecord) (*pigeon.Listener, error) {
	l, _, err := pigeon.Register(ctx, &pigeon.RegisterArgs{
		Relay:    relayURL,
		TLS:      tlsCfg,
		Identity: id,
		Pairing: func(peerInstanceID string) (*crypto.PairingRecord, error) {
			if peerInstanceID != rec.PeerInstanceID {
				return nil, errors.New("unknown client")
			}
			return rec, nil
		},
		Datagrams: datagramChannels,
	})
	return l, err
}

// serveSwiftClient answers the Swift client's exchange: it reads one
// message on the "echo" stream and replies, then replies to the first
// datagram on "dg" (and to any resend while it waits). It returns what
// it received.
func serveSwiftClient(ctx context.Context, sess *pigeon.Session) (stream, dgram string, err error) {
	st, err := sess.AcceptStream(ctx, "echo")
	if err != nil {
		return "", "", fmt.Errorf("accept stream: %w", err)
	}
	msg, err := st.Recv(ctx)
	if err != nil {
		return "", "", fmt.Errorf("stream recv: %w", err)
	}
	if err := st.Send([]byte("hello from go")); err != nil {
		return "", "", fmt.Errorf("stream send: %w", err)
	}
	dg := sess.Datagram("dg")
	dctx, dcancel := context.WithTimeout(ctx, 30*time.Second)
	defer dcancel()
	part, err := dg.Recv(dctx)
	if err != nil {
		return string(msg), "", fmt.Errorf("datagram recv: %w", err)
	}
	if err := dg.Send([]byte("dgram from go")); err != nil {
		return string(msg), "", fmt.Errorf("datagram send: %w", err)
	}
	// Answer resends in case our reply was lost.
	go func() {
		for {
			if _, err := dg.Recv(dctx); err != nil {
				return
			}
			_ = dg.Send([]byte("dgram from go"))
		}
	}()
	return string(msg), string(part.Payload), nil
}

// runGoPeerForSwift is the Go side of the Swift relay E2E tests. It
// pairs as the responder on relay, printing
//
//	TOKEN <token text>
//	CODE <code>
//	PAIRED <peer instance ID>
//
// and, unless mode is "pair", registers a backend for the paired client
// (READY), accepts its session and serves serveSwiftClient's exchange
// (SERVED <stream> <datagram>). The Swift test kills the process when
// it is done; it also exits after a minute.
func runGoPeerForSwift(relay, mode, caFile string) int {
	ctx, cancel := context.WithTimeout(context.Background(), 60*time.Second)
	defer cancel()
	fail := func(format string, args ...any) int {
		fmt.Fprintf(os.Stderr, "ERROR "+format+"\n", args...)
		return 1
	}
	dir, err := os.MkdirTemp("", "pigeon-go-peer")
	if err != nil {
		return fail("temp dir: %v", err)
	}
	defer os.RemoveAll(dir)
	id, err := crypto.NewFileIdentity(filepath.Join(dir, "identity.json"))
	if err != nil {
		return fail("identity: %v", err)
	}
	// The relay's certificate is the only root (🎯T72.2); with no CA file
	// the system roots apply.
	var tlsCfg *tls.Config
	if caFile != "" {
		caPEM, err := os.ReadFile(caFile)
		if err != nil {
			return fail("relay CA: %v", err)
		}
		roots := x509.NewCertPool()
		if !roots.AppendCertsFromPEM(caPEM) {
			return fail("relay CA %s holds no certificate", caFile)
		}
		tlsCfg = &tls.Config{RootCAs: roots}
	}
	pairer, err := pairing.Register(ctx, &pairing.Args{Relay: relay, Identity: id, TLS: tlsCfg})
	if err != nil {
		return fail("pairing.Register: %v", err)
	}
	defer pairer.Close()
	cer, err := pairer.Accept(ctx)
	if err != nil {
		return fail("pairer.Accept: %v", err)
	}
	defer cer.Close()
	fmt.Printf("TOKEN %s\n", cer.Token)
	code, err := cer.Code(ctx)
	if err != nil {
		return fail("code: %v", err)
	}
	fmt.Printf("CODE %s\n", code)
	rec, err := cer.Confirm(ctx)
	if err != nil {
		return fail("confirm: %v", err)
	}
	fmt.Printf("PAIRED %s\n", rec.PeerInstanceID)
	if mode == "pair" {
		return 0
	}

	listener, err := registerBackend(ctx, relay, tlsCfg, id, rec)
	if err != nil {
		return fail("pigeon.Register: %v", err)
	}
	defer listener.Close()
	fmt.Println("READY")
	sess, err := listener.Accept(ctx)
	if err != nil {
		return fail("accept: %v", err)
	}
	defer sess.Close()
	stream, dgram, err := serveSwiftClient(ctx, sess)
	if err != nil {
		return fail("serve: %v", err)
	}
	fmt.Printf("SERVED %s|%s\n", stream, dgram)
	<-ctx.Done()
	return 0
}

// readLines delivers r's lines on a channel, closed at EOF.
func readLines(r io.Reader) <-chan string {
	ch := make(chan string, 16)
	go func() {
		defer close(ch)
		sc := bufio.NewScanner(r)
		for sc.Scan() {
			ch <- sc.Text()
		}
	}()
	return ch
}

// expectLine skips lines until one starting with prefix + " " (or equal
// to prefix) and returns the rest.
func expectLine(lines <-chan string, prefix string, timeout time.Duration) (string, error) {
	deadline := time.After(timeout)
	for {
		select {
		case line, ok := <-lines:
			if !ok {
				return "", fmt.Errorf("output ended before %s", prefix)
			}
			if line == prefix {
				return "", nil
			}
			if rest, found := strings.CutPrefix(line, prefix+" "); found {
				return rest, nil
			}
		case <-deadline:
			return "", fmt.Errorf("no %s line within %v", prefix, timeout)
		}
	}
}

// safeBuf is a mutex-guarded buffer for a child's stderr, which os/exec
// writes from its own goroutine.
type safeBuf struct {
	mu  sync.Mutex
	buf strings.Builder
}

func (b *safeBuf) Write(p []byte) (int, error) {
	b.mu.Lock()
	defer b.mu.Unlock()
	return b.buf.Write(p)
}

func (b *safeBuf) String() string {
	b.mu.Lock()
	defer b.mu.Unlock()
	return b.buf.String()
}

// findRepoRoot walks up from this source file to the directory holding
// go.mod.
func findRepoRoot() (string, error) {
	_, here, _, ok := runtime.Caller(0)
	if !ok {
		return "", errors.New("runtime.Caller failed")
	}
	dir := filepath.Dir(here)
	for {
		if _, err := os.Stat(filepath.Join(dir, "go.mod")); err == nil {
			return dir, nil
		}
		parent := filepath.Dir(dir)
		if parent == dir {
			return "", fmt.Errorf("no go.mod above %s", filepath.Dir(here))
		}
		dir = parent
	}
}
