// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"context"
	"encoding/binary"
	"errors"
	"io"
	"strings"
	"testing"
	"time"
)

// Tests for RelayLimits (🎯T72.5, audit H5/H6 and July F13): the greeting
// deadline and size cap, instance-ID checks on every role and transport,
// and the ceilings on what peers can hold.

// refusalWindow is how fast a refusal must arrive. It is shorter than
// authTestDialTimeout, so an answer inside the window is the relay
// refusing, not the dial timing out.
const refusalWindow = 3 * time.Second

// rawRelayConn is a relay connection that has sent nothing yet.
type rawRelayConn struct {
	primary io.Writer
	done    <-chan struct{}
	close   func()
}

func dialRawRelay(t *testing.T, r authTestRelay) rawRelayConn {
	t.Helper()
	ctx, cancel := context.WithTimeout(context.Background(), authTestDialTimeout)
	defer cancel()
	c := authTestConfig(r, "", "")
	if r.webTransport {
		session, stream, err := dialRelayWebTransport(ctx, r.url, c)
		if err != nil {
			t.Fatalf("%s: dial: %v", r.name, err)
		}
		return rawRelayConn{primary: stream, done: session.Context().Done(), close: func() { session.CloseWithError(0, "") }}
	}
	conn, stream, err := dialRelayQUIC(ctx, r.url, c)
	if err != nil {
		t.Fatalf("%s: dial: %v", r.name, err)
	}
	return rawRelayConn{primary: stream, done: conn.Context().Done(), close: func() { conn.CloseWithError(0, "") }}
}

// expectClosed fails unless the relay closes the connection within d.
func expectClosed(t *testing.T, name string, c rawRelayConn, d time.Duration) {
	t.Helper()
	select {
	case <-c.done:
	case <-time.After(d):
		t.Fatalf("%s: relay did not close the connection within %v", name, d)
	}
}

// waitGauge waits until g holds want.
func waitGauge(t *testing.T, name string, g *gauge, want int64) {
	t.Helper()
	deadline := time.Now().Add(5 * time.Second)
	for g.n.Load() != want {
		if time.Now().After(deadline) {
			t.Fatalf("%s: gauge is %d, want %d", name, g.n.Load(), want)
		}
		time.Sleep(10 * time.Millisecond)
	}
}

// TestRelayGreetingDeadline: a peer that opens a connection and sends no
// greeting, or only part of one, is closed after GreetingTimeout instead
// of holding the connection until the idle timeout (which server
// keepalives defeat).
func TestRelayGreetingDeadline(t *testing.T) {
	const timeout = 300 * time.Millisecond
	relays := startLimitedTestRelays(t, Auth{}, RelayLimits{GreetingTimeout: timeout})
	for _, r := range relays {
		silent := dialRawRelay(t, r)
		expectClosed(t, r.name+" silent", silent, refusalWindow)
		silent.close()

		partial := dialRawRelay(t, r)
		if _, err := partial.primary.Write([]byte{0, 0}); err != nil {
			t.Fatalf("%s: write partial header: %v", r.name, err)
		}
		expectClosed(t, r.name+" partial", partial, refusalWindow)
		partial.close()

		waitGauge(t, r.name, &r.hub.handshaking, 0)
	}
}

// TestRelayGreetingSizeCap: a greeting frame longer than MaxGreetingSize
// is refused on its length prefix, before the relay buffers it.
func TestRelayGreetingSizeCap(t *testing.T) {
	relays := startLimitedTestRelays(t, Auth{}, RelayLimits{GreetingTimeout: time.Minute})
	for _, r := range relays {
		c := dialRawRelay(t, r)
		var hdr [4]byte
		binary.BigEndian.PutUint32(hdr[:], uint32(DefaultRelayLimits().MaxGreetingSize+1))
		if _, err := c.primary.Write(hdr[:]); err != nil {
			t.Fatalf("%s: write header: %v", r.name, err)
		}
		expectClosed(t, r.name, c, refusalWindow)
		c.close()
	}
}

func TestValidInstanceID(t *testing.T) {
	good := []string{
		"a",
		"0123456789abcdef0123456789abcdef", // relay-assigned (hex)
		"Abc-_xyz0123456789ABCD",           // key-derived (base64url)
		strings.Repeat("z", maxInstanceIDLen),
	}
	for _, id := range good {
		if !validInstanceID(id) {
			t.Errorf("validInstanceID(%q) = false, want true", id)
		}
	}
	bad := []string{"", "a b", "a/b", "a.b", "a:b", "é", "a\n", strings.Repeat("z", maxInstanceIDLen+1)}
	for _, id := range bad {
		if validInstanceID(id) {
			t.Errorf("validInstanceID(%q) = true, want false", id)
		}
	}
}

