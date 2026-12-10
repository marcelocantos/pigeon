// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Package faultproxy provides a transparent UDP proxy that injects
// network faults between a QUIC client and server. It forwards packets
// bidirectionally while applying configurable latency, jitter, packet
// loss, reordering, corruption, and bandwidth throttling.
//
// Usage:
//
//	proxy, _ := faultproxy.New(relayAddr, &faultproxy.Profile{
//	    Latency:    50 * time.Millisecond,
//	    Jitter:     20 * time.Millisecond,
//	    PacketLoss: 0.05,
//	})
//	defer proxy.Close()
//	// Connect to proxy.Addr() instead of the relay.
//	// A nil profile is passthrough (zero faults).
package faultproxy

import (
	"math/rand/v2"
	"net"
	"sync"
	"sync/atomic"
	"time"
)

// Action tells the proxy what to do with a packet.
type Action int

const (
	// Forward delivers the packet normally (subject to other faults).
	Forward Action = iota
	// Drop silently discards the packet.
	Drop
)

// Profile configures the fault injection behaviour.
type Profile struct {
	// Latency adds a fixed delay to every packet.
	Latency time.Duration
	// Jitter adds uniform random delay in [-Jitter, +Jitter] on top of Latency.
	Jitter time.Duration
	// PacketLoss is the probability [0,1] that a packet is silently dropped.
	PacketLoss float64
	// Reorder is the probability [0,1] that a packet is delayed by an
	// extra 0-3× Latency, causing it to arrive out of order.
	Reorder float64
	// Duplicate is the probability [0,1] that a packet is delivered twice
	// (the copy a little after the original).
	Duplicate float64
	// ReorderDelay is the longest extra delay a reordered packet gets
	// when Latency is zero (default 20ms; with a Latency, 3× Latency).
	ReorderDelay time.Duration
	// Seed, when non-zero, makes every random choice of the proxy
	// (loss, duplication, reordering, jitter, corruption) come from one
	// seeded generator, so a run can be repeated. A seeded run is still
	// subject to goroutine timing; the choices, in packet order, repeat.
	Seed int64
	// Corrupt is the probability [0,1] that a random byte in the packet
	// is flipped. The packet is still delivered (QUIC will reject it).
	Corrupt float64
	// BandwidthBytesPerSec limits throughput. 0 means unlimited.
	BandwidthBytesPerSec int
	// BlackholeDuration, if set, periodically drops all packets for this
	// duration. Combined with BlackholeInterval to simulate connectivity
	// gaps.
	BlackholeDuration time.Duration
	// BlackholeInterval is the time between blackhole periods.
	BlackholeInterval time.Duration
	// DropAfter drops all packets after the first N have been forwarded.
	// 0 means disabled. The count is global (both directions).
	DropAfter int
	// DropWindowStart and DropWindowEnd define a range of packet numbers
	// [Start, End) that are dropped. Packets outside the window pass
	// normally. 0,0 means disabled.
	DropWindowStart int
	DropWindowEnd   int
	// PacketHook, if set, is called for every packet before other fault
	// processing. It receives the packet number (1-based) and the raw
	// UDP payload. Return Drop to discard, Forward to continue with
	// normal fault processing.
	PacketHook func(pktNum int, data []byte) Action
}

// Stats tracks proxy traffic counters.
type Stats struct {
	PacketsForwarded  atomic.Int64
	PacketsDropped    atomic.Int64
	PacketsCorrupted  atomic.Int64
	PacketsReordered  atomic.Int64
	PacketsDuplicated atomic.Int64
	BytesForwarded    atomic.Int64
}

// Proxy is a transparent UDP fault-injection proxy.
type Proxy struct {
	conn       *net.UDPConn // listens for client packets
	target     *net.UDPAddr // the real relay
	profile    Profile
	stats      Stats
	pktCount   atomic.Int64 // global packet counter (both directions)
	done       chan struct{}
	wg         sync.WaitGroup
	mu         sync.Mutex
	clients    map[string]*net.UDPConn // client addr -> upstream conn
	throttle   *throttle
	blackholed atomic.Bool

	rngMu sync.Mutex
	rng   *rand.Rand // nil: the global generator
}

// float, intN and int64N draw from the proxy's seeded generator, or the
// global one when the profile has no seed.
func (p *Proxy) float() float64 {
	p.rngMu.Lock()
	defer p.rngMu.Unlock()
	if p.rng != nil {
		return p.rng.Float64()
	}
	return rand.Float64()
}

func (p *Proxy) intN(n int) int {
	p.rngMu.Lock()
	defer p.rngMu.Unlock()
	if p.rng != nil {
		return p.rng.IntN(n)
	}
	return rand.IntN(n)
}

