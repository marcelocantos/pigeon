// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"context"
	"encoding/binary"
	"errors"
	"fmt"
	"io"
	"net"
	"sync"
	"sync/atomic"
	"time"
)

// RelayLimits bounds what peers can hold on a relay. A peer that has not
// yet sent its greeting is unauthenticated, so the greeting phase has a
// deadline, a size cap and a ceiling on how many connections may be in it
// at once, overall and per source. A connect stays unauthenticated until
// the backend admits its message 1 (docs/protocol-v2.md section 5.5).
// After that, instances, parked listens, admit requests, waiting connects
// and bridges each have a ceiling; a request beyond one is refused rather
// than queued.
//
// A zero field takes its default (see DefaultRelayLimits).
type RelayLimits struct {
	// GreetingTimeout bounds the time from accepting a connection to
	// reading its complete greeting.
	GreetingTimeout time.Duration
	// FirstMessageTimeout bounds the time from the relay's admission
	// challenge to the client's handshake message 1 (docs/protocol-v2.md
	// section 5.5). No listen is touched while the relay waits.
	FirstMessageTimeout time.Duration
	// AdmitTimeout bounds the time from sending an admit request to the
	// backend to reading its verdict; on expiry the connect is refused.
	AdmitTimeout time.Duration
	// MaxGreetingSize caps the greeting frame in bytes.
	MaxGreetingSize int
	// MaxHandshaking caps connections that are still in the greeting,
	// the relay's key-proof challenge or waiting for message 1 after the
	// admission challenge.
	MaxHandshaking int
	// MaxPerSource caps the connections from one source (an IPv4
	// address, or an IPv6 /64) that are not yet authenticated: in the
	// greeting, the key proof, or a connect's admission (from the
	// challenge to the backend's verdict).
	MaxPerSource int
	// MaxInstances caps registered instances.
	MaxInstances int
	// MaxListens caps parked listens across all instances, and
	// MaxListensPerInstance caps them for one instance. A parked listen
	// counts from its park until a client takes it or it is dropped.
	MaxListens            int
	MaxListensPerInstance int
	// MaxWaiters caps connects waiting for a parked listen across all
	// instances, and MaxWaitersPerInstance caps them for one instance.
	// The same two ceilings bound admit requests waiting for a backend's
	// verdict, counted separately.
	MaxWaiters            int
	MaxWaitersPerInstance int
	// MaxBridges caps admitted connects: a connect holds a slot from the
	// backend's accept verdict, through any wait for a listen, to the
	// end of its bridge.
	MaxBridges int
}

// DefaultRelayLimits returns the limits a relay uses for zero fields.
// They are sized for a small relay machine (256 MB).
func DefaultRelayLimits() RelayLimits {
	return RelayLimits{
		GreetingTimeout:       10 * time.Second,
		FirstMessageTimeout:   10 * time.Second,
		AdmitTimeout:          5 * time.Second,
		MaxGreetingSize:       4096,
		MaxHandshaking:        256,
		MaxPerSource:          16,
		MaxInstances:          1024,
		MaxListens:            4096,
		MaxListensPerInstance: 4 * listenPoolSize,
		MaxWaiters:            1024,
		MaxWaitersPerInstance: 64,
		MaxBridges:            1024,
	}
}

// withDefaults fills zero fields from DefaultRelayLimits.
func (l RelayLimits) withDefaults() RelayLimits {
	d := DefaultRelayLimits()
	if l.GreetingTimeout <= 0 {
		l.GreetingTimeout = d.GreetingTimeout
	}
	if l.FirstMessageTimeout <= 0 {
		l.FirstMessageTimeout = d.FirstMessageTimeout
	}
	if l.AdmitTimeout <= 0 {
		l.AdmitTimeout = d.AdmitTimeout
	}
	if l.MaxPerSource <= 0 {
		l.MaxPerSource = d.MaxPerSource
	}
	if l.MaxGreetingSize <= 0 {
		l.MaxGreetingSize = d.MaxGreetingSize
	}
	if l.MaxHandshaking <= 0 {
		l.MaxHandshaking = d.MaxHandshaking
	}
	if l.MaxInstances <= 0 {
		l.MaxInstances = d.MaxInstances
	}
	if l.MaxListens <= 0 {
		l.MaxListens = d.MaxListens
	}
	if l.MaxListensPerInstance <= 0 {
		l.MaxListensPerInstance = d.MaxListensPerInstance
	}
	if l.MaxWaiters <= 0 {
		l.MaxWaiters = d.MaxWaiters
	}
	if l.MaxWaitersPerInstance <= 0 {
		l.MaxWaitersPerInstance = d.MaxWaitersPerInstance
	}
	if l.MaxBridges <= 0 {
		l.MaxBridges = d.MaxBridges
	}
	return l
}

