// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"context"
	"crypto/ecdsa"
	"crypto/elliptic"
	"crypto/rand"
	"crypto/sha256"
	"crypto/subtle"
	"crypto/tls"
	"crypto/x509"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"log/slog"
	"math/big"
	"net"
	"sync"
	"time"

	"github.com/marcelocantos/pigeon/qr"
	"github.com/quic-go/quic-go"
)

// lanControlStreamName is the reserved sub-stream the backend opens to
// advertise a LAN offer after activation (🎯T48). The NUL prefix keeps
// it out of the application name space (apps use plain names like "chat").
const lanControlStreamName = "\x00pigeon.lan"

const (
	// lanVerifyTimeout bounds an accepted LAN connection from accept to
	// a matched challenge. It equals lanUpgradeTimeout: a verify that
	// arrives later finds no pending entry anyway.
	lanVerifyTimeout = lanUpgradeTimeout
	// lanMaxVerifySize caps the verify message. A 32-byte challenge and
	// an instance ID encode to under 200 bytes of JSON.
	lanMaxVerifySize = 1024
	// lanMaxUnverified caps the connections that have been accepted but
	// have not yet matched a challenge. Further ones are closed on
	// accept; the client they belonged to stays on the relay.
	lanMaxUnverified = 32
)

// LANServer is a local QUIC listener that accepts direct connections
// from clients on the same LAN. It is the local counterpart of the
// relay server — same protocol, no relay in between.
//
// The backend creates a LANServer at startup and passes it via
// RegisterArgs.LAN. After each client activates, the Session advertises
// the LAN address over an encrypted control stream. A client that set
// ConnectArgs.PreferLAN dials the backend directly, verifies via
// challenge/response, and the Session transparently swaps its transport
// to the direct path.
//
// Usage:
//
//	lan, _ := pigeon.NewLANServer("", nil) // random port, self-signed cert
//	defer lan.Close()
//
//	listener, _, _ := pigeon.Register(ctx, &pigeon.RegisterArgs{
//	    Identity: id, Pairing: resolve, Relay: relayURL, LAN: lan,
//	})
type LANServer struct {
	listener *quic.Listener
	tr       *quic.Transport
	conn     *net.UDPConn
	addr     string // "ip:port" on the LAN
	certHash []byte // SHA-256 of DER cert for browser serverCertificateHashes
	mu       sync.Mutex
	conns    map[string]*pendingLAN // pending key → challenge + callback

	verifyTimeout time.Duration
	unverified    gauge
}

// pendingLAN tracks a client that should connect via LAN.
type pendingLAN struct {
	challenge []byte
	onVerify  func(stream io.ReadWriteCloser, conn *quic.Conn) bool
}

// NewLANServer creates a LAN QUIC listener. The addr parameter
// specifies the listen address (e.g., ":0" for a random port,
// "127.0.0.1:44333" for a fixed address). If addr is empty, ":0"
// is used. If tlsConfig is nil, a self-signed certificate is generated.
func NewLANServer(addr string, tlsConfig *tls.Config) (*LANServer, error) {
	return newLANServer(addr, tlsConfig, lanVerifyTimeout)
}

