// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"context"
	"errors"
	"fmt"
	"log/slog"
	"sync"
	"sync/atomic"
	"time"
)

// relaySession abstracts a relay peer's connection. Both WebTransport
// sessions and raw QUIC connections implement this interface.
type relaySession interface {
	// ReadMessage reads a length-prefixed message from the primary stream.
	ReadMessage() ([]byte, error)
	// WriteMessage writes a length-prefixed message to the primary stream.
	WriteMessage(data []byte) error
	// CloseWrite ends this side's direction of the primary stream (FIN).
	// Frames already written are still delivered.
	CloseWrite() error
	// AcceptStream accepts an incoming bidirectional stream.
	AcceptStream(ctx context.Context) (readWriteCloserPair, error)
	// OpenStream opens a new bidirectional stream to the peer.
	OpenStream() (readWriteCloserPair, error)
	// SendDatagram sends an unreliable datagram.
	SendDatagram(data []byte) error
	// ReceiveDatagram receives the next datagram.
	ReceiveDatagram(ctx context.Context) ([]byte, error)
	// Context returns the session lifecycle context.
	Context() context.Context
	// Close closes the session.
	Close() error
}

// readWriteCloserPair is a bidirectional stream that supports
// length-prefixed message framing.
type readWriteCloserPair interface {
	ReadMessage() ([]byte, error)
	WriteMessage(data []byte) error
	Close() error
}

// hub manages registered backend instances. It is shared between the
// WebTransport and raw QUIC server paths.
type hub struct {
	mu        sync.RWMutex
	instances map[string]*instance

	// tap, when set (tests only), wraps both ends of every bridge: the
	// relay position from which the protocol v2 tests record, replay and
	// tamper with traffic.
	tap func(client, backend relaySession) (relaySession, relaySession)

	// limits bounds what peers can hold (RelayLimits); the gauges count
	// the holders across all instances.
	limits      atomic.Pointer[RelayLimits]
	handshaking gauge
	listens     gauge
	waiters     gauge
	admitting   gauge
	bridges     gauge

	// sources counts unauthenticated connections per source
	// (RelayLimits.MaxPerSource).
	sources sourceGauges
}

// setLimits installs l, with zero fields taking their defaults.
func (h *hub) setLimits(l RelayLimits) {
	l = l.withDefaults()
	h.limits.Store(&l)
}

// lim returns the hub's current limits.
func (h *hub) lim() RelayLimits { return *h.limits.Load() }

// tapped applies the test tap, if any, to a bridge's two ends.
func (h *hub) tapped(client, backend relaySession) (relaySession, relaySession) {
	h.mu.RLock()
	tap := h.tap
	h.mu.RUnlock()
	if tap == nil {
		return client, backend
	}
	return tap(client, backend)
}

// instance is a registered backend under T45's remote-Listen L1 model.
// The control connection (from `register:<id>`) is kept open for the
// instance's lifetime and carries the relay's admit requests and the
// backend's verdicts (admission.go). Each `listen:<id>` from
// the backend parks a fresh QUIC connection on `listens`, where the
// next arriving client pairs with it.
type instance struct {
	id      string
	control relaySession

	// listenCapability is set for relay-assigned IDs (empty requested
	// ID): a listen must present it in place of a key proof. nil for
	// key-derived IDs, whose listens prove the private key instead.
	// See relayauth.go.
	listenCapability []byte

	ctx     context.Context
	cancel  context.CancelFunc
	listens chan relaySession

	// parked, waiting and admitting count this instance's share of the
	// hub's listens, waiters and admitting gauges.
	parked    gauge
	waiting   gauge
	admitting gauge

	// admit holds the admit requests waiting for the backend's verdict.
	admit admitter
}

// admitQueueCap bounds the admit requests queued for one backend's
// control stream; the per-instance admit ceiling normally binds first.
const admitQueueCap = 256