func (p *Proxy) int64N(n int64) int64 {
	p.rngMu.Lock()
	defer p.rngMu.Unlock()
	if p.rng != nil {
		return p.rng.Int64N(n)
	}
	return rand.Int64N(n)
}

// New creates and starts a fault-injection proxy that forwards UDP
// packets to target. The proxy listens on a random local port.
// A nil profile is passthrough (zero faults).
func New(target string, profile *Profile) (*Proxy, error) {
	targetAddr, err := net.ResolveUDPAddr("udp", target)
	if err != nil {
		return nil, err
	}

	conn, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1)})
	if err != nil {
		return nil, err
	}

	var pProfile Profile
	if profile != nil {
		pProfile = *profile
	}

	p := &Proxy{
		conn:    conn,
		target:  targetAddr,
		profile: pProfile,
		done:    make(chan struct{}),
		clients: make(map[string]*net.UDPConn),
	}

	if pProfile.Seed != 0 {
		p.rng = rand.New(rand.NewPCG(uint64(pProfile.Seed), 0x9e3779b97f4a7c15))
	}
	if pProfile.BandwidthBytesPerSec > 0 {
		p.throttle = newThrottle(pProfile.BandwidthBytesPerSec)
	}

	if pProfile.BlackholeInterval > 0 && pProfile.BlackholeDuration > 0 {
		p.wg.Add(1)
		go p.blackholeLoop()
	}

	p.wg.Add(1)
	go p.readLoop()

	return p, nil
}

// Addr returns the proxy's listen address. Pass this to the client
// instead of the real relay address.
func (p *Proxy) Addr() string {
	return p.conn.LocalAddr().String()
}

// GetStats returns a pointer to the live traffic counters.
func (p *Proxy) GetStats() *Stats {
	return &p.stats
}

// PacketCount returns the total number of packets seen (both directions).
func (p *Proxy) PacketCount() int {
	return int(p.pktCount.Load())
}

// UpdateProfile atomically replaces the fault profile. A nil profile
// resets to zero (passthrough). Callers get exactly the faults they
// specify — previous faults don't accumulate.
func (p *Proxy) UpdateProfile(profile *Profile) {
	p.mu.Lock()
	if profile == nil {
		p.profile = Profile{}
	} else {
		p.profile = *profile
	}
	if p.profile.BandwidthBytesPerSec > 0 {
		p.throttle = newThrottle(p.profile.BandwidthBytesPerSec)
	} else {
		p.throttle = nil
	}
	p.mu.Unlock()
}

// Close stops the proxy and releases resources.
func (p *Proxy) Close() error {
	close(p.done)
	p.conn.Close()
	p.mu.Lock()
	for _, c := range p.clients {
		c.Close()
	}
	p.mu.Unlock()
	p.wg.Wait()
	return nil
}

// readLoop reads packets from clients and forwards them to the target.
func (p *Proxy) readLoop() {
	defer p.wg.Done()
	buf := make([]byte, 65536)
	for {
		n, clientAddr, err := p.conn.ReadFromUDP(buf)
		if err != nil {
			select {
			case <-p.done:
				return
			default:
				continue
			}
		}

		pkt := make([]byte, n)
		copy(pkt, buf[:n])

		// Get or create an upstream connection for this client.
		upstream := p.getOrCreateUpstream(clientAddr)

		// Apply faults and forward client → target.
		p.forward(pkt, upstream, nil, true)
	}
}

// getOrCreateUpstream returns the upstream UDP connection for a client,
// creating one if needed. Each client gets its own upstream so replies
// can be routed back.
func (p *Proxy) getOrCreateUpstream(clientAddr *net.UDPAddr) *net.UDPConn {
	key := clientAddr.String()
	p.mu.Lock()
	upstream, ok := p.clients[key]
	if ok {
		p.mu.Unlock()
		return upstream
	}

	upstream, err := net.DialUDP("udp", nil, p.target)
	if err != nil {
		p.mu.Unlock()
		return nil
	}
	p.clients[key] = upstream
	p.mu.Unlock()

	// Start a goroutine to relay target → client replies.
	p.wg.Add(1)
	go func() {
		defer p.wg.Done()
		buf := make([]byte, 65536)
		for {
			n, err := upstream.Read(buf)
			if err != nil {
				select {
				case <-p.done:
					return
				default:
					return
				}
			}
			pkt := make([]byte, n)
			copy(pkt, buf[:n])
			p.forward(pkt, nil, clientAddr, false)
		}
	}()

	return upstream
}

