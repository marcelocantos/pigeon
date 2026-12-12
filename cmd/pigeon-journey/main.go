// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// pigeon-journey is the owner-visible journey of protocol v2 (🎯T73.13).
//
// Property: a device on any SDK pairs with a Go backend through a real
// relay, comes back later with only what it stored, talks to the
// backend both ways on a stream and a datagram, and ends the session
// cleanly; and a relay that records, replays or rewrites that traffic
// gets nothing accepted.
//
// One run:
//
//  1. Starts the relay binary (cmd/pigeon) on throwaway loopback ports.
//  2. Registers a Go backend (pigeon.Register) and a Go pairing
//     responder (pairing.Register) with one static key.
//  3. For each SDK in turn (Go, C, Swift, Kotlin on the JVM, TypeScript
//     on node + WebAssembly) runs that SDK's journey client as its own
//     process. The client pairs with a fresh token (the backend accepts
//     only if both sides show the same code), stores its identity and
//     record, drops everything, waits for "ready", reloads them,
//     reconnects with the session handshake, sends a stream message and
//     reads the reply, sends a datagram and reads the reply, closes its
//     stream and the session. The backend checks every message, the
//     clean end of the stream, and that the session ended with the
//     client's verified close record (pigeon.ErrPeerClosed).
//  4. At the relay position (a front relay that terminates the client's
//     QUIC connection and forwards every frame to the real relay):
//     records a complete genuine session and replays it as a fresh
//     connection, which the backend must never accept; then flips one
//     byte of handshake message 1, and separately of message 2, which
//     must fail on both sides.
//
// Each client contract (all SDKs): PIGEON_JOURNEY_DIR names a directory
// holding "token". The client writes "code" once the pairing code
// exists, then waits for "ready", and at the end writes "result", one
// line:
//
//	JOURNEY-RESULT sdk=<sdk> code=<code> peer=<backend instance ID> stream=ok datagram=ok close=ok
//
// and exits 0. The journey fails if any SDK is missing, skipped or
// fails; there is no partial pass.
//
// Node has no WebTransport: the TypeScript client's carrier is the web
// fixture's TCP bridge (cmd/pigeon-web-fixture -bridge-to), which
// carries each stream and datagram on a real WebTransport session to
// the relay. The journey says so in its output.
package main

import (
	"bufio"
	"context"
	"crypto/tls"
	"errors"
	"flag"
	"fmt"
	"io"
	"log/slog"
	"os"
	"os/exec"
	"path/filepath"
	"regexp"
	"strings"
	"sync"
	"time"

	"github.com/marcelocantos/pigeon"
	"github.com/marcelocantos/pigeon/crypto"
	"github.com/marcelocantos/pigeon/internal/proctree"
	"github.com/marcelocantos/pigeon/internal/quicdial"
	"github.com/marcelocantos/pigeon/pairing"
)

// The journey's shared contract with every client.
const (
	streamName   = "echo"
	datagramName = "dg"
	datagramID   = 1
)

func upMsg(sdk string) string     { return "up from " + sdk }
func downMsg(sdk string) string   { return "down to " + sdk }
func dgUpMsg(sdk string) string   { return "dg up from " + sdk }
func dgDownMsg(sdk string) string { return "dg down to " + sdk }

// allSDKs is the journey's coverage: every SDK must run and pass.
var allSDKs = []string{"go", "c", "swift", "kotlin", "typescript"}

type config struct {
	repo        string
	relayBin    string
	cClient     string
	swiftClient string
	webFixture  string
	jdk         string
	only        map[string]bool
	legTimeout  time.Duration
	keep        bool
}

