// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build csdke2e

package csdke2e

import (
	"net"
	"os"
	"strings"
	"testing"
)

// liveRelayEnv names the deployed relay (host, QUIC on UDP 443) that
// TestCVerifyLiveRelay dials. `make test-tls-live` sets it; CI's
// tls-live job runs that after each deploy.
const liveRelayEnv = "PIGEON_LIVE_RELAY"

// TestCVerifyLiveRelay checks the platform's own trust store against a
// relay whose certificate a public CA issued, which the local tests
// cannot: they all supply their own CA. On macOS this is the Security
// framework's system roots and host check (tls_trust_apple.c); built
// with -DPIGEON_TLS_TRUST_OPENSSL, the OpenSSL bundle search.
//
//   - Dialled by its name, the relay verifies: no certificate error.
//   - Dialled by its IP address, the same certificate (the relay serves
//     it to any ClientHello, cmd/pigeon --domain) is refused: it names
//     no IP address.
//   - Dialled under another name that resolves to the same address
//     (sslip.io), it is refused: wrong host.
func TestCVerifyLiveRelay(t *testing.T) {
	host := os.Getenv(liveRelayEnv)
	if host == "" {
		t.Skipf("%s not set (run `make test-tls-live`)", liveRelayEnv)
	}
	const port = "4433"

	// The register dial completes (handshake, greeting, the relay's
	// ack) only if the certificate verified.
	if err := dialC(host, port, roleRegister, "", "", "", false); err != nil {
		t.Fatalf("dial %s with the platform's roots: %v", host, err)
	}

	addrs, err := net.LookupIP(host)
	if err != nil {
		t.Fatalf("resolve %s: %v", host, err)
	}
	var ip net.IP
	for _, a := range addrs {
		if v4 := a.To4(); v4 != nil {
			ip = v4
			break
		}
	}
	if ip == nil {
		t.Fatalf("%s has no IPv4 address: %v", host, addrs)
	}

	err = dialC(ip.String(), port, roleRegister, "", "", "", false)
	if err == nil || !strings.Contains(err.Error(), verifyFailed) || !strings.Contains(err.Error(), "IP address mismatch") {
		t.Fatalf("dial %s (the relay's IP): got %v, want %q (IP address mismatch)", ip, err, verifyFailed)
	}

	other := strings.ReplaceAll(ip.String(), ".", "-") + ".sslip.io"
	err = dialC(other, port, roleRegister, "", "", "", false)
	if err == nil || !strings.Contains(err.Error(), verifyFailed) || !strings.Contains(err.Error(), "hostname mismatch") {
		t.Fatalf("dial %s (same address, another name): got %v, want %q (hostname mismatch)", other, err, verifyFailed)
	}
}