func newHub() *hub {
	h := &hub{instances: make(map[string]*instance)}
	h.setLimits(RelayLimits{})
	return h
}

// register claims the instance's ID for its owning connection. It
// refuses to displace an instance that is still live (its context not
// yet cancelled), so a peer — malicious or a racing reconnect — cannot
// hijack a live backend's ID via last-writer-wins. A dead-but-not-yet-
// unregistered slot may be taken over; the departing owner's unregister
// is ownership-checked and will not disturb the new instance.
func (h *hub) register(inst *instance) error {
	h.mu.Lock()
	cur, ok := h.instances[inst.id]
	if ok && cur.ctx.Err() == nil {
		h.mu.Unlock()
		return fmt.Errorf("instance %q already registered", inst.id)
	}
	if !ok && len(h.instances) >= h.lim().MaxInstances {
		n := len(h.instances)
		h.mu.Unlock()
		return fmt.Errorf("register: %w (%d instances)", errRelayBusy, n)
	}
	h.instances[inst.id] = inst
	h.mu.Unlock()
	if ok {
		// The displaced instance's unregister no longer owns the slot
		// and will drop nothing, so its queued listens are dropped
		// here. A listen queued on it after this drops itself in
		// parkListen, because its context is done.
		h.dropListens(cur)
	}
	return nil
}

// unregister removes and cancels inst only if it still owns its ID slot
// (pointer identity). A stale teardown whose slot was taken over by a
// re-registered instance is a no-op, so an old connection's departure
// can never cancel the new live instance.
func (h *hub) unregister(inst *instance) {
	h.mu.Lock()
	cur, ok := h.instances[inst.id]
	owns := ok && cur == inst
	if owns {
		delete(h.instances, inst.id)
	}
	h.mu.Unlock()
	if owns {
		inst.cancel()
		h.dropListens(inst)
	}
}

func (h *hub) get(id string) *instance {
	h.mu.RLock()
	defer h.mu.RUnlock()
	return h.instances[id]
}

// newInstance constructs an instance with its lifecycle context tied to
// the register-side control connection.
func newInstance(id string, control relaySession) *instance {
	ctx, cancel := context.WithCancel(control.Context())
	return &instance{
		id:      id,
		control: control,
		ctx:     ctx,
		cancel:  cancel,
		// Capacity matches listenPoolSize so every pool worker can
		// complete parkListen without blocking on an unmatched client.
		listens: make(chan relaySession, listenPoolSize),
		admit: admitter{
			pending: make(map[uint64]chan byte),
			out:     make(chan []byte, admitQueueCap),
		},
	}
}

// parkListen offers a listen to the instance's next arriving client. It
// returns nil once the listen is queued (the caller no longer owns the
// session; a client takes it, or the instance's teardown drops it), or an
// error if the listen was refused or the park cancelled. The listen holds
// a slot in the hub's and the instance's listen ceilings from here until
// a client takes it or it is dropped.
func (h *hub) parkListen(ctx context.Context, inst *instance, listen relaySession) error {
	lim := h.lim()
	if !h.listens.take(lim.MaxListens) {
		return fmt.Errorf("listen: %w (relay listen ceiling)", errRelayBusy)
	}
	if !inst.parked.take(lim.MaxListensPerInstance) {
		h.listens.release()
		return fmt.Errorf("listen: %w (instance listen ceiling)", errRelayBusy)
	}
	select {
	case inst.listens <- listen:
		// A teardown that drained the queue before this send would
		// leave the listen queued on a dead instance; drop it now.
		if inst.ctx.Err() != nil {
			h.dropListens(inst)
		}
		return nil
	case <-inst.ctx.Done():
		err := errors.New("instance unregistered")
		h.releaseListen(inst)
		return err
	case <-ctx.Done():
		h.releaseListen(inst)
		return ctx.Err()
	}
}

// releaseListen frees one listen slot of inst.
func (h *hub) releaseListen(inst *instance) {
	inst.parked.release()
	h.listens.release()
}