func main() {
	if len(os.Args) >= 3 && os.Args[1] == "client-go" {
		proctree.EndWithHarness()
		if err := runGoClient(os.Args[2]); err != nil {
			fmt.Fprintf(os.Stderr, "ERROR %v\n", err)
			os.Exit(1)
		}
		return
	}

	var cfg config
	var only string
	flag.StringVar(&cfg.repo, "repo", ".", "repository root (for gradle and node)")
	flag.StringVar(&cfg.relayBin, "relay-bin", "", "the relay binary (go build ./cmd/pigeon)")
	flag.StringVar(&cfg.cClient, "c-client", "", "the C journey client binary")
	flag.StringVar(&cfg.swiftClient, "swift-client", "", "the Swift journey client binary")
	flag.StringVar(&cfg.webFixture, "web-fixture", "", "the web fixture binary (go build ./cmd/pigeon-web-fixture), for its bridge")
	flag.StringVar(&cfg.jdk, "jdk", os.Getenv("JAVA_HOME"), "JAVA_HOME for the Kotlin client's gradle run")
	flag.StringVar(&only, "only", "", "debugging: run only these SDKs (comma-separated); the verdict is then FAIL (partial)")
	flag.DurationVar(&cfg.legTimeout, "leg-timeout", 5*time.Minute, "bound on one SDK's leg (Kotlin's includes gradle)")
	flag.BoolVar(&cfg.keep, "keep", false, "keep the run directory")
	timeout := flag.Duration("timeout", 20*time.Minute, "bound on the whole journey")
	flag.Parse()
	if only != "" {
		cfg.only = map[string]bool{}
		for _, s := range strings.Split(only, ",") {
			cfg.only[strings.TrimSpace(s)] = true
		}
	}
	slog.SetDefault(slog.New(slog.NewTextHandler(io.Discard, nil)))

	ctx, cancel := context.WithTimeout(context.Background(), *timeout)
	defer cancel()
	ok := run(ctx, &cfg)
	// 🎯T100: nothing the journey started outlives it.
	if left := proctree.Survivors(survivorGrace); len(left) > 0 {
		fmt.Printf("LEAK: %d process(es) started by this run outlived it:\n", len(left))
		for _, p := range left {
			fmt.Printf("  %s\n", p)
		}
		proctree.KillSurvivors()
		ok = false
	}
	if ok {
		fmt.Println("JOURNEY PASS")
		return
	}
	fmt.Println("JOURNEY FAIL")
	os.Exit(1)
}

// survivorGrace is how long a process the journey started may take to end
// after the run did.
const survivorGrace = 10 * time.Second

// verdicts collects the run's checked outcomes in order.
type verdicts struct {
	lines []string
	fail  bool
}

func (v *verdicts) pass(format string, args ...any) {
	line := "PASS " + fmt.Sprintf(format, args...)
	fmt.Println(line)
	v.lines = append(v.lines, line)
}

func (v *verdicts) failf(format string, args ...any) {
	line := "FAIL " + fmt.Sprintf(format, args...)
	fmt.Println(line)
	v.lines = append(v.lines, line)
	v.fail = true
}

func run(ctx context.Context, cfg *config) bool {
	v := &verdicts{}
	repo, err := filepath.Abs(cfg.repo)
	if err != nil {
		v.failf("setup: %v", err)
		return false
	}
	cfg.repo = repo
	runDir, err := os.MkdirTemp("", "pigeon-journey-*")
	if err != nil {
		v.failf("setup: %v", err)
		return false
	}
	if cfg.keep {
		fmt.Printf("run directory: %s\n", runDir)
	} else {
		defer os.RemoveAll(runDir)
	}

	for name, path := range map[string]string{
		"relay binary": cfg.relayBin, "C client": cfg.cClient,
		"Swift client": cfg.swiftClient, "web fixture": cfg.webFixture,
	} {
		if path == "" {
			v.failf("setup: no %s given", name)
		} else if _, err := os.Stat(path); err != nil {
			v.failf("setup: %s: %v", name, err)
		}
	}
	if v.fail {
		return false
	}

	pki, err := newJourneyPKI()
	if err != nil {
		v.failf("setup: CA: %v", err)
		return false
	}
	relay, err := startRelay(ctx, cfg.relayBin, runDir, pki)
	if err != nil {
		v.failf("relay: %v", err)
		return false
	}
	defer relay.stop()
	fmt.Printf("relay: %s (pid %d), QUIC %s, WebTransport %s\n", cfg.relayBin, relay.cmd.Process.Pid, relay.quicURL, relay.wtURL)
	fmt.Println("relay TLS: a certificate from the run's CA; every client verifies the chain and host (relay-ca.pem), none skips verification")

	be, err := startBackend(ctx, relay.quicURL, runDir, pki)
	if err != nil {
		v.failf("backend: %v", err)
		return false
	}
	defer be.close()
	fmt.Printf("backend: %s (Go, pigeon.Register + pairing.Register)\n", be.id.InstanceID())

	for _, sdk := range allSDKs {
		if cfg.only != nil && !cfg.only[sdk] {
			v.failf("sdk=%s skipped (-only)", sdk)
			continue
		}
		if err := runLeg(ctx, cfg, relay, be, runDir, sdk, v); err != nil {
			v.failf("sdk=%s %v", sdk, err)
		}
	}

	runRelayPosition(ctx, relay, be, runDir, v)

	fmt.Println()
	fmt.Println("summary:")
	for _, l := range v.lines {
		fmt.Println("  " + l)
	}
	return !v.fail
}