// challengeCountingSession counts the relay's writes, to show an invalid
// ID is refused before the relay sends its challenge.
type challengeCountingSession struct {
	*fakeRelaySession
	writes int
}

func (c *challengeCountingSession) WriteMessage([]byte) error { c.writes++; return nil }

// TestHubRefusesInvalidInstanceID: register and listen refuse an invalid
// ID before the key-proof challenge.
func TestHubRefusesInvalidInstanceID(t *testing.T) {
	h := newHub()
	for _, id := range []string{"a b", strings.Repeat("z", maxInstanceIDLen+1)} {
		sess := &challengeCountingSession{fakeRelaySession: newFakeRelaySession()}
		if _, _, err := registerOnHub(h, sess, id); err == nil || !strings.Contains(err.Error(), "invalid instance ID") {
			t.Errorf("register %q: err = %v, want invalid instance ID", id, err)
		}
		if _, err := listenOnHub(h, sess, id); err == nil || !strings.Contains(err.Error(), "invalid instance ID") {
			t.Errorf("listen %q: err = %v, want invalid instance ID", id, err)
		}
		if sess.writes != 0 {
			t.Errorf("%q: relay wrote %d messages before refusing", id, sess.writes)
		}
	}
}

// TestRelayRefusesInvalidInstanceID: every role refuses an invalid ID on
// both transports.
func TestRelayRefusesInvalidInstanceID(t *testing.T) {
	identity := newAuthTestIdentity(t, "backend")
	relays := startAuthTestRelays(t, Auth{})
	for _, r := range relays {
		for _, id := range []string{"a b", strings.Repeat("z", maxInstanceIDLen+1)} {
			start := time.Now()
			if tr, err := tryRegister(t, r, "", id, identity); err == nil {
				_ = tr.Close()
				t.Errorf("%s: register %q succeeded", r.name, id)
			}
			if tr, err := tryListen(t, r, "", id, relayCredential{identity: identity}); err == nil {
				_ = tr.Close()
				t.Errorf("%s: listen %q succeeded", r.name, id)
			}
			ctx, cancel := context.WithTimeout(context.Background(), authTestDialTimeout)
			tr, err := dialInitiator(ctx, r.url, id, authTestConfig(r, "", ""))
			cancel()
			if err == nil {
				_ = tr.Close()
				t.Errorf("%s: connect %q succeeded", r.name, id)
			}
			if d := time.Since(start); d > 3*refusalWindow {
				t.Errorf("%s: refusing %q took %v", r.name, id, d)
			}
		}
	}
}

// TestHubInstanceCeiling: registering beyond MaxInstances is refused, and
// a freed slot can be reused.
func TestHubInstanceCeiling(t *testing.T) {
	h := newHub()
	h.setLimits(RelayLimits{MaxInstances: 2})
	a := newInstance("a", newFakeRelaySession())
	b := newInstance("b", newFakeRelaySession())
	c := newInstance("c", newFakeRelaySession())
	if err := h.register(a); err != nil {
		t.Fatal(err)
	}
	if err := h.register(b); err != nil {
		t.Fatal(err)
	}
	if err := h.register(c); !errors.Is(err, errRelayBusy) {
		t.Fatalf("third register: err = %v, want errRelayBusy", err)
	}
	h.unregister(a)
	if err := h.register(c); err != nil {
		t.Fatalf("register after a slot freed: %v", err)
	}
}

// TestHubListenCeilings: parks beyond the instance's or the relay's listen
// ceiling are refused; a client taking a listen, or the instance's
// teardown, frees its slot.
func TestHubListenCeilings(t *testing.T) {
	h := newHub()
	h.setLimits(RelayLimits{MaxListens: 3, MaxListensPerInstance: 2})
	ctx := context.Background()
	one := newInstance("one", newFakeRelaySession())
	two := newInstance("two", newFakeRelaySession())
	for _, inst := range []*instance{one, two} {
		if err := h.register(inst); err != nil {
			t.Fatal(err)
		}
	}

	for i := range 2 {
		if err := h.parkListen(ctx, one, newFakeRelaySession()); err != nil {
			t.Fatalf("park %d on one: %v", i, err)
		}
	}
	if err := h.parkListen(ctx, one, newFakeRelaySession()); !errors.Is(err, errRelayBusy) {
		t.Fatalf("third park on one: err = %v, want errRelayBusy", err)
	}
	if err := h.parkListen(ctx, two, newFakeRelaySession()); err != nil {
		t.Fatalf("park on two: %v", err)
	}
	if err := h.parkListen(ctx, two, newFakeRelaySession()); !errors.Is(err, errRelayBusy) {
		t.Fatalf("park beyond the relay ceiling: err = %v, want errRelayBusy", err)
	}

	listen, err := h.matchListen(ctx, one)
	if err != nil {
		t.Fatal(err)
	}
	_ = listen.Close()
	if err := h.parkListen(ctx, two, newFakeRelaySession()); err != nil {
		t.Fatalf("park after a client took a listen: %v", err)
	}

	h.unregister(one)
	if got := h.listens.n.Load(); got != 2 {
		t.Fatalf("after one's teardown the relay holds %d listens, want 2 (two's)", got)
	}
	h.unregister(two)
	if got := h.listens.n.Load(); got != 0 {
		t.Fatalf("after teardown the relay holds %d listens, want 0", got)
	}
}

