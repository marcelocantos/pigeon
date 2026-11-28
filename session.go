// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"context"
	"errors"
	"fmt"
	"log/slog"
	"sync"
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
}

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
// The control connection (from `register:<id>`) is kept open purely for
// lifetime tracking; no traffic flows on it. Each `listen:<id>` from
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
}

func newHub() *hub {
	return &hub{instances: make(map[string]*instance)}
}

// register claims the instance's ID for its owning connection. It
// refuses to displace an instance that is still live (its context not
// yet cancelled), so a peer — malicious or a racing reconnect — cannot
// hijack a live backend's ID via last-writer-wins. A dead-but-not-yet-
// unregistered slot may be taken over; the departing owner's unregister
// is ownership-checked and will not disturb the new instance.
func (h *hub) register(inst *instance) error {
	h.mu.Lock()
	defer h.mu.Unlock()
	if cur, ok := h.instances[inst.id]; ok && cur.ctx.Err() == nil {
		return fmt.Errorf("instance %q already registered", inst.id)
	}
	h.instances[inst.id] = inst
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
	}
}

// parkListen blocks until the listen is matched to an arriving client
// or the instance is torn down. Returns nil if matched (caller no
// longer owns the session), or an error if the park was cancelled.
func (inst *instance) parkListen(ctx context.Context, listen relaySession) error {
	select {
	case inst.listens <- listen:
		return nil
	case <-inst.ctx.Done():
		return errors.New("instance unregistered")
	case <-ctx.Done():
		return ctx.Err()
	}
}

// matchListen blocks until the backend parks a listen for this
// instance. Returns the parked relaySession (now owned by the caller)
// or an error if the wait was cancelled.
func (inst *instance) matchListen(ctx context.Context) (relaySession, error) {
	select {
	case listen := <-inst.listens:
		return listen, nil
	case <-inst.ctx.Done():
		return nil, errors.New("instance unregistered")
	case <-ctx.Done():
		return nil, ctx.Err()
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

	// Streams opened by either side → forwarded to the other.
	wg.Add(2)
	go func() {
		defer wg.Done()
		for {
			srcStream, err := backend.AcceptStream(ctx)
			if err != nil {
				return
			}
			dstStream, err := client.OpenStream()
			if err != nil {
				_ = srcStream.Close()
				return
			}
			tracker.add(srcStream)
			tracker.add(dstStream)
			wg.Add(2)
			go func() {
				defer wg.Done()
				bridgeStream(srcStream, dstStream)
			}()
			go func() {
				defer wg.Done()
				bridgeStream(dstStream, srcStream)
			}()
		}
	}()
	go func() {
		defer wg.Done()
		for {
			srcStream, err := client.AcceptStream(ctx)
			if err != nil {
				return
			}
			dstStream, err := backend.OpenStream()
			if err != nil {
				_ = srcStream.Close()
				return
			}
			tracker.add(srcStream)
			tracker.add(dstStream)
			wg.Add(2)
			go func() {
				defer wg.Done()
				bridgeStream(srcStream, dstStream)
			}()
			go func() {
				defer wg.Done()
				bridgeStream(dstStream, srcStream)
			}()
		}
	}()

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
	streams []readWriteCloserPair
}

func (t *streamTracker) add(s readWriteCloserPair) {
	t.mu.Lock()
	t.streams = append(t.streams, s)
	t.mu.Unlock()
}

func (t *streamTracker) closeAll() {
	t.mu.Lock()
	streams := t.streams
	t.streams = nil
	t.mu.Unlock()
	for _, s := range streams {
		_ = s.Close()
	}
}

// bridgeStream copies messages from src to dst until an error occurs.
// A QUIC/WebTransport stream reset is forwarded as Reset so the peer
// sees RST rather than a clean FIN (🎯T63.3).
func bridgeStream(src, dst readWriteCloserPair) {
	for {
		msg, err := src.ReadMessage()
		if err != nil {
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
			slog.Debug("bridgeStream: write error", "err", err)
			return
		}
	}
}