// --- The relay process ------------------------------------------------

type relayProc struct {
	pki     *journeyPKI
	cmd     *exec.Cmd
	proc    *proctree.Proc
	exited  <-chan struct{}
	quicURL string
	wtURL   string
	quicAdr string
}

// relayStarting is the relay's readiness line: it is logged only once
// both UDP ports are bound, with the addresses bound (cmd/pigeon).
var relayStarting = regexp.MustCompile(`msg="pigeon starting" wt-addr=\S*:(\d+) quic-addr=\S*:(\d+)`)

func startRelay(ctx context.Context, bin, runDir string, pki *journeyPKI) (*relayProc, error) {
	certPath, keyPath := filepath.Join(runDir, "relay-cert.pem"), filepath.Join(runDir, "relay-key.pem")
	if err := pki.writeLeaf(certPath, keyPath); err != nil {
		return nil, err
	}
	if err := os.WriteFile(filepath.Join(runDir, "relay-ca.pem"), pki.caPEM, 0o600); err != nil {
		return nil, err
	}
	logPath := filepath.Join(runDir, "relay.log")
	logf, err := os.Create(logPath)
	if err != nil {
		return nil, err
	}
	// Port 0: the relay binds free ports itself and names them in its
	// readiness line, so no other process can take a port between a
	// probe here and the relay's bind.
	cmd := exec.Command(bin, "-udp-host", "127.0.0.1", "-port", "0", "-quic-port", "0", "-cert", certPath, "-key", keyPath)
	cmd.Env = append(os.Environ(), "PIGEON_TOKEN=", "PORT=", "QUIC_PORT=")
	cmd.Stdout, cmd.Stderr = logf, logf
	proc, err := proctree.Start(cmd)
	if err != nil {
		logf.Close()
		return nil, err
	}
	r := &relayProc{pki: pki, cmd: cmd, proc: proc, exited: proc.Exited()}
	go func() {
		<-r.exited
		logf.Close()
	}()
	// The log is in the run directory, which is removed on exit: a
	// failure quotes it.
	fail := func(format string, args ...any) (*relayProc, error) {
		r.stop()
		log, _ := os.ReadFile(logPath)
		return nil, fmt.Errorf(format+"\n--- relay log ---\n%s", append(args, log)...)
	}

	// Ready once the relay has logged its bound ports and a raw QUIC
	// handshake with it succeeds.
	deadline := time.Now().Add(60 * time.Second)
	for r.quicAdr == "" {
		if b, _ := os.ReadFile(logPath); b != nil {
			if m := relayStarting.FindSubmatch(b); m != nil {
				wtPort, qPort := string(m[1]), string(m[2])
				r.quicAdr = "127.0.0.1:" + qPort
				r.quicURL = "https://127.0.0.1:" + qPort
				r.wtURL = "https://127.0.0.1:" + wtPort
				break
			}
		}
		select {
		case <-r.exited:
			return fail("relay exited before listening")
		default:
		}
		if time.Now().After(deadline) || ctx.Err() != nil {
			return fail("relay did not log its ports within 60s")
		}
		time.Sleep(100 * time.Millisecond)
	}
	for {
		dctx, cancel := context.WithTimeout(ctx, time.Second)
		probe := pki.clientTLS()
		probe.NextProtos = []string{"pigeon"}
		conn, err := quicdial.DialAddr(dctx, r.quicAdr, probe, nil, false)
		cancel()
		if err == nil {
			_ = conn.CloseWithError(0, "")
			return r, nil
		}
		select {
		case <-r.exited:
			return fail("relay exited: last dial %v", err)
		default:
		}
		if time.Now().After(deadline) || ctx.Err() != nil {
			return fail("relay not reachable at %s: %v", r.quicAdr, err)
		}
		time.Sleep(100 * time.Millisecond)
	}
}

