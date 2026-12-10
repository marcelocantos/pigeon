// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Command pigeon is a relay server supporting both WebTransport (for
// browsers) and raw QUIC (for native clients). Backend instances
// register and receive a unique instance ID. Clients connect by ID
// and all traffic is forwarded bidirectionally (streams and datagrams).
//
// Endpoints (WebTransport HTTP/3, and HTTPS when --domain is set):
//
//	GET /health   — liveness probe ({"status":"ok"})
//	GET /status   — process info (version, commit, uptime)
//	GET /pigeon   — single entry point; the role (register / listen /
//	                connect) is set by the greeting on the primary stream
//
// Raw QUIC (ALPN "pigeon"): connect and send a RelayGreeting whose
// variant selects the role:
//
//	register              — backend control connection (optional token)
//	listen                — backend parks a connection awaiting a client
//	connect:<instance-id> — client connection, bridged to a parked listen
package main

import (
	"bytes"
	"crypto/ecdsa"
	"crypto/elliptic"
	"crypto/rand"
	"crypto/sha256"
	"crypto/tls"
	"crypto/x509"
	"encoding/hex"
	"encoding/pem"
	"errors"
	"flag"
	"fmt"
	"log/slog"
	"math/big"
	"net"
	"net/http"
	"os"
	"os/signal"
	"strings"
	"syscall"
	"time"

	"github.com/caddyserver/certmagic"

	"github.com/marcelocantos/pigeon"
)

// version is set at build time via -ldflags "-X main.version=<version>".
var version = "dev"

// generateSelfSignedCert creates a self-signed TLS certificate for
// development use. Production deployments should provide a real certificate.
// validityDays controls the certificate lifetime; use ≤14 for WebTransport
// serverCertificateHashes compatibility (Chromium's limit). The
// certificate names localhost and the loopback addresses, plus each of
// sans (an IP address or a DNS name), so that a client on another
// machine that trusts it (--cert-out) can verify the address it dials.
func generateSelfSignedCert(validityDays int, sans []string) (tls.Certificate, error) {
	key, err := ecdsa.GenerateKey(elliptic.P256(), rand.Reader)
	if err != nil {
		return tls.Certificate{}, fmt.Errorf("generate key: %w", err)
	}

	serialNumber, _ := rand.Int(rand.Reader, new(big.Int).Lsh(big.NewInt(1), 128))
	notBefore := time.Now().Add(-time.Hour)
	dnsNames := []string{"localhost"}
	ips := []net.IP{net.IPv4(127, 0, 0, 1), net.IPv6loopback}
	for _, san := range sans {
		if ip := net.ParseIP(san); ip != nil {
			ips = append(ips, ip)
		} else {
			dnsNames = append(dnsNames, san)
		}
	}
	template := &x509.Certificate{
		SerialNumber: serialNumber,
		DNSNames:     dnsNames,
		IPAddresses:  ips,
		NotBefore:    notBefore,
		// NotAfter is calculated from NotBefore, not from now, so the validity
		// period is exactly validityDays. This matters for WebTransport's
		// serverCertificateHashes, which requires validity ≤ 14 days.
		NotAfter:    notBefore.Add(time.Duration(validityDays) * 24 * time.Hour),
		KeyUsage:    x509.KeyUsageDigitalSignature,
		ExtKeyUsage: []x509.ExtKeyUsage{x509.ExtKeyUsageServerAuth},
	}

	certDER, err := x509.CreateCertificate(rand.Reader, template, template, &key.PublicKey, key)
	if err != nil {
		return tls.Certificate{}, fmt.Errorf("create certificate: %w", err)
	}

	return tls.Certificate{
		Certificate: [][]byte{certDER},
		PrivateKey:  key,
	}, nil
}

// splitSANs splits a comma-separated --cert-san value, dropping blanks.
func splitSANs(v string) []string {
	var out []string
	for _, f := range strings.Split(v, ",") {
		if f = strings.TrimSpace(f); f != "" {
			out = append(out, f)
		}
	}
	return out
}