// newLANServer is NewLANServer with the verify budget given, so a test
// can shorten or lengthen it.
func newLANServer(addr string, tlsConfig *tls.Config, verifyTimeout time.Duration) (*LANServer, error) {
	if addr == "" {
		addr = ":0"
	}

	if tlsConfig == nil {
		cert, err := generateSelfSigned()
		if err != nil {
			return nil, fmt.Errorf("generate LAN cert: %w", err)
		}
		tlsConfig = &tls.Config{
			Certificates: []tls.Certificate{cert},
			NextProtos:   []string{"pigeon-lan"},
		}
	} else {
		tlsConfig = tlsConfig.Clone()
		tlsConfig.NextProtos = []string{"pigeon-lan"}
	}

	udpAddr, err := net.ResolveUDPAddr("udp", addr)
	if err != nil {
		return nil, fmt.Errorf("LAN listen: %w", err)
	}
	conn, err := net.ListenUDP("udp", udpAddr)
	if err != nil {
		return nil, fmt.Errorf("LAN listen: %w", err)
	}
	// As on the relay (🎯T97.7): a source address is validated with a
	// Retry before the listener does any handshake work or keeps any
	// state for it, so a spoofed source can neither load it nor make it
	// amplify traffic.
	tr := &quic.Transport{Conn: conn, VerifySourceAddress: validateEverySource}
	listener, err := tr.Listen(tlsConfig, &quic.Config{
		EnableDatagrams:      true,
		MaxIdleTimeout:       60 * time.Second,
		KeepAlivePeriod:      10 * time.Second,
		HandshakeIdleTimeout: 30 * time.Second,
	})
	if err != nil {
		_ = conn.Close()
		return nil, fmt.Errorf("LAN listen: %w", err)
	}

	// Determine the advertised address. If the listen address doesn't
	// specify a host (e.g., ":0" or ":44333"), use the LAN IP.
	listenAddr := listener.Addr().(*net.UDPAddr)
	host := listenAddr.IP.String()
	if listenAddr.IP.IsUnspecified() {
		host = qr.LanIP()
	}
	advertised := fmt.Sprintf("%s:%d", host, listenAddr.Port)

	// Compute cert hash for browser serverCertificateHashes.
	var certHash []byte
	if len(tlsConfig.Certificates) > 0 && len(tlsConfig.Certificates[0].Certificate) > 0 {
		h := sha256.Sum256(tlsConfig.Certificates[0].Certificate[0])
		certHash = h[:]
	}

	s := &LANServer{
		listener: listener,
		tr:       tr,
		conn:     conn,
		addr:     advertised,
		certHash: certHash,
		conns:    make(map[string]*pendingLAN),

		verifyTimeout: verifyTimeout,
	}

	go s.acceptLoop()

	slog.Info("LAN server started", "addr", advertised)
	return s, nil
}

// Addr returns the LAN address (ip:port) that clients should dial.
func (s *LANServer) Addr() string { return s.addr }

// CertHash returns the SHA-256 hash of the LAN server's DER-encoded
// certificate. Browser clients pass this in serverCertificateHashes
// when connecting via WebTransport.
func (s *LANServer) CertHash() []byte { return s.certHash }

// Close stops the LAN server.
func (s *LANServer) Close() error {
	err := s.listener.Close()
	_ = s.tr.Close()
	if cerr := s.conn.Close(); cerr != nil && err == nil && !errors.Is(cerr, net.ErrClosed) {
		err = cerr
	}
	return err
}

// RegisterPending records a challenge for a pending LAN upgrade keyed by
// id (typically the client's stable InstanceID). When a dialer presents a
// matching lanVerify, onVerify runs with the handshake stream and the
// established QUIC connection, before the dialer is told "ok". It
// returns whether it took the connection: the server writes "ok" only
// if it did, and closes the connection if it did not. The dialer
// therefore learns of success only once the session is on the
// connection, and may leave its relay carrier at once.
func (s *LANServer) RegisterPending(id string, challenge []byte, onVerify func(stream io.ReadWriteCloser, conn *quic.Conn) bool) {
	if s == nil || id == "" {
		return
	}
	s.mu.Lock()
	s.conns[id] = &pendingLAN{
		challenge: append([]byte(nil), challenge...),
		onVerify:  onVerify,
	}
	s.mu.Unlock()
}

// UnregisterPending drops a pending entry (e.g. on offer timeout).
func (s *LANServer) UnregisterPending(id string) {
	if s == nil {
		return
	}
	s.mu.Lock()
	delete(s.conns, id)
	s.mu.Unlock()
}

// acceptLoop accepts incoming LAN connections and verifies them. At most
// lanMaxUnverified are being verified at once.
func (s *LANServer) acceptLoop() {
	for {
		conn, err := s.listener.Accept(context.Background())
		if err != nil {
			return
		}
		if !s.unverified.take(lanMaxUnverified) {
			slog.Warn("LAN: too many unverified connections", "remote", conn.RemoteAddr().String())
			conn.CloseWithError(1, "busy")
			continue
		}
		go s.handleConn(conn)
	}
}

