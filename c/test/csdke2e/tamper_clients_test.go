// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build csdke2e && pigeon_tamper

package csdke2e

// 🎯T97.4: the SDKs that run as their own process (TypeScript on node and
// WebAssembly, Swift, Kotlin on the JVM) through the tamper relay, against
// the Go and the C responder.
//
// A process client makes its identity, writes "pub", and waits. The
// harness mints the pairing records (the ceremony itself is run against
// the Go and C initiators in TestTamperPairing), writes "record" and
// "ready", and then, for scenario i, sets the relay's plan and writes
// "go.<i>". The client runs the workload of tamper_workload_test.go and
// writes "log.<i>" (tab-separated kind, channel, payload) and "done.<i>".
// "quit" ends it. The responder is in this process, on the Go or the C
// SDK, accepting one session per scenario.

import (
	"bufio"
	"encoding/hex"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"github.com/marcelocantos/pigeon/crypto"
	"github.com/marcelocantos/pigeon/internal/proctree"
)

// pubIdentity is a client whose key lives in another process: only its
// public key and instance ID are known here.
type pubIdentity struct {
	crypto.Identity
	pub []byte
}

func (p pubIdentity) PublicKey() []byte  { return p.pub }
func (p pubIdentity) InstanceID() string { return crypto.InstanceIDFromPublicKey(p.pub) }

// processClient is one SDK's tamper client.
type processClient struct {
	name string
	// perScenario clients (Swift) have no receive deadline, so a wait that
	// never ends wedges them: they run one process per session, killed at
	// a deadline, with a log appended as they go. The others run one
	// process for the whole list.
	perScenario bool
	// start prepares the client in dir and returns its command with args
	// ("init" and "run <i>" for a per-scenario client, none otherwise),
	// how to stop what it set up, and, when it is not available on this
	// machine, the reason.
	start func(t *testing.T, relay *tamperRelay, dir string, args ...string) (cmd *exec.Cmd, stop func(), skip string)
}

func repoRoot(t *testing.T) string {
	t.Helper()
	root, err := filepath.Abs(filepath.Join("..", "..", ".."))
	if err != nil {
		t.Fatal(err)
	}
	return root
}

func startBridgeProc(t *testing.T, relay *tamperRelay, dir string) (addr string, stop func(), skip string) {
	bin := os.Getenv("TAMPER_WEB_FIXTURE")
	if bin == "" {
		return "", nil, "TAMPER_WEB_FIXTURE (the pigeon-web-fixture binary) is not set"
	}
	cmd := exec.Command(bin, "-bridge-to", relay.wtURL, "-timeout", "30m", "-relay-ca", filepath.Join(dir, "relay-ca.pem"))
	cmd.Stderr, _ = os.Create(filepath.Join(dir, "bridge.log"))
	out, err := cmd.StdoutPipe()
	if err != nil {
		t.Fatal(err)
	}
	bridge, err := proctree.Start(cmd)
	if err != nil {
		t.Fatal(err)
	}
	stop = bridge.Kill
	lines := make(chan string, 1)
	go func() {
		sc := bufio.NewScanner(out)
		for sc.Scan() {
			if a, ok := strings.CutPrefix(sc.Text(), "BRIDGE="); ok {
				lines <- a
				return
			}
		}
		close(lines)
	}()
	select {
	case a, ok := <-lines:
		if ok {
			return a, stop, ""
		}
	case <-time.After(30 * time.Second):
	}
	stop()
	t.Fatalf("the web fixture printed no BRIDGE= line")
	return "", nil, ""
}