// listenUDP binds addr ("host:port"; port 0 picks a free one).
func listenUDP(addr string) (*net.UDPConn, error) {
	udpAddr, err := net.ResolveUDPAddr("udp", addr)
	if err != nil {
		return nil, err
	}
	return net.ListenUDP("udp", udpAddr)
}

// writeCertPEM writes cert's leaf as PEM to path, atomically (a temp
// file renamed into place), so a reader never sees a partial file.
func writeCertPEM(path string, cert tls.Certificate) error {
	if len(cert.Certificate) == 0 {
		return errors.New("no certificate")
	}
	tmp := path + ".tmp"
	data := pem.EncodeToMemory(&pem.Block{Type: "CERTIFICATE", Bytes: cert.Certificate[0]})
	if err := os.WriteFile(tmp, data, 0o644); err != nil {
		return err
	}
	return os.Rename(tmp, path)
}

// certSHA256Hex returns the hex-encoded SHA-256 fingerprint of the first
// certificate in the TLS certificate chain.
func certSHA256Hex(cert tls.Certificate) string {
	if len(cert.Certificate) == 0 {
		return ""
	}
	sum := sha256.Sum256(cert.Certificate[0])
	return hex.EncodeToString(sum[:])
}

func main() {
	// Bridge -ldflags "-X main.version=..." into the library status
	// handler so GET /status and --version agree.
	if version != "" {
		pigeon.Version = version
	}

	showVersion := flag.Bool("version", false, "print version and exit")
	helpAgent := flag.Bool("help-agent", false, "print help and agent guide")
	port := flag.String("port", "", "WebTransport listening port (overrides PORT env var)")
	quicPort := flag.String("quic-port", "", "raw QUIC listening port (overrides QUIC_PORT env var)")
	udpHost := flag.String("udp-host", "", "host the UDP listeners (WebTransport and raw QUIC) bind; overrides PIGEON_UDP_HOST. On Fly.io this must be fly-global-services, or UDP replies leave from the wrong address and are dropped")
	certFile := flag.String("cert", "", "TLS certificate file (PEM)")
	keyFile := flag.String("key", "", "TLS private key file (PEM)")
	domain := flag.String("domain", "", "domain for automatic Let's Encrypt TLS (e.g. carrier-pigeon.fly.dev)")
	acmeEmail := flag.String("acme-email", "", "email for Let's Encrypt account (recommended)")
	lanAddr := flag.String("lan", "", "start a LAN QUIC listener at this address (dev convenience; apps pass NewLANServer via RegisterArgs.LAN)")
	certValidity := flag.Int("cert-validity", 365, "self-signed certificate validity in days (use ≤14 for WebTransport serverCertificateHashes)")
	defLimits := pigeon.DefaultRelayLimits()
	greetingTimeout := flag.Duration("greeting-timeout", defLimits.GreetingTimeout, "time a new connection has to send its greeting")
	firstMessageTimeout := flag.Duration("first-message-timeout", defLimits.FirstMessageTimeout, "time a connecting client has to send handshake message 1 after the admission challenge")
	admitTimeout := flag.Duration("admit-timeout", defLimits.AdmitTimeout, "time a backend has to admit or refuse a connect's message 1")
	maxHandshaking := flag.Int("max-handshaking", defLimits.MaxHandshaking, "connections allowed in the greeting, key-proof or message 1 phase at once")
	maxPerSource := flag.Int("max-per-source", defLimits.MaxPerSource, "unauthenticated connections allowed per source address (IPv4) or /64 (IPv6)")
	maxInstances := flag.Int("max-instances", defLimits.MaxInstances, "registered instances allowed")
	maxListens := flag.Int("max-listens", defLimits.MaxListens, "parked backend listens allowed across all instances")
	maxListensPerInstance := flag.Int("max-listens-per-instance", defLimits.MaxListensPerInstance, "parked backend listens allowed per instance")
	maxWaiters := flag.Int("max-waiters", defLimits.MaxWaiters, "client connects allowed to wait for a listen across all instances")
	maxWaitersPerInstance := flag.Int("max-waiters-per-instance", defLimits.MaxWaitersPerInstance, "client connects allowed to wait for a listen per instance")
	maxBridges := flag.Int("max-bridges", defLimits.MaxBridges, "live client-to-backend bridges allowed")
	certSAN := flag.String("cert-san", "", "comma-separated extra IP addresses / DNS names for the generated self-signed certificate (e.g. the LAN address devices dial)")
	certOut := flag.String("cert-out", "", "write the generated self-signed certificate (PEM) to this file, for clients to trust explicitly")
	tcpTunnelPort := flag.String("tcp-tunnel-port", "", "serve the TCP datagram tunnel (QUIC framed over TCP, for networks that block UDP to the relay) on this port; overrides PIGEON_TCP_TUNNEL_PORT. Empty disables it")
	flag.Parse()

	if *showVersion {
		fmt.Println(pigeon.Version)
		os.Exit(0)
	}

	if *helpAgent {
		var buf bytes.Buffer
		flag.CommandLine.SetOutput(&buf)
		flag.Usage()
		fmt.Print(buf.String())
		fmt.Println(pigeon.AgentGuide)
		os.Exit(0)
	}

	listenPort := *port
	if listenPort == "" {
		listenPort = os.Getenv("PORT")
	}
	if listenPort == "" {
		listenPort = "443"
	}

	listenQUICPort := *quicPort
	if listenQUICPort == "" {
		listenQUICPort = os.Getenv("QUIC_PORT")
	}
	if listenQUICPort == "" {
		listenQUICPort = "4433"
	}

	// PIGEON_TOKEN restricts /register to authorized backends.
	// If unset, registration is open.
	token := os.Getenv("PIGEON_TOKEN")

	slog.SetDefault(slog.New(slog.NewTextHandler(os.Stderr, &slog.HandlerOptions{
		Level: slog.LevelInfo,
	})))

	// Build TLS config from one of three sources:
	// 1. --domain: automatic Let's Encrypt via certmagic
	// 2. --cert/--key: static PEM certificate files
	// 3. Neither: self-signed certificate (development mode)
	var tlsConfig *tls.Config
	var selfSigned *tls.Certificate // the generated development certificate, for --cert-out

	switch {
	case *domain != "":
		// Configure certmagic for automatic Let's Encrypt certificates.
		certmagic.DefaultACME.Agreed = true
		if *acmeEmail != "" {
			certmagic.DefaultACME.Email = *acmeEmail
		}

		cfg := certmagic.NewDefault()
		// A ClientHello with no SNI (a client dialling the relay's IP)
		// or another name gets the domain's certificate rather than a
		// handshake failure, so a verifying client refuses it on the
		// name itself (c/test/csdke2e/tls_live_test.go relies on this).
		cfg.DefaultServerName = *domain
		cfg.FallbackServerName = *domain
		if err := cfg.ManageSync(nil, []string{*domain}); err != nil {
			slog.Warn("failed to provision Let's Encrypt certificate, falling back to self-signed",
				"domain", *domain, "err", err)
			tlsCert, _ := generateSelfSignedCert(*certValidity, splitSANs(*certSAN))
			tlsConfig = &tls.Config{Certificates: []tls.Certificate{tlsCert}}
			slog.Info("using self-signed certificate (Let's Encrypt unavailable)",
				"cert-hash", certSHA256Hex(tlsCert))
		} else {
			tlsConfig = cfg.TLSConfig()
			slog.Info("using Let's Encrypt certificate", "domain", *domain)
		}

	case *certFile != "" && *keyFile != "":
		tlsCert, err := tls.LoadX509KeyPair(*certFile, *keyFile)
		if err != nil {
			slog.Error("failed to load TLS certificate", "err", err)
			os.Exit(1)
		}
		tlsConfig = &tls.Config{
			Certificates: []tls.Certificate{tlsCert},
		}
		slog.Info("loaded TLS certificate", "cert", *certFile)

	default:
		tlsCert, err := generateSelfSignedCert(*certValidity, splitSANs(*certSAN))
		if err != nil {
			slog.Error("failed to generate self-signed certificate", "err", err)
			os.Exit(1)
		}
		tlsConfig = &tls.Config{
			Certificates: []tls.Certificate{tlsCert},
		}
		// Log the cert hash so test harnesses can pin it via serverCertificateHashes.
		slog.Info("generated self-signed TLS certificate (development mode)",
			"cert-hash", certSHA256Hex(tlsCert),
			"cert-validity-days", *certValidity,
		)
		selfSigned = &tlsCert
	}

	auth := pigeon.BearerTokenAuth(token)

	wtAddr := ":" + listenPort
	srv, err := pigeon.NewWebTransportServer(wtAddr, tlsConfig, auth)
	if err != nil {
		slog.Error("failed to create WebTransport server", "err", err)
		os.Exit(1)
	}
	srv.SetLimits(pigeon.RelayLimits{
		GreetingTimeout:       *greetingTimeout,
		FirstMessageTimeout:   *firstMessageTimeout,
		AdmitTimeout:          *admitTimeout,
		MaxGreetingSize:       defLimits.MaxGreetingSize,
		MaxHandshaking:        *maxHandshaking,
		MaxPerSource:          *maxPerSource,
		MaxInstances:          *maxInstances,
		MaxListens:            *maxListens,
		MaxListensPerInstance: *maxListensPerInstance,
		MaxWaiters:            *maxWaiters,
		MaxWaitersPerInstance: *maxWaitersPerInstance,
		MaxBridges:            *maxBridges,
	})

	// Start the raw QUIC server sharing the same hub.
	qAddr := ":" + listenQUICPort
	qsrv := pigeon.NewQUICServer(qAddr, tlsConfig, auth, srv.Hub())
	tunnelSources := &pigeon.TunnelSources{}
	qsrv.Tunnel = tunnelSources
	installTestSeams(srv) // a no-op in every build but the tamper relay (seams_tamper.go)

	// When using certmagic, start a TCP/TLS listener on the same port
	// for ACME TLS-ALPN-01 challenges and HTTPS health checks.
	if *domain != "" {
		healthMux := http.NewServeMux()
		// Shared headers for browser Alt-Svc priming and CORS on
		// diagnostic GETs (/health, /status).
		withDiagHeaders := func(next http.HandlerFunc) http.HandlerFunc {
			return func(w http.ResponseWriter, r *http.Request) {
				w.Header().Set("Alt-Svc", `h3=":443"; ma=86400`)
				w.Header().Set("Access-Control-Allow-Origin", "*")
				w.Header().Set("Access-Control-Allow-Methods", "GET, OPTIONS")
				if r.Method == http.MethodOptions {
					w.WriteHeader(http.StatusNoContent)
					return
				}
				next(w, r)
			}
		}
		healthMux.HandleFunc("/health", withDiagHeaders(pigeon.HandleHealth))
		healthMux.HandleFunc("/status", withDiagHeaders(pigeon.HandleStatus))
		healthMux.HandleFunc("/", withDiagHeaders(func(w http.ResponseWriter, r *http.Request) {
			http.NotFound(w, r)
		}))

		tcpTLS := tlsConfig.Clone()
		tcpTLS.NextProtos = []string{"h2", "http/1.1", "acme-tls/1"}

		tcpListener, err := tls.Listen("tcp", wtAddr, tcpTLS)
		if err != nil {
			slog.Error("failed to start TCP/TLS listener", "err", err)
			os.Exit(1)
		}
		go func() {
			slog.Info("HTTPS listener started", "addr", wtAddr)
			// Timeouts so idle or slow TCP peers cannot hold connections
			// open (audit H6).
			healthSrv := &http.Server{
				Handler:           healthMux,
				ReadHeaderTimeout: 10 * time.Second,
				ReadTimeout:       30 * time.Second,
				WriteTimeout:      30 * time.Second,
				IdleTimeout:       60 * time.Second,
			}
			if err := healthSrv.Serve(tcpListener); err != nil {
				slog.Error("HTTPS listener failed", "err", err)
			}
		}()
	}

	// Bind both UDP ports before announcing anything. The certificate
	// file and the "pigeon starting" line are what a harness waits for,
	// so they appear only once the relay is listening, and name the
	// ports it actually bound (a port of 0 picks a free one, which a
	// harness can use instead of probing for one and racing to reuse it).
	// Fly.io routes UDP only to a socket bound to fly-global-services; a
	// wildcard bind half-works (handshakes and bursts intermittently lost).
	udpBindHost := *udpHost
	if udpBindHost == "" {
		udpBindHost = os.Getenv("PIGEON_UDP_HOST")
	}
	wtConn, err := listenUDP(udpBindHost + wtAddr)
	if err != nil {
		slog.Error("failed to bind the WebTransport port", "addr", wtAddr, "err", err)
		os.Exit(1)
	}
	qConn, err := listenUDP(udpBindHost + qAddr)
	if err != nil {
		slog.Error("failed to bind the raw QUIC port", "addr", qAddr, "err", err)
		os.Exit(1)
	}

	// Native clients verify the relay's certificate by default
	// (🎯T72.2); a development client trusts this one by its PEM.
	if *certOut != "" && selfSigned != nil {
		if err := writeCertPEM(*certOut, *selfSigned); err != nil {
			slog.Error("failed to write the certificate", "path", *certOut, "err", err)
			os.Exit(1)
		}
		slog.Info("wrote the self-signed certificate", "path", *certOut)
	}

	tunnelPort := *tcpTunnelPort
	if tunnelPort == "" {
		tunnelPort = os.Getenv("PIGEON_TCP_TUNNEL_PORT")
	}
	if tunnelPort != "" {
		tln, err := net.Listen("tcp", ":"+tunnelPort)
		if err != nil {
			slog.Error("failed to bind the TCP tunnel port", "port", tunnelPort, "err", err)
			os.Exit(1)
		}
		quicTarget := qConn.LocalAddr().(*net.UDPAddr)
		if quicTarget.IP.IsUnspecified() {
			quicTarget = &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1), Port: quicTarget.Port}
		}
		slog.Info("tcp tunnel listening", "addr", tln.Addr().String(), "quic", quicTarget.String())
		// Each bridge joins two connections; handshaking ones come on top.
		go serveDatagramTunnel(tln, quicTarget, tunnelSources, 2*(*maxBridges)+*maxHandshaking, *maxPerSource)
	}

	// Start raw QUIC server in background.
	go func() {
		slog.Info("raw QUIC server starting", "addr", qConn.LocalAddr().String())
		if err := qsrv.ServeWithTLS(qConn, tlsConfig); err != nil {
			slog.Error("raw QUIC server failed", "err", err)
		}
	}()

	// --lan starts a LAN QUIC listener for operator convenience during
	// local development (e.g. probe a free port / cert-hash). Automatic
	// LAN upgrade is an application concern: backends call NewLANServer
	// and pass it via RegisterArgs.LAN; clients set ConnectArgs.PreferLAN
	// (🎯T48). The relay itself never terminates direct peer traffic.
	if *lanAddr != "" {
		lanSrv, err := pigeon.NewLANServer(*lanAddr, tlsConfig)
		if err != nil {
			slog.Error("failed to start LAN server", "err", err)
			os.Exit(1)
		}
		defer lanSrv.Close()
		attrs := []any{"addr", lanSrv.Addr()}
		if h := lanSrv.CertHash(); len(h) > 0 {
			attrs = append(attrs, "cert-hash", hex.EncodeToString(h))
		}
		slog.Info("LAN server listening (app backends should pass NewLANServer via RegisterArgs.LAN)", attrs...)
	}

	slog.Info("pigeon starting",
		"wt-addr", wtConn.LocalAddr().String(),
		"quic-addr", qConn.LocalAddr().String(),
		"version", pigeon.Version,
		"commit", pigeon.Commit,
	)

	// Start WebTransport server in a goroutine so we can handle signals.
	go func() {
		if err := srv.Serve(wtConn); err != nil {
			slog.Error("pigeon failed", "err", err)
		}
	}()

	// Wait for a termination signal, then shut down gracefully.
	sigCh := make(chan os.Signal, 1)
	signal.Notify(sigCh, syscall.SIGINT, syscall.SIGTERM)
	<-sigCh
	slog.Info("shutting down")
	srv.Close()
	qsrv.Close()
}