// dropListens closes every listen still queued on inst and frees its
// slots. It runs at the instance's teardown.
func (h *hub) dropListens(inst *instance) {
	for {
		select {
		case listen := <-inst.listens:
			_ = listen.Close()
			h.releaseListen(inst)
		default:
			return
		}
	}
}

// matchListen blocks until the backend parks a listen for this instance.
// It returns the parked relaySession (now owned by the caller), or an
// error if the wait was refused or cancelled. A queued listen whose
// connection has already gone is closed and skipped. The wait holds a
// slot in the hub's and the instance's waiter ceilings.
func (h *hub) matchListen(ctx context.Context, inst *instance) (relaySession, error) {
	lim := h.lim()
	if !h.waiters.take(lim.MaxWaiters) {
		return nil, fmt.Errorf("connect: %w (relay waiter ceiling)", errRelayBusy)
	}
	defer h.waiters.release()
	if !inst.waiting.take(lim.MaxWaitersPerInstance) {
		return nil, fmt.Errorf("connect: %w (instance waiter ceiling)", errRelayBusy)
	}
	defer inst.waiting.release()
	for {
		select {
		case listen := <-inst.listens:
			h.releaseListen(inst)
			if listen.Context().Err() != nil {
				_ = listen.Close()
				continue
			}
			return listen, nil
		case <-inst.ctx.Done():
			return nil, errors.New("instance unregistered")
		case <-ctx.Done():
			return nil, ctx.Err()
		}
	}
}

// bridgeDrainTimeout bounds how long a bridge stays up after the first
// of its primary streams or connections has ended. In that window the
// bytes already on their way reach the other side, the session's close
// record above all (docs/protocol-v2.md section 13); closing both
// connections at once would discard them, and a clean close would reach
// the peer as a lost session.
const bridgeDrainTimeout = 2 * time.Second

