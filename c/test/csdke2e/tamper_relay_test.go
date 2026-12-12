// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build csdke2e && pigeon_tamper

package csdke2e

// 🎯T97.4: the misbehaving relay, as a process. The binary is the real
// relay (cmd/pigeon) built with -tags pigeon_tamper (tamper_relay.go):
// the same servers, hub and bridge code, with a tap on every bridge that
// a plan, posted to its control endpoint, steers. The shipped relay
// (no tag) has no such seam (cmd/pigeon/seams_test.go).

import (
	"bytes"
	"crypto/ecdsa"
	"crypto/x509"
	"encoding/json"
	"encoding/pem"
	"fmt"
	"io"
	"net/http"
	"os"
	"os/exec"
	"path/filepath"
	"regexp"
	"strings"
	"sync"
	"testing"
	"time"

	"github.com/marcelocantos/pigeon/internal/proctree"
)

// tamperRule, tamperStorm and tamperPlan mirror the JSON types of
// tamper_relay.go (which the untagged test build cannot import).
type tamperRule struct {
	Dir    string `json:"dir"`
	Chan   string `json:"chan"`
	N      int    `json:"n"`
	Count  int    `json:"count,omitempty"`
	Action string `json:"action"`
	Arg    int    `json:"arg,omitempty"`
	Target string `json:"target,omitempty"`
}

type tamperStorm struct {
	Dir        string  `json:"dir,omitempty"`
	Loss       float64 `json:"loss,omitempty"`
	Dup        float64 `json:"dup,omitempty"`
	Reorder    float64 `json:"reorder,omitempty"`
	DelayMaxMs int     `json:"delay_max_ms,omitempty"`
}

type tamperPlan struct {
	Seed       int64        `json:"seed"`
	Bridge     int          `json:"bridge"`
	Rules      []tamperRule `json:"rules,omitempty"`
	Storm      *tamperStorm `json:"storm,omitempty"`
	ReplayFrom int          `json:"replay_from,omitempty"`
}

type tamperEvent struct {
	Bridge int    `json:"bridge"`
	Dir    string `json:"dir"`
	Chan   string `json:"chan"`
	N      int    `json:"n"`
	Action string `json:"action"`
	Detail string `json:"detail"`
}

type tamperBridgeInfo struct {
	Ordinal int            `json:"ordinal"`
	Planned bool           `json:"planned"`
	Seen    map[string]int `json:"seen"`
}

type tamperReport struct {
	Bridges []tamperBridgeInfo `json:"bridges"`
	Events  []tamperEvent      `json:"events"`
}

// tamperRelay is one running tamper relay.
type tamperRelay struct {
	relayFixture
	wtURL   string // the relay's WebTransport endpoint (the TypeScript client's carrier)
	control string
	cmd     *exec.Cmd
	log     string
}

// loopbackHost is where every test relay binds. A relay bound to all
// interfaces on a kernel-chosen port (":0") can be handed a port that a
// 127.0.0.1 socket of any process already holds (macOS checks the two
// address families separately); datagrams to 127.0.0.1 then reach that
// other socket and never the relay. Seen as a registration that times
// out, or one answered by another test's server with the wrong
// certificate. Binding the loopback address itself makes the kernel keep
// the port unique.
const loopbackHost = "127.0.0.1"

var (
	trustOnce     sync.Once
	tamperBinOnce sync.Once
	tamperBinPath string
	tamperBinErr  error
)

// tamperRelayBinary builds the tamper relay once per test run.
func tamperRelayBinary(t *testing.T) string {
	t.Helper()
	tamperBinOnce.Do(func() {
		// The mutation runner builds the relay once and reuses it: the
		// relay does not use the C record layer it mutates.
		if bin := os.Getenv("TAMPER_RELAY_BIN"); bin != "" {
			tamperBinPath = bin
			return
		}
		dir, err := os.MkdirTemp("", "pigeon-tamper-relay-*")
		if err != nil {
			tamperBinErr = err
			return
		}
		tamperBinPath = filepath.Join(dir, "pigeon-tamper")
		cmd := exec.Command("go", "build", "-tags", "pigeon_tamper", "-o", tamperBinPath, "./cmd/pigeon")
		cmd.Dir = filepath.Join("..", "..", "..")
		cmd.Env = append(os.Environ(), "GOWORK=off")
		var out bytes.Buffer
		cmd.Stdout, cmd.Stderr = &out, &out
		// In the tree like every other process (🎯T100): a test binary
		// killed mid-build takes the go command and its compilers with it.
		build, err := proctree.Start(cmd)
		if err == nil {
			err = build.Wait()
			build.KillTree()
		}
		if err != nil {
			tamperBinErr = fmt.Errorf("go build -tags pigeon_tamper ./cmd/pigeon: %v\n%s", err, out.String())
		}
	})
	if tamperBinErr != nil {
		t.Fatal(tamperBinErr)
	}
	return tamperBinPath
}

var (
	reRelayPorts    = regexp.MustCompile(`msg="pigeon starting" wt-addr=\S*:(\d+) quic-addr=\S*:(\d+)`)
	reTamperControl = regexp.MustCompile(`control=(\S+)`)
)

