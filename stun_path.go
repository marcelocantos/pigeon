// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"context"
	"crypto/tls"
	"encoding/json"
	"fmt"
	"io"
	"net"
	"sync"
	"time"

	"github.com/quic-go/quic-go"
)

const pigeonDirectALPN = "pigeon-direct"

var directQUICConfig = &quic.Config{
	EnableDatagrams:      true,
	MaxIdleTimeout:       60 * time.Second,
	KeepAlivePeriod:      10 * time.Second,
	HandshakeIdleTimeout: 2 * time.Second,
}

// candidateDialTimeout bounds one candidate-pair dial (host then srflx).
const candidateDialTimeout = 2 * time.Second

// candidatesControlStreamName is the reserved relay stream that carries
// the `candidates` advertisement (backend → client). pair_check /
// pair_check_ack then run on the candidate-pair pipe itself.
const candidatesControlStreamName = "\x00pigeon.candidates"

type candidatesOffer struct {
	Challenge []byte          `json:"challenge"`
	Set       []candidateWire `json:"set"`
}

type candidateWire struct {
	Kind     string `json:"kind"`
	Addr     string `json:"addr"`
	Priority int    `json:"priority"`
	CandID   string `json:"cand_id"`
}

type pairCheckPayload struct {
	Challenge  []byte `json:"challenge"`
	InstanceID string `json:"instance_id"`
	PairID     string `json:"pair_id"`
}

func toWireCandidates(cands []Candidate) []candidateWire {
	out := make([]candidateWire, len(cands))
	for i, c := range cands {
		out[i] = candidateWire{Kind: c.Kind, Addr: c.Addr, Priority: c.Priority, CandID: c.CandId}
	}
	return out
}

func fromWireCandidates(ws []candidateWire) []Candidate {
	out := make([]Candidate, len(ws))
	for i, w := range ws {
		out[i] = Candidate{Kind: w.Kind, Addr: w.Addr, Priority: w.Priority, CandId: w.CandID}
	}
	return out
}

// directPath is a UDP socket that first gathers STUN-reflexive
// candidates, then hosts (or dials) the srflx QUIC path. STUN and QUIC
// share the socket so the NAT mapping stays valid.
type directPath struct {
	conn     net.PacketConn
	tr       *quic.Transport
	ln       *quic.Listener
	tls      *tls.Config
	ownsConn bool

	mu      sync.Mutex
	pending *pendingPair
}

type pendingPair struct {
	challenge []byte
	onVerify  func(*transport)
}

func listenDirectPath(conn net.PacketConn, tlsConfig *tls.Config) (*directPath, error) {
	owns := false
	if conn == nil {
		c, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4zero, Port: 0})
		if err != nil {
			return nil, fmt.Errorf("direct listen: %w", err)
		}
		conn = c
		owns = true
	}
	if tlsConfig == nil {
		cert, err := generateSelfSigned()
		if err != nil {
			if owns {
				_ = conn.Close()
			}
			return nil, fmt.Errorf("direct cert: %w", err)
		}
		tlsConfig = &tls.Config{
			Certificates: []tls.Certificate{cert},
			NextProtos:   []string{pigeonDirectALPN},
		}
	} else {
		tlsConfig = tlsConfig.Clone()
		tlsConfig.NextProtos = []string{pigeonDirectALPN}
	}
	tr := &quic.Transport{Conn: conn}
	ln, err := tr.Listen(tlsConfig, directQUICConfig)
	if err != nil {
		_ = tr.Close()
		if owns {
			_ = conn.Close()
		}
		return nil, fmt.Errorf("direct quic listen: %w", err)
	}
	p := &directPath{conn: conn, tr: tr, ln: ln, tls: tlsConfig, ownsConn: owns}
	go p.acceptLoop()
	return p, nil
}

func (p *directPath) Close() error {
	if p == nil {
		return nil
	}
	var err error
	if p.ln != nil {
		err = p.ln.Close()
	}
	if p.tr != nil {
		if cerr := p.tr.Close(); cerr != nil && err == nil {
			err = cerr
		}
	}
	if p.ownsConn && p.conn != nil {
		if cerr := p.conn.Close(); cerr != nil && err == nil {
			err = cerr
		}
	}
	return err
}