// bridge byte-shovels two QUIC-shaped relaySessions together. Each
// pipe is opaque to the relay: streams, datagrams, and the post-
// greeting traffic on the primary stream are forwarded both ways
// without inspection.
//
// Teardown drains before it closes. When one side's primary stream ends
// (its FIN, or its connection going away), the relay ends the other
// side's primary stream with a FIN after the last forwarded frame and
// keeps everything else flowing. Closing a connection discards what has
// not been read on it yet, at either end, so the relay leaves the
// closing to the peers as far as it can: it closes both connections once
// both peers have closed theirs; or once one peer has closed its
// connection and the relay has read the other's primary stream to its
// end (nothing that peer sent is left unread, and the peer that left has
// read what it waited for; the remaining peer is waiting for the relay
// to close it); or bridgeDrainTimeout after the first end.
//
// client is an admitted connect (admission.go): its first primary-stream
// frame is message 1, which the relay already holds, so the backend's
// listen reads it at once.
func bridge(inst *instance, client, backend relaySession) {
	ctx, cancel := context.WithCancel(client.Context())
	defer cancel()

	var wg sync.WaitGroup
	tracker := &streamTracker{}

	// The two primary directions, each ended by a FIN forwarded to its
	// destination.
	toBackend := make(chan error, 1)
	toClient := make(chan error, 1)
	wg.Add(2)
	go func() {
		defer wg.Done()
		toClient <- pumpPrimary(backend, client)
	}()
	go func() {
		defer wg.Done()
		toBackend <- pumpPrimary(client, backend)
	}()

	// backend datagrams → client datagrams
	wg.Add(1)
	go func() {
		defer wg.Done()
		for {
			data, err := backend.ReceiveDatagram(ctx)
			if err != nil {
				return
			}
			if err := client.SendDatagram(data); err != nil {
				return
			}
		}
	}()

	// client datagrams → backend datagrams
	wg.Add(1)
	go func() {
		defer wg.Done()
		for {
			data, err := client.ReceiveDatagram(ctx)
			if err != nil {
				return
			}
			if err := backend.SendDatagram(data); err != nil {
				return
			}
		}
	}()

	// Streams opened by either side → forwarded to the other. A pair
	// leaves the tracker once both its directions have ended, so a long
	// bridge does not accumulate finished streams (July F16). A stream
	// accepted after teardown began is closed by the tracker at once
	// (July F12).
	forward := func(from, to relaySession) {
		defer wg.Done()
		for {
			srcStream, err := from.AcceptStream(ctx)
			if err != nil {
				return
			}
			dstStream, err := to.OpenStream()
			if err != nil {
				// The other side has no stream allowance left (it has
				// not finished the streams it holds), or it has gone.
				// Refuse this one stream and keep forwarding: a later
				// one succeeds once the allowance returns.
				resetPair(srcStream)
				if to.Context().Err() != nil {
					return
				}
				continue
			}
			if !tracker.add(srcStream, dstStream) {
				return
			}
			var left atomic.Int32
			left.Store(2)
			done := func() {
				if left.Add(-1) == 0 {
					tracker.remove(srcStream, dstStream)
				}
				wg.Done()
			}
			wg.Add(2)
			go func() {
				defer done()
				bridgeStream(srcStream, dstStream)
			}()
			go func() {
				defer done()
				bridgeStream(dstStream, srcStream)
			}()
		}
	}
	wg.Add(2)
	go forward(backend, client)
	go forward(client, backend)

	// The first end. The primary pumps forward each FIN themselves and
	// report on buffered channels, so they never wait on this loop.
	upDone, downDone, clientGone, backendGone := false, false, false, false
	clientCtx, backendCtx := client.Context().Done(), backend.Context().Done()
	select {
	case err := <-toBackend:
		upDone = true
		slog.Info("bridge: client primary ended", "instance", inst.id, "reason", err)
	case err := <-toClient:
		downDone = true
		slog.Info("bridge: backend primary ended", "instance", inst.id, "reason", err)
	case <-clientCtx:
		clientGone, clientCtx = true, nil
		slog.Info("bridge: client session ended", "instance", inst.id)
	case <-backendCtx:
		backendGone, backendCtx = true, nil
		slog.Info("bridge: backend session ended", "instance", inst.id)
	}

	// Drain (see above). (A nil channel is one already seen; it never
	// fires again.)
	drain := time.NewTimer(bridgeDrainTimeout)
	defer drain.Stop()
	for !(clientGone && backendGone) && !(clientGone && downDone) && !(backendGone && upDone) {
		select {
		case <-toBackend:
			upDone = true
		case <-toClient:
			downDone = true
		case <-clientCtx:
			clientGone, clientCtx = true, nil
		case <-backendCtx:
			backendGone, backendCtx = true, nil
		case <-drain.C:
			slog.Info("bridge: drain timed out", "instance", inst.id)
			clientGone, backendGone = true, true
		}
	}

	cancel()
	tracker.closeAll()
	_ = client.Close()
	_ = backend.Close()
	wg.Wait()
}

// pumpPrimary forwards primary-stream frames from src to dst. When src
// ends, cleanly or because its connection went away, it ends dst's
// primary stream with a FIN after the last forwarded frame, so the peer
// reads everything src sent and then the end. It returns why it stopped.
func pumpPrimary(src, dst relaySession) error {
	for {
		msg, err := src.ReadMessage()
		if err != nil {
			_ = dst.CloseWrite()
			return fmt.Errorf("read primary: %w", err)
		}
		if err := dst.WriteMessage(msg); err != nil {
			return fmt.Errorf("write primary: %w", err)
		}
	}
}

// streamTracker tracks active bridge streams so they can be closed
// externally, unblocking goroutines stuck in pending reads.
type streamTracker struct {
	mu      sync.Mutex
	closed  bool
	streams map[readWriteCloserPair]struct{}
}