// errRelayBusy is the refusal for a request beyond a RelayLimits ceiling.
var errRelayBusy = errors.New("relay at capacity")

// gauge counts holders of a bounded resource.
type gauge struct{ n atomic.Int64 }

// take claims one slot if fewer than max are held.
func (g *gauge) take(max int) bool {
	if g.n.Add(1) > int64(max) {
		g.n.Add(-1)
		return false
	}
	return true
}

func (g *gauge) release() { g.n.Add(-1) }

// maxInstanceIDLen bounds an instance ID on every role and transport.
// Key-derived IDs are 22 characters and relay-assigned ones 32.
const maxInstanceIDLen = 64

// validInstanceID reports whether id is 1 to maxInstanceIDLen characters
// of the base64url alphabet, which covers both key-derived (base64url)
// and relay-assigned (hex) IDs.
func validInstanceID(id string) bool {
	if len(id) == 0 || len(id) > maxInstanceIDLen {
		return false
	}
	for i := 0; i < len(id); i++ {
		c := id[i]
		switch {
		case 'a' <= c && c <= 'z', 'A' <= c && c <= 'Z', '0' <= c && c <= '9', c == '-', c == '_':
		default:
			return false
		}
	}
	return true
}

// deadlineReader is a stream whose reads can be bounded in time.
type deadlineReader interface {
	io.Reader
	SetReadDeadline(time.Time) error
}

// sourceKey names the source a per-source limit counts: the IPv4
// address, or the /64 of an IPv6 address. "" for an address it cannot
// parse, which then shares one slot pool.
func sourceKey(addr net.Addr) string {
	switch a := addr.(type) {
	case *net.UDPAddr:
		return sourceKeyIP(a.IP)
	case *net.TCPAddr:
		return sourceKeyIP(a.IP)
	case nil:
		return ""
	}
	return sourceKeyHostPort(addr.String())
}

// sourceKeyHostPort is sourceKey for a "host:port" string (an HTTP
// request's RemoteAddr).
func sourceKeyHostPort(hostPort string) string {
	host, _, err := net.SplitHostPort(hostPort)
	if err != nil {
		return ""
	}
	return sourceKeyIP(net.ParseIP(host))
}

func sourceKeyIP(ip net.IP) string {
	if ip4 := ip.To4(); ip4 != nil {
		return ip4.String()
	}
	if ip16 := ip.To16(); ip16 != nil {
		return ip16.Mask(net.CIDRMask(64, 128)).String() + "/64"
	}
	return ""
}

// sourceGauges counts unauthenticated connections per source.
type sourceGauges struct {
	mu sync.Mutex
	n  map[string]int
}

// take claims one slot for key if fewer than max are held, and returns
// its release (idempotent), or nil when the source is at its ceiling.
func (g *sourceGauges) take(key string, max int) func() {
	g.mu.Lock()
	defer g.mu.Unlock()
	if g.n == nil {
		g.n = make(map[string]int)
	}
	if g.n[key] >= max {
		return nil
	}
	g.n[key]++
	var once sync.Once
	return func() {
		once.Do(func() {
			g.mu.Lock()
			defer g.mu.Unlock()
			if g.n[key]--; g.n[key] <= 0 {
				delete(g.n, key)
			}
		})
	}
}

// readGreeting reads the length-prefixed greeting from the primary stream
// with the greeting deadline and size cap, then clears the deadline for
// the rest of the stream's life.
func readGreeting(ctx context.Context, stream deadlineReader, maxSize int) ([]byte, error) {
	if deadline, ok := ctx.Deadline(); ok {
		_ = stream.SetReadDeadline(deadline)
		defer stream.SetReadDeadline(time.Time{})
	}
	var hdr [4]byte
	if _, err := io.ReadFull(stream, hdr[:]); err != nil {
		return nil, err
	}
	length := binary.BigEndian.Uint32(hdr[:])
	if length > uint32(maxSize) {
		return nil, fmt.Errorf("greeting too large: %d > %d", length, maxSize)
	}
	buf := make([]byte, length)
	if _, err := io.ReadFull(stream, buf); err != nil {
		return nil, err
	}
	return buf, nil
}