// TestHubMatchSkipsDeadListen: a queued listen whose connection has gone
// is dropped, and the client gets the next live one.
func TestHubMatchSkipsDeadListen(t *testing.T) {
	h := newHub()
	inst := newInstance("x", newFakeRelaySession())
	if err := h.register(inst); err != nil {
		t.Fatal(err)
	}
	dead, live := newFakeRelaySession(), newFakeRelaySession()
	ctx := context.Background()
	if err := h.parkListen(ctx, inst, dead); err != nil {
		t.Fatal(err)
	}
	if err := h.parkListen(ctx, inst, live); err != nil {
		t.Fatal(err)
	}
	dead.cancel()
	got, err := h.matchListen(ctx, inst)
	if err != nil {
		t.Fatal(err)
	}
	if got != relaySession(live) {
		t.Fatal("matchListen returned the dead listen")
	}
	if n := h.listens.n.Load(); n != 0 {
		t.Fatalf("relay still counts %d listens", n)
	}
}

// TestHubWaiterCeilings: connects waiting beyond the instance's or the
// relay's waiter ceiling are refused at once.
func TestHubWaiterCeilings(t *testing.T) {
	h := newHub()
	h.setLimits(RelayLimits{MaxWaiters: 2, MaxWaitersPerInstance: 1})
	one := newInstance("one", newFakeRelaySession())
	two := newInstance("two", newFakeRelaySession())
	three := newInstance("three", newFakeRelaySession())
	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()

	errs := make(chan error, 2)
	go func() { _, err := h.matchListen(ctx, one); errs <- err }()
	waitGauge(t, "one", &one.waiting, 1)
	if _, err := h.matchListen(ctx, one); !errors.Is(err, errRelayBusy) {
		t.Fatalf("second waiter on one: err = %v, want errRelayBusy", err)
	}
	go func() { _, err := h.matchListen(ctx, two); errs <- err }()
	waitGauge(t, "relay", &h.waiters, 2)
	if _, err := h.matchListen(ctx, three); !errors.Is(err, errRelayBusy) {
		t.Fatalf("waiter beyond the relay ceiling: err = %v, want errRelayBusy", err)
	}
	cancel()
	for range 2 {
		if err := <-errs; !errors.Is(err, context.Canceled) {
			t.Fatalf("parked waiter ended with %v", err)
		}
	}
	waitGauge(t, "relay", &h.waiters, 0)
}

// TestRelayHandshakingCeiling: while MaxHandshaking connections are in
// the greeting phase, further connections are refused on both transports.
func TestRelayHandshakingCeiling(t *testing.T) {
	relays := startLimitedTestRelays(t, Auth{}, RelayLimits{MaxHandshaking: 1, GreetingTimeout: time.Minute})
	for _, r := range relays {
		waitGauge(t, r.name, &r.hub.handshaking, 0)
		silent := dialRawRelay(t, r)
		waitGauge(t, r.name, &r.hub.handshaking, 1)

		start := time.Now()
		if tr, err := tryRegister(t, r, "", "", nil); err == nil {
			_ = tr.Close()
			t.Fatalf("%s: register succeeded past the handshaking ceiling", r.name)
		}
		if d := time.Since(start); d > refusalWindow {
			t.Fatalf("%s: refusal took %v", r.name, d)
		}

		silent.close()
		waitGauge(t, r.name, &r.hub.handshaking, 0)
		tr, err := tryRegister(t, r, "", "", nil)
		if err != nil {
			t.Fatalf("%s: register after the slot freed: %v", r.name, err)
		}
		_ = tr.Close()
	}
}