// handleConn verifies one accepted connection, which holds a slot in
// s.unverified until it is verified or closed. The peer has
// s.verifyTimeout, from accept, to open a stream, send a verify message
// of at most lanMaxVerifySize bytes and take the confirmation.
func (s *LANServer) handleConn(conn *quic.Conn) {
	release := sync.OnceFunc(s.unverified.release)
	defer release()

	ctx, cancel := context.WithTimeout(context.Background(), s.verifyTimeout)
	defer cancel()

	stream, err := conn.AcceptStream(ctx)
	if err != nil {
		conn.CloseWithError(1, "no stream")
		return
	}

	data, err := readGreeting(ctx, stream, lanMaxVerifySize)
	if err != nil {
		conn.CloseWithError(1, "read verify failed")
		return
	}

	var verify lanVerify
	if err := json.Unmarshal(data, &verify); err != nil {
		conn.CloseWithError(1, "bad verify")
		return
	}

	// Look up the pending connection by client identity key, and consume
	// it only when the challenge matches: a dialer with a wrong challenge
	// must not cancel the real client's pending upgrade.
	s.mu.Lock()
	pending, ok := s.conns[verify.InstanceID]
	match := ok && challengeEqual(pending.challenge, verify.Challenge)
	if match {
		delete(s.conns, verify.InstanceID)
	}
	s.mu.Unlock()

	if !match {
		conn.CloseWithError(1, "")
		return
	}

	// The session takes the connection first, and "ok" is written second
	// (🎯T97.18). In the other order the client could act on "ok" (swap,
	// then close its relay carrier) while the session was still on the
	// relay, and the session would read the end of its carrier as loss.
	if pending.onVerify != nil && !pending.onVerify(stream, conn) {
		conn.CloseWithError(1, "")
		return
	}

	// Send confirmation, inside the same budget. If it cannot be written
	// the connection is dead, and the session that took it reports that.
	if deadline, ok := ctx.Deadline(); ok {
		_ = stream.SetWriteDeadline(deadline)
	}
	if err := writeMessage(stream, []byte("ok")); err != nil {
		conn.CloseWithError(1, "write confirm failed")
		return
	}
	_ = stream.SetWriteDeadline(time.Time{})

	slog.Info("LAN connection verified", "peer", verify.InstanceID)
	release()
}

// --- lanOffer / lanVerify wire types ---

// lanOffer is sent on the LAN library stream (sealed by the record
// layer) to advertise the LAN server address. CertHash pins the LAN
// server's certificate: the client refuses a server whose certificate
// does not hash to it.
type lanOffer struct {
	Addr      string `json:"addr"`
	Challenge []byte `json:"challenge"`
	CertHash  []byte `json:"cert_hash,omitempty"` // SHA-256 of DER cert for serverCertificateHashes
}

// lanVerify is sent on the direct LAN connection to prove identity.
// InstanceID is the client's stable identifier (the key used with
// RegisterPending on the backend).
type lanVerify struct {
	Challenge  []byte `json:"challenge"`
	InstanceID string `json:"instance_id"`
}

// --- Helpers ---

func challengeEqual(a, b []byte) bool {
	if len(a) != len(b) {
		return false
	}
	return subtle.ConstantTimeCompare(a, b) == 1
}

func generateSelfSigned() (tls.Certificate, error) {
	key, err := ecdsa.GenerateKey(elliptic.P256(), rand.Reader)
	if err != nil {
		return tls.Certificate{}, err
	}

	notBefore := time.Now().Add(-time.Hour)
	template := &x509.Certificate{
		SerialNumber: big.NewInt(1),
		NotBefore:    notBefore,
		// 14 days from NotBefore — Chromium's serverCertificateHashes
		// requires validity ≤ 14 days measured from NotBefore.
		NotAfter:    notBefore.Add(14 * 24 * time.Hour),
		KeyUsage:    x509.KeyUsageDigitalSignature,
		ExtKeyUsage: []x509.ExtKeyUsage{x509.ExtKeyUsageServerAuth},
		IPAddresses: []net.IP{net.IPv4(127, 0, 0, 1), net.IPv6loopback},
		DNSNames:    []string{"localhost"},
	}

	certDER, err := x509.CreateCertificate(rand.Reader, template, template, &key.PublicKey, key)
	if err != nil {
		return tls.Certificate{}, err
	}

	return tls.Certificate{
		Certificate: [][]byte{certDER},
		PrivateKey:  key,
	}, nil
}