var processClients = []processClient{
	{name: "typescript", start: func(t *testing.T, relay *tamperRelay, dir string, _ ...string) (*exec.Cmd, func(), string) {
		if _, err := os.Stat(filepath.Join(repoRoot(t), "web", "node_modules")); err != nil {
			return nil, nil, "web/node_modules is missing (npm ci in web/)"
		}
		bridge, stopBridge, skip := startBridgeProc(t, relay, dir)
		if skip != "" {
			return nil, nil, skip
		}
		cmd := exec.Command("npx", "tsx", "journey/tamper_client.ts")
		cmd.Dir = filepath.Join(repoRoot(t), "web")
		cmd.Env = append(os.Environ(), "PIGEON_JOURNEY_DIR="+dir, "PIGEON_JOURNEY_BRIDGE="+bridge)
		return cmd, stopBridge, ""
	}},
	{name: "swift", perScenario: true, start: func(t *testing.T, relay *tamperRelay, dir string, args ...string) (*exec.Cmd, func(), string) {
		bin := os.Getenv("TAMPER_SWIFT_CLIENT")
		if bin == "" {
			return nil, nil, "TAMPER_SWIFT_CLIENT (the tamper-client-swift binary) is not set"
		}
		cmd := exec.Command(bin, append([]string{dir}, args...)...)
		return cmd, func() {}, ""
	}},
	{name: "kotlin", start: func(t *testing.T, relay *tamperRelay, dir string, _ ...string) (*exec.Cmd, func(), string) {
		jdk := os.Getenv("TAMPER_JDK")
		if jdk == "" {
			return nil, nil, "TAMPER_JDK (a JDK 21 home) is not set"
		}
		root := repoRoot(t)
		cmd := exec.Command(filepath.Join(root, "android", "gradlew"), "-p", filepath.Join(root, "android"),
			":pigeon:testDebugUnitTest", "--tests", "com.marcelocantos.pigeon.journey.TamperClientTest", "--no-daemon", "--console=plain")
		sdk := os.Getenv("ANDROID_HOME")
		if sdk == "" {
			sdk = filepath.Join(os.Getenv("HOME"), "Library", "Android", "sdk")
		}
		cmd.Env = append(os.Environ(), "PIGEON_JOURNEY_DIR="+dir, "JAVA_HOME="+jdk, "ANDROID_HOME="+sdk, "GOWORK=off")
		return cmd, func() {}, ""
	}},
}

// processScenarios are the session classes the process clients run: every
// data, datagram and primary-stream class, in both directions.
func processScenarios() []*scenario { return allScenarios() }

func writeFile(t *testing.T, dir, name, text string) {
	t.Helper()
	tmp := filepath.Join(dir, name+".tmp")
	if err := os.WriteFile(tmp, []byte(text), 0o600); err != nil {
		t.Fatal(err)
	}
	if err := os.Rename(tmp, filepath.Join(dir, name)); err != nil {
		t.Fatal(err)
	}
}

func waitFileT(dir, name string, within time.Duration) (string, error) {
	deadline := time.Now().Add(within)
	for {
		if b, err := os.ReadFile(filepath.Join(dir, name)); err == nil {
			return string(b), nil
		}
		if time.Now().After(deadline) {
			return "", fmt.Errorf("no %s within %v", name, within)
		}
		time.Sleep(50 * time.Millisecond)
	}
}

// waitFileOrExit is waitFileT that gives up when the process that should
// write the file has exited without it.
func waitFileOrExit(dir, name string, exited <-chan struct{}, within time.Duration) (string, error) {
	deadline := time.Now().Add(within)
	for {
		if b, err := os.ReadFile(filepath.Join(dir, name)); err == nil {
			return string(b), nil
		}
		select {
		case <-exited:
			// It may have written the file as it ended.
			if b, err := os.ReadFile(filepath.Join(dir, name)); err == nil {
				return string(b), nil
			}
			return "", fmt.Errorf("the client exited without writing %s", name)
		default:
		}
		if time.Now().After(deadline) {
			return "", fmt.Errorf("no %s within %v", name, within)
		}
		time.Sleep(50 * time.Millisecond)
	}
}

// parseLog turns a process client's log file into a wlog.
func parseLog(side, text string) *wlog {
	lg := &wlog{side: side}
	for _, line := range strings.Split(strings.TrimRight(text, "\n"), "\n") {
		if line == "" {
			continue
		}
		f := strings.SplitN(line, "\t", 3)
		for len(f) < 3 {
			f = append(f, "")
		}
		lg.add(f[0], f[1], f[2])
	}
	return lg
}