func (r *relayProc) stop() {
	_ = r.cmd.Process.Signal(os.Interrupt)
	select {
	case <-r.exited:
	case <-time.After(3 * time.Second):
	}
	// Reaps it; its group is signalled only if it is still running.
	r.proc.Kill()
}

// --- The Go backend ---------------------------------------------------

type acceptOutcome struct {
	sess *pigeon.Session
	err  error
}

type backend struct {
	id       crypto.Identity
	tls      *tls.Config // the backend's relay TLS (the run's CA)
	listener *pigeon.Listener
	pairer   *pairing.Pairer
	outcomes chan acceptOutcome
	cancel   context.CancelFunc

	mu      sync.Mutex
	records map[string]*crypto.PairingRecord
}

func startBackend(parent context.Context, relayURL, runDir string, pki *journeyPKI) (*backend, error) {
	id, err := crypto.NewFileIdentity(filepath.Join(runDir, "backend-identity.json"))
	if err != nil {
		return nil, err
	}
	ctx, cancel := context.WithCancel(parent)
	tlsCfg := pki.clientTLS() // the run's CA: the backend verifies the relay too
	b := &backend{id: id, tls: tlsCfg, cancel: cancel, outcomes: make(chan acceptOutcome, 16), records: map[string]*crypto.PairingRecord{}}
	b.listener, _, err = pigeon.Register(ctx, &pigeon.RegisterArgs{
		Identity: id,
		Relay:    relayURL,
		TLS:      tlsCfg,
		Pairing: func(peer string) (*crypto.PairingRecord, error) {
			b.mu.Lock()
			defer b.mu.Unlock()
			if rec, ok := b.records[peer]; ok {
				return rec, nil
			}
			return nil, fmt.Errorf("no pairing record for %s", peer)
		},
		Datagrams: map[string]uint64{datagramName: datagramID},
		Streams:   []string{streamName},
	})
	if err != nil {
		cancel()
		return nil, fmt.Errorf("register: %w", err)
	}
	b.pairer, err = pairing.Register(ctx, &pairing.Args{Relay: relayURL, Identity: id, TLS: tlsCfg})
	if err != nil {
		_ = b.listener.Close()
		cancel()
		return nil, fmt.Errorf("pairing register: %w", err)
	}
	go func() {
		for {
			s, err := b.listener.Accept(ctx)
			if ctx.Err() != nil {
				if s != nil {
					_ = s.Close()
				}
				return
			}
			b.outcomes <- acceptOutcome{s, err}
		}
	}()
	// Ready once a listen is parked at the relay (a connect would
	// otherwise wait at the relay for one).
	deadline := time.Now().Add(10 * time.Second)
	for b.listener.ParkedListenCount() == 0 {
		if time.Now().After(deadline) {
			b.close()
			return nil, errors.New("no listen parked at the relay within 10s")
		}
		time.Sleep(10 * time.Millisecond)
	}
	return b, nil
}

func (b *backend) addRecord(rec *crypto.PairingRecord) {
	b.mu.Lock()
	b.records[rec.PeerInstanceID] = rec
	b.mu.Unlock()
}

func (b *backend) close() {
	b.cancel()
	_ = b.pairer.Close()
	_ = b.listener.Close()
}

