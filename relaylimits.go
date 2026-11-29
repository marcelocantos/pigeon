// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"context"
	"encoding/binary"
	"errors"
	"fmt"
	"io"
	"sync/atomic"
	"time"
)

// RelayLimits bounds what peers can hold on a relay. A peer that has not
// yet sent its greeting is unauthenticated, so the greeting phase has a
// deadline, a size cap and a ceiling on how many connections may be in it
// at once. After the greeting, instances, parked listens, waiting connects
// and bridges each have a ceiling; a request beyond one is refused rather
// than queued.
//
// A zero field takes its default (see DefaultRelayLimits).
type RelayLimits struct {
	// GreetingTimeout bounds the time from accepting a connection to
	// reading its complete greeting.
	GreetingTimeout time.Duration
	// FirstMessageTimeout bounds the time from matching a client to a
	// listen to the client's first primary-stream message (handshake
	// message 1). The backend's handshake deadline starts at that first
	// byte, so without this a client that connects and stays silent
	// would hold the backend's listen indefinitely.
	FirstMessageTimeout time.Duration
	// MaxGreetingSize caps the greeting frame in bytes.
	MaxGreetingSize int
	// MaxHandshaking caps connections that are still in the greeting or
	// in the relay's key-proof challenge.
	MaxHandshaking int
	// MaxInstances caps registered instances.
	MaxInstances int
	// MaxListens caps parked listens across all instances, and
	// MaxListensPerInstance caps them for one instance. A parked listen
	// counts from its park until a client takes it or it is dropped.
	MaxListens            int
	MaxListensPerInstance int
	// MaxWaiters caps connects waiting for a parked listen across all
	// instances, and MaxWaitersPerInstance caps them for one instance.
	MaxWaiters            int
	MaxWaitersPerInstance int
	// MaxBridges caps admitted connects: a connect holds a slot from
	// passing its instance-ID and admission checks, through any wait for
	// a listen, to the end of its bridge.
	MaxBridges int
}

// DefaultRelayLimits returns the limits a relay uses for zero fields.
// They are sized for a small relay machine (256 MB).
func DefaultRelayLimits() RelayLimits {
	return RelayLimits{
		GreetingTimeout:       10 * time.Second,
		FirstMessageTimeout:   10 * time.Second,
		MaxGreetingSize:       4096,
		MaxHandshaking:        256,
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