// TestTamperProcessClients runs every session tamper class against each
// process SDK and each responder SDK, one client process (and one tamper
// relay) per pair, one session per scenario. TAMPER_CLIENTS (comma
// separated: typescript, swift, kotlin) selects the clients; unset runs
// every one that is available and reports the ones that are not.
func TestTamperProcessClients(t *testing.T) {
	want := map[string]bool{}
	for _, n := range strings.Split(os.Getenv("TAMPER_CLIENTS"), ",") {
		if n != "" {
			want[n] = true
		}
	}
	only := os.Getenv("TAMPER_ONLY")
	for _, pc := range processClients {
		if len(want) > 0 && !want[pc.name] {
			continue
		}
		for _, rsdk := range []string{sdkGo, sdkC} {
			var scs []*scenario
			for _, sc := range processScenarios() {
				if tamperSelected(only, sc.name+"/"+pc.name+"-"+rsdk) {
					scs = append(scs, sc)
				}
			}
			// A client process, a relay and a responder serve a chunk of
			// sessions, not the whole list: state that builds up across
			// dozens of aborted sessions (a wedged bridge, a spent listen
			// pool) would otherwise fail every later scenario for a reason
			// that is not the tamper's.
			for k := 0; k*processChunk < len(scs); k++ {
				chunk := scs[k*processChunk : min((k+1)*processChunk, len(scs))]
				pc, rsdk := pc, rsdk
				t.Run(fmt.Sprintf("%s-%s/chunk%02d", pc.name, rsdk, k), func(t *testing.T) {
					t.Parallel()
					runProcessClient(t, pc, rsdk, chunk)
				})
			}
		}
	}
}

// processChunk is how many sessions one client process serves.
const processChunk = 8