func (b *backend) nextOutcome(ctx context.Context, within time.Duration) (acceptOutcome, error) {
	select {
	case o := <-b.outcomes:
		return o, nil
	case <-time.After(within):
		return acceptOutcome{}, fmt.Errorf("no Accept result within %v", within)
	case <-ctx.Done():
		return acceptOutcome{}, ctx.Err()
	}
}

// serve is the backend's side of the journey on one accepted session.
// It returns once the session has ended, and fails unless the client's
// stream message and datagram arrived, the stream ended with the
// client's close record, and the session with the client's close record.
func serve(ctx context.Context, sess *pigeon.Session, sdk string) error {
	defer sess.Close()
	dg := sess.Datagram(datagramName)
	dgGot := make(chan struct{})
	var dgOnce sync.Once
	go func() {
		for {
			part, err := dg.Recv(ctx)
			if err != nil {
				return
			}
			if string(part.Payload) != dgUpMsg(sdk) {
				continue
			}
			dgOnce.Do(func() { close(dgGot) })
			_ = dg.Send([]byte(dgDownMsg(sdk))) // answer every resend
		}
	}()

	st, err := sess.AcceptStream(ctx, streamName)
	if err != nil {
		return fmt.Errorf("backend accept stream: %w", err)
	}
	msg, err := st.Recv(ctx)
	if err != nil {
		return fmt.Errorf("backend stream recv: %w", err)
	}
	if string(msg) != upMsg(sdk) {
		return fmt.Errorf("backend stream got %q, want %q", msg, upMsg(sdk))
	}
	if err := st.Send([]byte(downMsg(sdk))); err != nil {
		return fmt.Errorf("backend stream send: %w", err)
	}
	if err := st.CloseWrite(); err != nil {
		return fmt.Errorf("backend stream close: %w", err)
	}
	if extra, err := st.Recv(ctx); !errors.Is(err, io.EOF) {
		return fmt.Errorf("backend stream end: got %q, %v; want the client's close record (io.EOF)", extra, err)
	}
	select {
	case <-dgGot:
	case <-ctx.Done():
		return fmt.Errorf("backend: no datagram %q", dgUpMsg(sdk))
	}
	select {
	case <-sess.Done():
	case <-ctx.Done():
		return errors.New("backend: the session did not end")
	}
	if err := sess.Err(); !errors.Is(err, pigeon.ErrPeerClosed) {
		return fmt.Errorf("backend: session ended with %v, want the client's close record (ErrPeerClosed)", err)
	}
	return nil
}

// --- One SDK's leg ----------------------------------------------------

func writeSecret(path, text string) error {
	tmp := path + ".tmp"
	if err := os.WriteFile(tmp, []byte(text), 0o600); err != nil {
		return err
	}
	return os.Rename(tmp, path)
}

// waitFile polls for path until it exists, the process exits, or the
// deadline passes.
func waitFile(ctx context.Context, path string, exited <-chan struct{}, within time.Duration) (string, error) {
	deadline := time.Now().Add(within)
	for {
		if b, err := os.ReadFile(path); err == nil {
			return strings.TrimSpace(string(b)), nil
		}
		select {
		case <-exited:
			if b, err := os.ReadFile(path); err == nil {
				return strings.TrimSpace(string(b)), nil
			}
			return "", fmt.Errorf("the client exited before writing %s", filepath.Base(path))
		case <-ctx.Done():
			return "", ctx.Err()
		case <-time.After(100 * time.Millisecond):
		}
		if time.Now().After(deadline) {
			return "", fmt.Errorf("no %s within %v", filepath.Base(path), within)
		}
	}
}