func (p *directPath) registerPending(challenge []byte, onVerify func(*transport)) {
	p.mu.Lock()
	p.pending = &pendingPair{
		challenge: append([]byte(nil), challenge...),
		onVerify:  onVerify,
	}
	p.mu.Unlock()
}

func (p *directPath) unregisterPending() {
	p.mu.Lock()
	p.pending = nil
	p.mu.Unlock()
}

func (p *directPath) acceptLoop() {
	for {
		conn, err := p.ln.Accept(context.Background())
		if err != nil {
			return
		}
		go p.handleConn(conn)
	}
}

func (p *directPath) handleConn(conn *quic.Conn) {
	ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()

	stream, err := conn.AcceptStream(ctx)
	if err != nil {
		conn.CloseWithError(1, "no stream")
		return
	}
	data, err := readMessage(stream)
	if err != nil {
		conn.CloseWithError(1, "read pair_check")
		return
	}
	var check pairCheckPayload
	if err := json.Unmarshal(data, &check); err != nil {
		conn.CloseWithError(1, "bad pair_check")
		return
	}

	p.mu.Lock()
	pending := p.pending
	p.pending = nil
	p.mu.Unlock()
	if pending == nil {
		conn.CloseWithError(1, "no pending pair")
		return
	}
	if !challengeEqual(pending.challenge, check.Challenge) {
		conn.CloseWithError(1, "bad challenge")
		return
	}
	if err := writeMessage(stream, []byte("ok")); err != nil {
		conn.CloseWithError(1, "write pair_check_ack")
		return
	}
	tr := lanTransport(conn, stream, check.InstanceID)
	if pending.onVerify != nil {
		pending.onVerify(tr)
	}
}

func dialDirectCandidate(ctx context.Context, conn net.PacketConn, addr string, check pairCheckPayload, tlsConfig *tls.Config) (*transport, error) {
	if tlsConfig == nil {
		tlsConfig = &tls.Config{
			InsecureSkipVerify: true,
			NextProtos:         []string{pigeonDirectALPN},
		}
	} else {
		tlsConfig = tlsConfig.Clone()
		tlsConfig.NextProtos = []string{pigeonDirectALPN}
	}
	udpAddr, err := net.ResolveUDPAddr("udp", addr)
	if err != nil {
		return nil, fmt.Errorf("resolve candidate: %w", err)
	}
	owns := false
	if conn == nil {
		c, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4zero, Port: 0})
		if err != nil {
			return nil, fmt.Errorf("direct dial listen: %w", err)
		}
		conn = c
		owns = true
	}
	tr := &quic.Transport{Conn: conn}
	qconn, err := tr.Dial(ctx, udpAddr, tlsConfig, directQUICConfig)
	if err != nil {
		_ = tr.Close()
		if owns {
			_ = conn.Close()
		}
		return nil, fmt.Errorf("dial candidate: %w", err)
	}
	stream, err := qconn.OpenStream()
	if err != nil {
		qconn.CloseWithError(1, "open stream")
		_ = tr.Close()
		if owns {
			_ = conn.Close()
		}
		return nil, fmt.Errorf("open pair_check stream: %w", err)
	}
	payload, err := json.Marshal(check)
	if err != nil {
		qconn.CloseWithError(1, "marshal")
		_ = tr.Close()
		if owns {
			_ = conn.Close()
		}
		return nil, err
	}
	if err := writeMessage(stream, payload); err != nil {
		qconn.CloseWithError(1, "write pair_check")
		_ = tr.Close()
		if owns {
			_ = conn.Close()
		}
		return nil, fmt.Errorf("write pair_check: %w", err)
	}
	resp, err := readMessage(stream)
	if err != nil || string(resp) != "ok" {
		qconn.CloseWithError(1, "pair_check rejected")
		_ = tr.Close()
		if owns {
			_ = conn.Close()
		}
		if err != nil {
			return nil, fmt.Errorf("read pair_check_ack: %w", err)
		}
		return nil, fmt.Errorf("pair_check rejected")
	}
	return lanTransport(qconn, stream, check.InstanceID), nil
}

func writeJSONStream(st *Stream, v any) error {
	b, err := json.Marshal(v)
	if err != nil {
		return err
	}
	return st.Send(b)
}

func readJSONStream(ctx context.Context, st *Stream, v any) error {
	raw, err := st.Recv(ctx)
	if err != nil {
		return err
	}
	return json.Unmarshal(raw, v)
}

var _ io.Closer = (*directPath)(nil)