func runProcessClient(t *testing.T, pc processClient, rsdk string, scs []*scenario) {
	relay := startTamperRelay(t)
	dir := t.TempDir()
	_, certPEM := testRelayCert(t)
	if err := os.WriteFile(filepath.Join(dir, "relay-ca.pem"), []byte(certPEM), 0o600); err != nil {
		t.Fatal(err)
	}
	var startArgs []string
	if pc.perScenario {
		startArgs = []string{"init"}
	}
	cmd, stop, skip := pc.start(t, relay, dir, startArgs...)
	if skip != "" {
		t.Skipf("%s client not run: %s", pc.name, skip)
	}
	defer stop()
	logf, _ := os.Create(filepath.Join(dir, "client.log"))
	cmd.Stdout, cmd.Stderr = logf, logf
	client, err := proctree.Start(cmd)
	if err != nil {
		t.Fatalf("start %s client: %v", pc.name, err)
	}
	// The client is a wrapper (npx, gradlew) around the processes that do
	// the work: the whole tree ends here, not the wrapper alone (🎯T100).
	defer client.KillTree()
	exited := client.Exited()
	clientLog := func() string {
		b, _ := os.ReadFile(filepath.Join(dir, "client.log"))
		if len(b) > 3000 {
			b = b[len(b)-3000:]
		}
		return string(b)
	}

	// The client's key, the responder's, and the records between them.
	pubHex, err := waitFileOrExit(dir, "pub", exited, 10*time.Minute)
	if err != nil {
		t.Fatalf("%v\nclient log:\n%s", err, clientLog())
	}
	pub, err := hex.DecodeString(strings.TrimSpace(pubHex))
	if err != nil || len(pub) != 32 {
		t.Fatalf("bad pub %q: %v", pubHex, err)
	}
	backendID, err := newBackendIdentity(filepath.Join(dir, "backend.json"))
	if err != nil {
		t.Fatal(err)
	}
	bond := &interopBond{backendID: backendID, clientID: pubIdentity{pub: pub}}
	bond.backendGo, bond.clientGo, err = mintRecords(backendID, bond.clientID, relay.url)
	if err != nil {
		t.Fatal(err)
	}
	bond.backendCView, bond.clientCView = bond.backendGo, bond.clientGo
	blob, err := bond.clientGo.Marshal()
	if err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(dir, "record"), blob, 0o600); err != nil {
		t.Fatal(err)
	}
	writeFile(t, dir, "ready", "ready\n")

	respLogs := make([]*wlog, len(scs))
	for i := range respLogs {
		respLogs[i] = &wlog{side: "responder"}
	}
	respDone := startResponderN(t, relay, bond, rsdk, respLogs, defaultBudget)

	cc := combo{client: pc.name, resp: rsdk}
	var failed []string
	for i, sc := range scs {
		plan := &tamperPlan{Seed: sc.seed, Bridge: 1, Rules: sc.rules, Storm: sc.storm}
		relay.setPlan(plan)
		var text string
		if pc.perScenario {
			// No receive deadline in this SDK: it receives datagrams only
			// when the peer's all arrive, and is killed at a deadline.
			recvs := "1"
			if strings.HasSuffix(sc.name, "/b2c") {
				for _, p := range []string{"dg-loss", "dg-flip", "dg-truncate", "dg-reorder", "dg-storm"} {
					if strings.HasPrefix(sc.name, p) {
						recvs = "0" // how many of the peer's datagrams arrive is not known
					}
				}
			}
			writeFile(t, dir, fmt.Sprintf("dgrecv.%d", i), recvs+"\n")
			scmd, _, _ := pc.start(t, relay, dir, "run", fmt.Sprint(i))
			scmd.Stdout, scmd.Stderr = logf, logf
			run, err := proctree.Start(scmd)
			if err != nil {
				t.Fatalf("scenario %s: start: %v", sc.name, err)
			}
			select {
			case <-run.Exited():
			case <-time.After(75 * time.Second):
				t.Logf("scenario %s: the %s client was killed at its deadline; its log is what it had written", sc.name, pc.name)
			}
			// Reaps it, and ends anything it left in its tree.
			run.KillTree()
			b, _ := os.ReadFile(filepath.Join(dir, fmt.Sprintf("log.%d", i)))
			text = string(b)
		} else {
			writeFile(t, dir, fmt.Sprintf("go.%d", i), "go\n")
			var err error
			text, err = waitFileT(dir, fmt.Sprintf("log.%d", i), 90*time.Second)
			if err != nil {
				select {
				case <-exited:
					t.Fatalf("scenario %s: the %s client exited: %v\nclient log:\n%s", sc.name, pc.name, err, clientLog())
				default:
				}
				t.Fatalf("scenario %s: a hang: %v\nclient log:\n%s", sc.name, err, clientLog())
			}
			if _, err := waitFileT(dir, fmt.Sprintf("done.%d", i), 10*time.Second); err != nil {
				t.Fatalf("scenario %s: %v", sc.name, err)
			}
		}
		cli := parseLog(pc.name, text)
		// The responder's i-th accept ends with its session or its failure.
		deadline := time.Now().Add(60 * time.Second)
		for respLogs[i].first("SESSION", "") == "" && (respLogs[i].first("CONNECT", "") == "" || respLogs[i].first("CONNECT", "") == "ok") && time.Now().Before(deadline) {
			time.Sleep(50 * time.Millisecond)
		}
		res := &runResult{cli: cli, resp: respLogs[i], report: relay.report(), plan: plan}
		if b, err := os.ReadFile(relay.log); err == nil {
			res.relayLog = string(b)
		}
		fail, known := partition(sc, cc, verdict(sc, cc, res))
		for _, k := range known {
			t.Log(k)
		}
		for _, n := range res.notes {
			t.Log("TAMPER NOTE " + sc.name + ": " + n)
		}
		if len(fail) > 0 {
			failReport(t, sc, cc, res, fail, "TestTamperProcessClients/"+pc.name+"-"+rsdk)
			t.Logf("logs:\n%s%s", res.cli.dump(), res.resp.dump())
			failed = append(failed, sc.name)
			continue
		}
		t.Logf("TAMPER PASS %-28s %s want=%s %s fired=%v", sc.name, cc, sc.want, res.summary(), res.report.fired())
	}
	writeFile(t, dir, "quit", "quit\n")
	select {
	case <-respDone:
	case <-time.After(30 * time.Second):
	}
	if len(failed) > 0 {
		t.Errorf("%d scenario(s) failed: %v", len(failed), failed)
	}
}