// TestRelayInstanceCeiling: registering beyond MaxInstances is refused on
// both transports, which share the ceiling through their hub.
func TestRelayInstanceCeiling(t *testing.T) {
	relays := startLimitedTestRelays(t, Auth{}, RelayLimits{MaxInstances: 1})
	quicRelay, wtRelay := relays[0], relays[1]
	first, err := tryRegister(t, quicRelay, "", "", nil)
	if err != nil {
		t.Fatalf("first register: %v", err)
	}
	for _, r := range relays {
		if tr, err := tryRegister(t, r, "", "", nil); err == nil {
			_ = tr.Close()
			t.Fatalf("%s: register succeeded past the instance ceiling", r.name)
		}
	}
	_ = first.Close()
	deadline := time.Now().Add(5 * time.Second)
	for {
		tr, err := tryRegister(t, wtRelay, "", "", nil)
		if err == nil {
			_ = tr.Close()
			break
		}
		if time.Now().After(deadline) {
			t.Fatalf("register after the first instance left: %v", err)
		}
		time.Sleep(50 * time.Millisecond)
	}
}

// TestRelayBridgeCeiling: an admitted connect holds a bridge slot from
// the backend's accept, through its wait for a listen, to the end of its
// bridge; beyond MaxBridges further admitted connects are refused on both
// transports.
func TestRelayBridgeCeiling(t *testing.T) {
	relays := startLimitedTestRelays(t, Auth{}, RelayLimits{MaxBridges: 1})
	identity := newAuthTestIdentity(t, "backend")
	control, err := tryRegister(t, relays[0], "", identity.InstanceID(), identity)
	if err != nil {
		t.Fatalf("register: %v", err)
	}
	id := control.instanceID
	// The backend admits everything and parks no listen.
	go func() { _ = serveBackendAdmission(control.primary, func(_, _ []byte) bool { return true }) }()
	msg1 := make([]byte, sessionMessage1Min)
	admitted := func(r authTestRelay) (*transport, error) {
		ctx, cancel := context.WithTimeout(context.Background(), authTestDialTimeout)
		defer cancel()
		tr, err := dialInitiator(ctx, r.url, id, authTestConfig(r, "", ""))
		if err != nil {
			return nil, err
		}
		return tr, writeMessage(tr.primary, msg1)
	}

	// The held connect waits for a listen that never comes; closing the
	// instance's control connection ends the wait.
	held, err := admitted(relays[0])
	if err != nil {
		t.Fatalf("held connect: %v", err)
	}
	defer held.Close()
	waitGauge(t, "relay", &relays[0].hub.bridges, 1)

	for _, r := range relays {
		start := time.Now()
		tr, err := admitted(r)
		if err != nil {
			t.Fatalf("%s: connect: %v", r.name, err)
		}
		select {
		case <-tr.connDone:
		case <-time.After(refusalWindow):
			t.Fatalf("%s: connect not refused past the bridge ceiling within %v", r.name, time.Since(start))
		}
		_ = tr.Close()
	}
	_ = control.Close()
	select {
	case <-held.connDone:
	case <-time.After(10 * time.Second):
		t.Fatal("held connect did not end after its instance closed")
	}
	waitGauge(t, "relay", &relays[0].hub.bridges, 0)
}

// TestRelaySilentConnectHoldsNoListen: a connect that reads the relay's
// challenge and never sends message 1 is closed after
// FirstMessageTimeout, and the backend's parked listen is never touched
// (audit H5: the backend's handshake deadline starts at the first byte,
// so before admission a silent connect stalled a backend's listen).
func TestRelaySilentConnectHoldsNoListen(t *testing.T) {
	const timeout = 300 * time.Millisecond
	relays := startLimitedTestRelays(t, Auth{}, RelayLimits{FirstMessageTimeout: timeout})
	for _, r := range relays {
		control, err := tryRegister(t, r, "", "", nil)
		if err != nil {
			t.Fatalf("%s: register: %v", r.name, err)
		}
		listen, err := tryListen(t, r, "", control.instanceID, relayCredential{listenCapability: control.listenCapability})
		if err != nil {
			t.Fatalf("%s: listen: %v", r.name, err)
		}
		waitGauge(t, r.name, &r.hub.listens, 1)
		ctx, cancel := context.WithTimeout(context.Background(), authTestDialTimeout)
		client, err := dialInitiator(ctx, r.url, control.instanceID, authTestConfig(r, "", ""))
		cancel()
		if err != nil {
			t.Fatalf("%s: connect: %v", r.name, err)
		}
		select {
		case <-client.connDone:
		case <-time.After(timeout + refusalWindow):
			t.Fatalf("%s: silent connect still open %v after the challenge", r.name, timeout+refusalWindow)
		}
		select {
		case <-listen.connDone:
			t.Fatalf("%s: the backend's listen was closed by a silent connect", r.name)
		default:
		}
		if n := r.hub.listens.n.Load(); n != 1 {
			t.Fatalf("%s: relay holds %d parked listens, want 1", r.name, n)
		}
		_ = client.Close()
		_ = listen.Close()
		_ = control.Close()
		waitGauge(t, r.name+" teardown", &r.hub.listens, 0)
	}
}