func clientCommand(cfg *config, relay *relayProc, sdk, dir string) (*exec.Cmd, func(), error) {
	self, err := os.Executable()
	if err != nil {
		return nil, nil, err
	}
	noop := func() {}
	env := append(os.Environ(), "PIGEON_JOURNEY_DIR="+dir, "GOWORK=off")
	var cmd *exec.Cmd
	switch sdk {
	case "go":
		cmd = exec.Command(self, "client-go", dir)
	case "c":
		cmd = exec.Command(cfg.cClient, dir)
	case "swift":
		cmd = exec.Command(cfg.swiftClient, dir)
	case "kotlin":
		cmd = exec.Command(filepath.Join(cfg.repo, "android", "gradlew"),
			"-p", filepath.Join(cfg.repo, "android"), ":pigeon:testDebugUnitTest",
			"--tests", "com.marcelocantos.pigeon.journey.JourneyClientTest",
			"--no-daemon", "--console=plain")
		if cfg.jdk != "" {
			env = append(env, "JAVA_HOME="+cfg.jdk)
		}
	case "typescript":
		// node has no WebTransport: the web fixture's bridge carries the
		// client's streams and datagrams on a real WebTransport session
		// to the relay.
		bridge, stop, err := startBridge(cfg.webFixture, relay.wtURL, dir)
		if err != nil {
			return nil, nil, fmt.Errorf("web bridge: %w", err)
		}
		fmt.Printf("  typescript: node has no WebTransport; the client's carrier is the web fixture's TCP bridge %s to the relay's WebTransport endpoint %s\n", bridge, relay.wtURL)
		cmd = exec.Command("npx", "tsx", "journey/client.ts")
		cmd.Dir = filepath.Join(cfg.repo, "web")
		env = append(env, "PIGEON_JOURNEY_BRIDGE="+bridge)
		noop = stop
	default:
		return nil, nil, fmt.Errorf("unknown SDK %q", sdk)
	}
	cmd.Env = env
	return cmd, noop, nil
}

// startBridge runs the web fixture in bridge-only mode and returns the
// bridge's TCP address.
func startBridge(bin, wtURL, dir string) (string, func(), error) {
	// The bridge stands in for the browser, which verifies the relay's
	// certificate; it trusts the run's CA.
	cmd := exec.Command(bin, "-bridge-to", wtURL, "-timeout", "10m", "-relay-ca", filepath.Join(dir, "relay-ca.pem"))
	cmd.Stderr, _ = os.Create(filepath.Join(dir, "bridge.log"))
	out, err := cmd.StdoutPipe()
	if err != nil {
		return "", nil, err
	}
	bridge, err := proctree.Start(cmd)
	if err != nil {
		return "", nil, err
	}
	stop := bridge.Kill
	lines := make(chan string, 1)
	go func() {
		sc := bufio.NewScanner(out)
		for sc.Scan() {
			if addr, ok := strings.CutPrefix(sc.Text(), "BRIDGE="); ok {
				lines <- addr
			}
		}
		close(lines)
	}()
	select {
	case addr, ok := <-lines:
		if !ok {
			stop()
			return "", nil, errors.New("the bridge exited before printing BRIDGE=")
		}
		return addr, stop, nil
	case <-time.After(20 * time.Second):
		stop()
		return "", nil, errors.New("no BRIDGE= line within 20s")
	}
}

// parseResult checks a client's result line.
func parseResult(line, sdk, code, peer string) error {
	fields := strings.Fields(line)
	if len(fields) == 0 || fields[0] != "JOURNEY-RESULT" {
		return fmt.Errorf("result %q is not a JOURNEY-RESULT line", line)
	}
	got := map[string]string{}
	for _, f := range fields[1:] {
		k, val, ok := strings.Cut(f, "=")
		if !ok {
			return fmt.Errorf("result field %q is not key=value", f)
		}
		got[k] = val
	}
	want := map[string]string{"sdk": sdk, "code": code, "peer": peer, "stream": "ok", "datagram": "ok", "close": "ok"}
	for k, w := range want {
		if got[k] != w {
			return fmt.Errorf("client reports %s=%q, want %q", k, got[k], w)
		}
	}
	return nil
}

func tail(path string, n int) string {
	b, err := os.ReadFile(path)
	if err != nil {
		return ""
	}
	lines := strings.Split(strings.TrimRight(string(b), "\n"), "\n")
	if len(lines) > n {
		lines = lines[len(lines)-n:]
	}
	return "    " + strings.Join(lines, "\n    ")
}