// forward applies the fault profile and sends the packet.
// If upstream is non-nil, sends to upstream (client→target).
// If clientAddr is non-nil, sends back to client (target→client).
func (p *Proxy) forward(pkt []byte, upstream *net.UDPConn, clientAddr *net.UDPAddr, _ bool) {
	pktNum := int(p.pktCount.Add(1))

	p.mu.Lock()
	profile := p.profile
	throttle := p.throttle
	p.mu.Unlock()

	// PacketHook: programmable per-packet decision.
	if profile.PacketHook != nil {
		if profile.PacketHook(pktNum, pkt) == Drop {
			p.stats.PacketsDropped.Add(1)
			return
		}
	}

	// DropAfter: drop everything after the first N packets.
	if profile.DropAfter > 0 && pktNum > profile.DropAfter {
		p.stats.PacketsDropped.Add(1)
		return
	}

	// DropWindow: drop packets in [Start, End).
	if profile.DropWindowStart > 0 && pktNum >= profile.DropWindowStart && pktNum < profile.DropWindowEnd {
		p.stats.PacketsDropped.Add(1)
		return
	}

	// Blackhole: drop everything.
	if p.blackholed.Load() {
		p.stats.PacketsDropped.Add(1)
		return
	}

	// Packet loss.
	if profile.PacketLoss > 0 && p.float() < profile.PacketLoss {
		p.stats.PacketsDropped.Add(1)
		return
	}

	// Corruption: flip a random byte.
	if profile.Corrupt > 0 && p.float() < profile.Corrupt && len(pkt) > 0 {
		corrupted := make([]byte, len(pkt))
		copy(corrupted, pkt)
		idx := p.intN(len(corrupted))
		corrupted[idx] ^= byte(p.intN(255) + 1)
		pkt = corrupted
		p.stats.PacketsCorrupted.Add(1)
	}

	// Bandwidth throttle.
	if throttle != nil {
		throttle.wait(len(pkt))
	}

	// Calculate delay.
	delay := profile.Latency
	if profile.Jitter > 0 {
		jitter := time.Duration(p.int64N(int64(2*profile.Jitter))) - profile.Jitter
		delay += jitter
	}

	// Reorder: add extra random delay.
	if profile.Reorder > 0 && p.float() < profile.Reorder {
		span := 3 * profile.Latency
		if profile.Latency == 0 {
			span = profile.ReorderDelay
			if span == 0 {
				span = 20 * time.Millisecond
			}
		}
		extra := time.Duration(p.int64N(int64(span)))
		delay += extra
		p.stats.PacketsReordered.Add(1)
	}

	send := func() {
		// Count before the socket write so a peer that has already
		// observed delivery cannot race the counter (🎯T58). Write
		// errors are already ignored either way.
		p.stats.PacketsForwarded.Add(1)
		p.stats.BytesForwarded.Add(int64(len(pkt)))
		if upstream != nil {
			upstream.Write(pkt)
		} else if clientAddr != nil {
			p.conn.WriteToUDP(pkt, clientAddr)
		}
	}

	after := func(d time.Duration, f func()) {
		if d <= 0 {
			f()
			return
		}
		go func() {
			timer := time.NewTimer(d)
			select {
			case <-timer.C:
				f()
			case <-p.done:
				timer.Stop()
			}
		}()
	}
	after(delay, send)
	// Duplication: the same packet again, a little later.
	if profile.Duplicate > 0 && p.float() < profile.Duplicate {
		p.stats.PacketsDuplicated.Add(1)
		after(delay+time.Duration(1+p.int64N(int64(5*time.Millisecond))), send)
	}
}

// blackholeLoop periodically enables and disables the blackhole.
func (p *Proxy) blackholeLoop() {
	defer p.wg.Done()
	for {
		select {
		case <-p.done:
			return
		case <-time.After(p.profile.BlackholeInterval):
		}

		p.blackholed.Store(true)

		select {
		case <-p.done:
			return
		case <-time.After(p.profile.BlackholeDuration):
		}

		p.blackholed.Store(false)
	}
}

// throttle implements a simple token-bucket rate limiter.
type throttle struct {
	mu       sync.Mutex
	rate     float64 // bytes per nanosecond
	tokens   float64
	maxBurst float64
	lastTime time.Time
}

func newThrottle(bytesPerSec int) *throttle {
	burst := float64(bytesPerSec) // 1 second of burst
	return &throttle{
		rate:     float64(bytesPerSec) / 1e9,
		tokens:   burst,
		maxBurst: burst,
		lastTime: time.Now(),
	}
}

func (t *throttle) wait(n int) {
	t.mu.Lock()
	defer t.mu.Unlock()

	now := time.Now()
	elapsed := now.Sub(t.lastTime)
	t.lastTime = now
	t.tokens += float64(elapsed.Nanoseconds()) * t.rate
	if t.tokens > t.maxBurst {
		t.tokens = t.maxBurst
	}

	t.tokens -= float64(n)
	if t.tokens < 0 {
		// Sleep until we have enough tokens.
		deficit := -t.tokens
		sleepNs := deficit / t.rate
		time.Sleep(time.Duration(sleepNs))
		t.tokens = 0
		t.lastTime = time.Now()
	}
}