// add tracks the streams. After closeAll it closes them at once and
// returns false, so a stream accepted in the teardown window cannot
// escape the teardown.
func (t *streamTracker) add(streams ...readWriteCloserPair) bool {
	t.mu.Lock()
	if t.closed {
		t.mu.Unlock()
		for _, s := range streams {
			_ = s.Close()
		}
		return false
	}
	if t.streams == nil {
		t.streams = make(map[readWriteCloserPair]struct{})
	}
	for _, s := range streams {
		t.streams[s] = struct{}{}
	}
	t.mu.Unlock()
	return true
}

// remove stops tracking streams whose traffic has ended.
func (t *streamTracker) remove(streams ...readWriteCloserPair) {
	t.mu.Lock()
	for _, s := range streams {
		delete(t.streams, s)
	}
	t.mu.Unlock()
}

// closeAll closes every tracked stream and every stream added later.
func (t *streamTracker) closeAll() {
	t.mu.Lock()
	streams := t.streams
	t.streams = nil
	t.closed = true
	t.mu.Unlock()
	for s := range streams {
		_ = s.Close()
	}
}

// bridgeStream copies messages from src to dst until an error occurs.
// A QUIC/WebTransport stream reset is forwarded as Reset so the peer
// sees RST rather than a clean FIN (🎯T63.3).
//
// A receiver can stop reading at any moment: its application closed or
// refused the stream, and its QUIC stack sent STOP_SENDING. The relay
// hears of it on dst's write side, but this loop may be parked reading a
// sender that has nothing more to say, and no write error would ever
// come. So the stop is passed on to the sender as soon as it arrives
// (🎯T97.12): the relay stops reading src (STOP_SENDING toward the
// sender), the sender's stream ends at the relay, and its slot is
// returned instead of being held until the session ends. Only the read
// of src stops. The other direction of the same stream (dst's data,
// ending in the receiver's close record and FIN) is a bridgeStream of its
// own and is left to finish, so the sender still reads how the receiver
// ended the stream.
func bridgeStream(src, dst readWriteCloserPair) {
	var finished, stopped atomic.Bool
	done := make(chan struct{})
	defer close(done)
	stop := func() {
		// Set before the read is cancelled, so the read's error is
		// recognised as ours.
		stopped.Store(true)
		stopReadingPair(src)
	}
	if w, ok := dst.(writeEnder); ok {
		if ended := w.WriteEnded(); ended != nil {
			go func() {
				select {
				case <-ended:
					// Closed here (finished is set first) or refused by the peer.
					if !finished.Load() {
						stop()
					}
				case <-done:
				}
			}()
		}
	}
	for {
		msg, err := src.ReadMessage()
		if err != nil {
			if stopped.Load() {
				// The read ended because it was stopped: the receiver has
				// already ended dst's write side, and src's other direction
				// is the other bridge's. Resetting dst would cut off the
				// receiver's own close record on the way back.
				//
				// The relay's own side of dst's write half must still be ended:
				// quic-go keeps a stream, and the sender's credit for it, until
				// the application has consumed a STOP_SENDING by writing or
				// closing. Close it (a FIN the receiver has stopped reading;
				// only dst's write half, which carries what src sent, so what
				// dst's peer sends back is not touched).
				closeWritePair(dst)
				slog.Debug("bridgeStream: stopped by the receiver", "err", err)
				return
			}
			finished.Store(true)
			if IsStreamReset(err) {
				resetPair(dst)
			} else {
				// Clean EOF / FIN: half-close dst only. Closing src here
				// would FIN the return path and break RPC-shaped CloseWrite.
				closeWritePair(dst)
			}
			slog.Debug("bridgeStream: read error", "err", err)
			return
		}
		if err := dst.WriteMessage(msg); err != nil {
			// The receiver refused the stream (STOP_SENDING, a reset) or its
			// connection is gone. Pass it on to the sender, as above.
			stop()
			slog.Debug("bridgeStream: write error", "err", err)
			return
		}
	}
}