func runLeg(parent context.Context, cfg *config, relay *relayProc, be *backend, runDir, sdk string, v *verdicts) (err error) {
	ctx, cancel := context.WithTimeout(parent, cfg.legTimeout)
	defer cancel()
	start := time.Now()
	dir := filepath.Join(runDir, sdk)
	if err := os.Mkdir(dir, 0o700); err != nil {
		return err
	}
	logPath := filepath.Join(dir, "client.log")
	defer func() {
		if err != nil {
			fmt.Printf("  %s client log (%s):\n%s\n", sdk, logPath, tail(logPath, 25))
		}
	}()

	// The client trusts the run's CA (relay-ca.pem) and verifies the relay.
	if err := os.WriteFile(filepath.Join(dir, "relay-ca.pem"), relay.pki.caPEM, 0o600); err != nil {
		return err
	}

	// A fresh pairing ceremony and its token.
	cer, err := be.pairer.Accept(ctx)
	if err != nil {
		return fmt.Errorf("pair: responder accept: %w", err)
	}
	defer cer.Close()
	if err := writeSecret(filepath.Join(dir, "token"), cer.Token); err != nil {
		return err
	}

	cmd, cleanup, err := clientCommand(cfg, relay, sdk, dir)
	if err != nil {
		return err
	}
	defer cleanup()
	logf, err := os.Create(logPath)
	if err != nil {
		return err
	}
	defer logf.Close()
	cmd.Stdout, cmd.Stderr = logf, logf
	client, err := proctree.Start(cmd)
	if err != nil {
		return fmt.Errorf("start client: %w", err)
	}
	// The TypeScript and Kotlin clients run under a wrapper (npx,
	// gradlew): the whole tree ends with the leg, not the wrapper alone
	// (🎯T100).
	defer client.KillTree()
	exited := client.Exited()

	// Pairing: accept only if both sides show the same code.
	clientCode, err := waitFile(ctx, filepath.Join(dir, "code"), exited, cfg.legTimeout)
	if err != nil {
		return fmt.Errorf("pair: %w", err)
	}
	code, err := cer.Code(ctx)
	if err != nil {
		return fmt.Errorf("pair: backend code: %w", err)
	}
	if clientCode != code {
		_ = cer.Reject(ctx)
		return fmt.Errorf("pair: client shows code %q, backend %q", clientCode, code)
	}
	rec, err := cer.Confirm(ctx)
	if err != nil {
		return fmt.Errorf("pair: confirm: %w", err)
	}
	be.addRecord(rec)
	if err := writeSecret(filepath.Join(dir, "ready"), "ready\n"); err != nil {
		return err
	}

	// Reconnect: the next session the backend accepts is this client's.
	o, err := be.nextOutcome(ctx, cfg.legTimeout)
	if err != nil {
		return fmt.Errorf("reconnect: %w", err)
	}
	if o.err != nil {
		return fmt.Errorf("reconnect: backend accept: %w", o.err)
	}
	if o.sess.PeerID() != rec.PeerInstanceID {
		_ = o.sess.Close()
		return fmt.Errorf("reconnect: session from %s, want the paired client %s", o.sess.PeerID(), rec.PeerInstanceID)
	}
	sctx, scancel := context.WithTimeout(ctx, 60*time.Second)
	serveErr := serve(sctx, o.sess, sdk)
	scancel()
	if serveErr != nil {
		return serveErr
	}

	select {
	case <-exited:
	case <-ctx.Done():
		return errors.New("the client did not exit")
	}
	if waitErr := client.Wait(); waitErr != nil {
		return fmt.Errorf("client exit: %v", waitErr)
	}
	line, err := waitFile(ctx, filepath.Join(dir, "result"), exited, time.Second)
	if err != nil {
		return err
	}
	if err := parseResult(line, sdk, code, be.id.InstanceID()); err != nil {
		return err
	}
	v.pass("sdk=%s pair=ok code=%s reconnect=ok stream=both-ways datagram=both-ways close=clean(backend saw the verified close record) client=exit-0 (%.1fs)",
		sdk, code, time.Since(start).Seconds())
	return nil
}