// startTamperRelay starts the tamper relay on throwaway loopback ports
// with the package's shared test certificate (verification stays on).
func startTamperRelay(t *testing.T) *tamperRelay {
	t.Helper()
	bin := tamperRelayBinary(t)
	cert, certPEM := testRelayCert(t)
	// csdke2e_set_ca_pem frees the previous copy: set it once, not once
	// per parallel test.
	trustOnce.Do(func() { trustRelayCert(certPEM) })
	key, ok := cert.PrivateKey.(*ecdsa.PrivateKey)
	if !ok {
		t.Fatalf("test relay key is %T", cert.PrivateKey)
	}
	der, err := x509.MarshalECPrivateKey(key)
	if err != nil {
		t.Fatal(err)
	}
	dir := t.TempDir()
	certPath, keyPath, logPath := filepath.Join(dir, "cert.pem"), filepath.Join(dir, "key.pem"), filepath.Join(dir, "relay.log")
	if err := os.WriteFile(certPath, []byte(certPEM), 0o600); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(keyPath, pem.EncodeToMemory(&pem.Block{Type: "EC PRIVATE KEY", Bytes: der}), 0o600); err != nil {
		t.Fatal(err)
	}
	logf, err := os.Create(logPath)
	if err != nil {
		t.Fatal(err)
	}
	cmd := exec.Command(bin, "-udp-host", loopbackHost, "-port", "0", "-quic-port", "0", "-cert", certPath, "-key", keyPath, "-tamper-control", "127.0.0.1:0")
	cmd.Env = append(os.Environ(), "PIGEON_TOKEN=", "PORT=", "QUIC_PORT=")
	cmd.Stdout, cmd.Stderr = logf, logf
	proc, err := proctree.Start(cmd)
	if err != nil {
		t.Fatal(err)
	}
	exited := proc.Exited()
	go func() { <-exited; logf.Close() }()
	r := &tamperRelay{cmd: cmd, log: logPath}
	stop := proc.Kill // nothing in it needs a graceful end
	t.Cleanup(stop)
	// A failed scenario shows what its relay said: a registration or a
	// connect that times out says nothing itself about why. Registered
	// after stop, so it runs first, while the log is still being written.
	t.Cleanup(func() {
		if !t.Failed() {
			return
		}
		b, _ := os.ReadFile(logPath)
		const tail = 8 << 10
		if len(b) > tail {
			b = b[len(b)-tail:]
		}
		alive := "still running"
		select {
		case <-exited:
			_ = proc.Wait()
			alive = "already exited: " + cmd.ProcessState.String()
		default:
		}
		t.Logf("tamper relay (pid %d, %s), last of its log:\n%s", cmd.Process.Pid, alive, b)
	})
	deadline := time.Now().Add(60 * time.Second)
	for {
		b, _ := os.ReadFile(logPath)
		pm := reRelayPorts.FindSubmatch(b)
		cm := reTamperControl.FindSubmatch(b)
		if pm != nil && cm != nil {
			r.host, r.port = "127.0.0.1", string(pm[2])
			r.url = "https://127.0.0.1:" + r.port
			r.wtURL = "https://127.0.0.1:" + string(pm[1])
			r.control = string(cm[1])
			break
		}
		select {
		case <-exited:
			t.Fatalf("the tamper relay exited early:\n%s", b)
		default:
		}
		if time.Now().After(deadline) {
			t.Fatalf("the tamper relay did not start within 60s:\n%s", b)
		}
		time.Sleep(50 * time.Millisecond)
	}
	r.stop = stop
	time.Sleep(200 * time.Millisecond)
	return r
}

func (r *tamperRelay) post(path string, body any) {
	var rd io.Reader
	if body != nil {
		b, _ := json.Marshal(body)
		rd = bytes.NewReader(b)
	}
	resp, err := http.Post("http://"+r.control+path, "application/json", rd)
	if err != nil {
		panic(fmt.Sprintf("tamper control %s: %v", path, err))
	}
	resp.Body.Close()
	if resp.StatusCode >= 300 {
		panic(fmt.Sprintf("tamper control %s: %s", path, resp.Status))
	}
}

// setPlan installs p (restarting the planned-bridge count); a nil plan
// clears it: every bridge passes through untouched.
func (r *tamperRelay) setPlan(p *tamperPlan) {
	if p == nil {
		r.post("/clear", nil)
		return
	}
	r.post("/plan", p)
}

func (r *tamperRelay) report() tamperReport {
	resp, err := http.Get("http://" + r.control + "/report")
	if err != nil {
		panic(fmt.Sprintf("tamper report: %v", err))
	}
	defer resp.Body.Close()
	var rep tamperReport
	if err := json.NewDecoder(resp.Body).Decode(&rep); err != nil {
		panic(fmt.Sprintf("tamper report: %v", err))
	}
	return rep
}

// firedActions summarises the events by "dir/chan#n action".
func (rep tamperReport) fired() []string {
	var out []string
	for _, e := range rep.Events {
		out = append(out, fmt.Sprintf("%s %s#%d %s", e.Dir, e.Chan, e.N, e.Action))
	}
	return out
}

func (rep tamperReport) count(action string) int {
	n := 0
	for _, e := range rep.Events {
		if strings.HasPrefix(e.Action, action) {
			n++
		}
	}
	return n
}
