// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"crypto/ecdsa"
	"crypto/x509"
	"encoding/pem"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"regexp"
	"testing"
	"time"
)

var reBinaryRelayPorts = regexp.MustCompile(`msg="pigeon starting" wt-addr=\S*:(\d+) quic-addr=\S*:(\d+)`)

// startRelayBinary builds cmd/pigeon, starts it on throwaway loopback
// ports (never a wildcard bind) with the shared test certificate, and
// returns its raw QUIC and WebTransport relays. extraArgs follow the
// fixed flags.
func startRelayBinary(t *testing.T, extraArgs ...string) []authTestRelay {
	t.Helper()
	dir := t.TempDir()
	bin := filepath.Join(dir, "pigeon")
	build := exec.Command("go", "build", "-o", bin, "./cmd/pigeon")
	build.Env = append(os.Environ(), "GOWORK=off")
	if out, err := build.CombinedOutput(); err != nil {
		t.Fatalf("go build ./cmd/pigeon: %v\n%s", err, out)
	}

	cert := authTestCert(t)
	key, ok := cert.PrivateKey.(*ecdsa.PrivateKey)
	if !ok {
		t.Fatalf("test relay key is %T", cert.PrivateKey)
	}
	der, err := x509.MarshalECPrivateKey(key)
	if err != nil {
		t.Fatal(err)
	}
	certPath, keyPath, logPath := filepath.Join(dir, "cert.pem"), filepath.Join(dir, "key.pem"), filepath.Join(dir, "relay.log")
	if err := os.WriteFile(certPath, pem.EncodeToMemory(&pem.Block{Type: "CERTIFICATE", Bytes: cert.Certificate[0]}), 0o600); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(keyPath, pem.EncodeToMemory(&pem.Block{Type: "EC PRIVATE KEY", Bytes: der}), 0o600); err != nil {
		t.Fatal(err)
	}
	logf, err := os.Create(logPath)
	if err != nil {
		t.Fatal(err)
	}
	args := append([]string{"-udp-host", "127.0.0.1", "-port", "0", "-quic-port", "0", "-cert", certPath, "-key", keyPath}, extraArgs...)
	cmd := exec.Command(bin, args...)
	cmd.Env = append(os.Environ(), "PIGEON_TOKEN=", "PORT=", "QUIC_PORT=", "PIGEON_UDP_HOST=", "PIGEON_TCP_TUNNEL_PORT=")
	cmd.Stdout, cmd.Stderr = logf, logf
	if err := cmd.Start(); err != nil {
		t.Fatal(err)
	}
	exited := make(chan struct{})
	go func() { _ = cmd.Wait(); logf.Close(); close(exited) }()
	t.Cleanup(func() {
		_ = cmd.Process.Kill() // nothing in it needs a graceful end
		<-exited
		if t.Failed() {
			b, _ := os.ReadFile(logPath)
			const tail = 8 << 10
			if len(b) > tail {
				b = b[len(b)-tail:]
			}
			t.Logf("relay binary, last of its log:\n%s", b)
		}
	})

	deadline := time.Now().Add(60 * time.Second)
	for {
		b, _ := os.ReadFile(logPath)
		if m := reBinaryRelayPorts.FindSubmatch(b); m != nil {
			return []authTestRelay{
				{name: "quic (binary)", url: fmt.Sprintf("https://127.0.0.1:%s", m[2])},
				{name: "webtransport (binary)", url: fmt.Sprintf("https://127.0.0.1:%s", m[1]), webTransport: true},
			}
		}
		select {
		case <-exited:
			t.Fatalf("the relay binary exited early:\n%s", b)
		default:
		}
		if time.Now().After(deadline) {
			t.Fatalf("the relay binary did not start within 60s:\n%s", b)
		}
		time.Sleep(50 * time.Millisecond)
	}
}

// TestAdmissionFloodRelayBinary (🎯T97.16): the flood of
// TestAdmissionFlood against the built relay binary, as it ships (its
// limits, its Retry address validation, its tunnel-less listeners). 24
// strangers who know the backend's instance ID flood it with silent
// connects, garbage and well-formed message 1s from unpaired keys, on
// both transports, while a paired client connects. The bound: the paired
// client has a session within floodBound, and no stranger reaches a
// parked listen. It runs without -short, as its own step of `make
// bullseye` (make flood) and of the CI job that runs it.
func TestAdmissionFloodRelayBinary(t *testing.T) {
	if testing.Short() {
		t.Skip("builds and floods the relay binary")
	}
	// Every connection comes from 127.0.0.1: lift the per-source ceiling
	// (TestAdmissionPerSourceLimit covers it) to exercise admission alone.
	relays := startRelayBinary(t, "-first-message-timeout", "500ms", "-max-per-source", "4096")
	runAdmissionFlood(t, relays)
}
