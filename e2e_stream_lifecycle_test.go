// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon_test

import (
	"context"
	"crypto/tls"
	"errors"
	"fmt"
	"io"
	"testing"
	"time"

	"github.com/marcelocantos/pigeon"
	"github.com/marcelocantos/pigeon/crypto"
)

const (
	e2ePairSetupTimeout = 45 * time.Second
	e2eSessionTimeout   = 30 * time.Second
)

// waitRelayQUIC polls until the in-process relay accepts a QUIC handshake,
// replacing a fixed sleep that can lose under parallel e2e load.
func waitRelayQUIC(t *testing.T, relayURL string, tlsCfg *tls.Config) {
	t.Helper()
	deadline := time.Now().Add(8 * time.Second)
	for time.Now().Before(deadline) {
		probeCtx, probeCancel := context.WithTimeout(context.Background(), 2*time.Second)
		err := pigeon.ProbeRelayQUIC(probeCtx, relayURL, tlsCfg)
		probeCancel()
		if err == nil {
			return
		}
		time.Sleep(25 * time.Millisecond)
	}
	t.Fatal("relay did not accept QUIC dials")
}

func waitRelayWebTransport(t *testing.T, relayURL string, tlsCfg *tls.Config) {
	t.Helper()
	deadline := time.Now().Add(8 * time.Second)
	for time.Now().Before(deadline) {
		probeCtx, probeCancel := context.WithTimeout(context.Background(), 2*time.Second)
		err := pigeon.ProbeRelayWebTransport(probeCtx, relayURL, tlsCfg)
		probeCancel()
		if err == nil {
			return
		}
		time.Sleep(25 * time.Millisecond)
	}
	t.Fatal("relay did not accept WebTransport dials")
}

// waitListenerParked blocks until at least one backend listen dial has parked
// at the relay so Connect cannot race an empty listen pool.
func waitListenerParked(t *testing.T, l *pigeon.Listener, ctx context.Context) {
	t.Helper()
	deadline := time.After(10 * time.Second)
	tick := time.NewTicker(10 * time.Millisecond)
	defer tick.Stop()
	for {
		if l.ParkedListenCount() > 0 {
			return
		}
		select {
		case <-ctx.Done():
			t.Fatalf("listener park wait: %v", ctx.Err())
		case <-deadline:
			t.Fatal("listener never parked a listen slot")
		case <-tick.C:
		}
	}
}

func pairedSession(t *testing.T, streams []string) (backend, client *pigeon.Session, ctx context.Context, cancel context.CancelFunc) {
	t.Helper()
	return pairedSessionCarrier(t, streams, false)
}

func pairedWebTransportSession(t *testing.T, streams []string) (backend, client *pigeon.Session, ctx context.Context, cancel context.CancelFunc) {
	t.Helper()
	return pairedSessionCarrier(t, streams, true)
}

func pairedSessionCarrier(t *testing.T, streams []string, webTransport bool) (backend, client *pigeon.Session, ctx context.Context, cancel context.CancelFunc) {
	t.Helper()
	var relayURL string
	var teardown func()
	if webTransport {
		relayURL, teardown = startWebTransportRelay(t)
	} else {
		relayURL, teardown = startRelay(t)
	}
	t.Cleanup(teardown)
	tlsCfg := relayClientTLS(t)
	if webTransport {
		waitRelayWebTransport(t, relayURL, tlsCfg)
	} else {
		waitRelayQUIC(t, relayURL, tlsCfg)
	}

	bid, cid, brec, crec := pairingPair(t, relayURL)
	pairings := map[string]*crypto.PairingRecord{cid.InstanceID(): brec}
	setupCtx, setupCancel := context.WithTimeout(context.Background(), e2ePairSetupTimeout)
	t.Cleanup(setupCancel)

	listener, _, err := pigeon.Register(setupCtx, &pigeon.RegisterArgs{
		Identity: bid,
		Pairing: func(id string) (*crypto.PairingRecord, error) {
			rec, ok := pairings[id]
			if !ok {
				return nil, fmt.Errorf("unknown client %q", id)
			}
			return rec, nil
		},
		Relay:        relayURL,
		TLS:          tlsCfg,
		Streams:      streams,
		WebTransport: webTransport,
	})
	if err != nil {
		t.Fatalf("register: %v", err)
	}
	t.Cleanup(func() { _ = listener.Close() })

	got := make(chan *pigeon.Session, 1)
	errCh := make(chan error, 1)
	go func() {
		sess, err := listener.Accept(setupCtx)
		if err != nil {
			errCh <- err
			return
		}
		got <- sess
	}()

	waitListenerParked(t, listener, setupCtx)

	cs, err := pigeon.Connect(setupCtx, &pigeon.ConnectArgs{
		Record:       crec,
		Identity:     cid,
		Relay:        relayURL,
		TLS:          tlsCfg,
		Streams:      streams,
		WebTransport: webTransport,
	})
	if err != nil {
		t.Fatalf("connect: %v", err)
	}

	select {
	case backend = <-got:
	case err := <-errCh:
		t.Fatalf("accept: %v", err)
	case <-setupCtx.Done():
		t.Fatal("accept timeout")
	}
	ctx, cancel = context.WithTimeout(context.Background(), e2eSessionTimeout)
	t.Cleanup(cancel)
	t.Cleanup(func() { _ = backend.Close(); _ = cs.Close() })
	return backend, cs, ctx, cancel
}

func TestE2EUnmatchedStreamReset(t *testing.T) {
	t.Parallel()
	backend, client, ctx, _ := pairedSession(t, nil)

	chatC, err := client.OpenStream(ctx, "chat")
	if err != nil {
		t.Fatalf("open chat: %v", err)
	}
	chatB, err := backend.AcceptStream(ctx, "chat")
	if err != nil {
		t.Fatalf("accept chat: %v", err)
	}
	if err := chatC.Send([]byte("ok")); err != nil {
		t.Fatalf("chat send: %v", err)
	}
	if _, err := chatB.Recv(ctx); err != nil {
		t.Fatalf("chat recv: %v", err)
	}

	for _, name := range []string{"nope", "nope2", "nope3"} {
		bad, err := client.OpenStream(ctx, name)
		if err != nil {
			t.Fatalf("open unmatched %q: %v", name, err)
		}
		rctx, rcancel := context.WithTimeout(ctx, pigeon.DefaultStreamRendezvous+2*time.Second)
		if _, err := bad.Recv(rctx); err == nil {
			rcancel()
			t.Fatalf("unmatched stream %q Recv succeeded; want reset/EOF", name)
		}
		rcancel()
	}
	if n := backend.BufferedStreamCount(); n != 0 {
		t.Fatalf("backend parked %d unmatched streams", n)
	}
}

func TestE2EStreamAdmissionAllowlist(t *testing.T) {
	t.Parallel()
	backend, client, ctx, _ := pairedSession(t, []string{"chat"})

	chatC, err := client.OpenStream(ctx, "chat")
	if err != nil {
		t.Fatalf("open chat: %v", err)
	}
	chatB, err := backend.AcceptStream(ctx, "chat")
	if err != nil {
		t.Fatalf("accept chat: %v", err)
	}
	if err := chatC.Send([]byte("ok")); err != nil {
		t.Fatalf("chat send: %v", err)
	}
	if _, err := chatB.Recv(ctx); err != nil {
		t.Fatalf("chat recv: %v", err)
	}

	bad, err := client.OpenStream(ctx, "nope")
	if err != nil {
		t.Fatalf("open undeclared: %v", err)
	}
	// Deadline is below DefaultStreamRendezvous (2s) so a pass cannot
	// be rendezvous expiry — only an immediate allowlist reset.
	rctx, rcancel := context.WithTimeout(ctx, 500*time.Millisecond)
	defer rcancel()
	if _, err := bad.Recv(rctx); err == nil {
		t.Fatal("undeclared stream Recv succeeded; want immediate reset")
	}
	if n := backend.BufferedStreamCount(); n != 0 {
		t.Fatalf("backend parked undeclared stream (count=%d)", n)
	}
}

func TestE2EStreamCloseWriteRPC(t *testing.T) {
	t.Parallel()
	backend, client, ctx, _ := pairedSession(t, nil)

	errCh := make(chan error, 1)
	go func() {
		st, err := backend.AcceptStream(ctx, "rpc")
		if err != nil {
			errCh <- err
			return
		}
		req, err := st.Recv(ctx)
		if err != nil {
			errCh <- fmt.Errorf("backend recv: %w", err)
			return
		}
		if string(req) != "ping" {
			errCh <- fmt.Errorf("got %q", req)
			return
		}
		errCh <- st.Send([]byte("pong"))
	}()

	st, err := client.OpenStream(ctx, "rpc")
	if err != nil {
		t.Fatalf("open: %v", err)
	}
	if err := st.Send([]byte("ping")); err != nil {
		t.Fatalf("send: %v", err)
	}
	if err := st.CloseWrite(); err != nil {
		t.Fatalf("CloseWrite: %v", err)
	}
	got, err := st.Recv(ctx)
	if err != nil {
		t.Fatalf("recv reply: %v", err)
	}
	if string(got) != "pong" {
		t.Fatalf("reply %q", got)
	}
	if err := <-errCh; err != nil {
		t.Fatal(err)
	}
}

func TestE2EStreamResetAbortsPeerRecv(t *testing.T) {
	t.Parallel()
	backend, client, ctx, _ := pairedSession(t, nil)

	errCh := make(chan error, 1)
	go func() {
		st, err := backend.AcceptStream(ctx, "abort")
		if err != nil {
			errCh <- err
			return
		}
		_, err = st.Recv(ctx)
		if err == nil {
			errCh <- errors.New("Recv succeeded after Reset")
			return
		}
		if !pigeon.IsStreamReset(err) {
			errCh <- fmt.Errorf("Recv error is not a stream reset: %v", err)
			return
		}
		errCh <- nil
	}()

	st, err := client.OpenStream(ctx, "abort")
	if err != nil {
		t.Fatalf("open: %v", err)
	}
	// Give the backend Recv a chance to park, then abort.
	time.Sleep(100 * time.Millisecond)
	if err := st.Reset(); err != nil {
		t.Fatalf("Reset: %v", err)
	}
	select {
	case err := <-errCh:
		if err != nil {
			t.Fatal(err)
		}
	case <-time.After(3 * time.Second):
		t.Fatal("peer Recv did not return after Reset")
	}
}

func TestE2EGoAwayDrainsThenRefuses(t *testing.T) {
	t.Parallel()
	backend, client, ctx, _ := pairedSession(t, nil)

	chatC, err := client.OpenStream(ctx, "chat")
	if err != nil {
		t.Fatalf("open chat: %v", err)
	}
	chatB, err := backend.AcceptStream(ctx, "chat")
	if err != nil {
		t.Fatalf("accept chat: %v", err)
	}

	if err := backend.GoAway(); err != nil {
		t.Fatal(err)
	}
	// Give the go-away control stream time to land.
	time.Sleep(200 * time.Millisecond)

	st, err := client.OpenStream(ctx, "x")
	if err == nil {
		rctx, rcancel := context.WithTimeout(ctx, 3*time.Second)
		defer rcancel()
		if _, err := st.Recv(rctx); err == nil {
			t.Fatal("stream opened after GoAway was not reset")
		}
	} else if !errors.Is(err, pigeon.ErrSessionDraining) {
		t.Logf("OpenStream after GoAway: %v", err)
	}

	if err := chatC.Send([]byte("still")); err != nil {
		t.Fatalf("in-flight send after GoAway: %v", err)
	}
	got, err := chatB.Recv(ctx)
	if err != nil {
		t.Fatalf("in-flight recv after GoAway: %v", err)
	}
	if string(got) != "still" {
		t.Fatalf("got %q", got)
	}
	if err := backend.Close(); err != nil {
		t.Fatal(err)
	}
}

func TestE2EWebTransportStreamCloseWriteRPC(t *testing.T) {
	t.Parallel()
	backend, client, ctx, _ := pairedWebTransportSession(t, nil)

	errCh := make(chan error, 1)
	go func() {
		st, err := backend.AcceptStream(ctx, "rpc")
		if err != nil {
			errCh <- err
			return
		}
		req, err := st.Recv(ctx)
		if err != nil {
			errCh <- fmt.Errorf("backend recv: %w", err)
			return
		}
		if string(req) != "ping" {
			errCh <- fmt.Errorf("got %q", req)
			return
		}
		if err := st.Send([]byte("pong")); err != nil {
			errCh <- err
			return
		}
		_, err = st.Recv(ctx)
		if err == nil {
			errCh <- errors.New("Recv succeeded after CloseWrite; want FIN/EOF")
			return
		}
		if pigeon.IsStreamReset(err) {
			errCh <- fmt.Errorf("CloseWrite surfaced as RESET_STREAM: %v", err)
			return
		}
		errCh <- nil
	}()

	st, err := client.OpenStream(ctx, "rpc")
	if err != nil {
		t.Fatalf("open: %v", err)
	}
	if err := st.Send([]byte("ping")); err != nil {
		t.Fatalf("send: %v", err)
	}
	if err := st.CloseWrite(); err != nil {
		t.Fatalf("CloseWrite: %v", err)
	}
	got, err := st.Recv(ctx)
	if err != nil {
		t.Fatalf("recv reply: %v", err)
	}
	if string(got) != "pong" {
		t.Fatalf("reply %q", got)
	}
	if err := <-errCh; err != nil {
		t.Fatal(err)
	}
}

func TestE2EWebTransportStreamResetAbortsPeerRecv(t *testing.T) {
	t.Parallel()
	backend, client, ctx, _ := pairedWebTransportSession(t, nil)

	errCh := make(chan error, 1)
	go func() {
		st, err := backend.AcceptStream(ctx, "abort")
		if err != nil {
			errCh <- err
			return
		}
		_, err = st.Recv(ctx)
		if err == nil {
			errCh <- errors.New("Recv succeeded after Reset")
			return
		}
		if !pigeon.IsStreamReset(err) {
			errCh <- fmt.Errorf("Recv error is not a stream reset: %v", err)
			return
		}
		errCh <- nil
	}()

	st, err := client.OpenStream(ctx, "abort")
	if err != nil {
		t.Fatalf("open: %v", err)
	}
	time.Sleep(100 * time.Millisecond)
	if err := st.Reset(); err != nil {
		t.Fatalf("Reset: %v", err)
	}
	select {
	case err := <-errCh:
		if err != nil {
			t.Fatal(err)
		}
	case <-time.After(3 * time.Second):
		t.Fatal("peer Recv did not return after Reset")
	}
}

// A session opens far more streams over its life than a QUIC peer may
// have open at once (quic-go's default is 100 incoming streams). Each
// stream both sides have read to its end must give its place back on
// every hop: client to relay, relay to backend, and the bridge between
// them. webtransport-go v0.14 made the application release that place
// explicitly, so a hop that never does stalls the session at its
// hundredth stream.
func TestE2EManySequentialStreams(t *testing.T) {
	// Well past one hop's default allowance of concurrent streams.
	const rounds = 250

	for _, carrier := range []struct {
		name         string
		webTransport bool
	}{{"quic", false}, {"webtransport", true}} {
		t.Run(carrier.name, func(t *testing.T) {
			t.Parallel()
			backend, client, ctx, _ := pairedSessionCarrier(t, nil, carrier.webTransport)

			errCh := make(chan error, 1)
			go func() {
				for i := 0; i < rounds; i++ {
					st, err := backend.AcceptStream(ctx, "rpc")
					if err != nil {
						errCh <- fmt.Errorf("backend accept %d: %w", i, err)
						return
					}
					req, err := st.Recv(ctx)
					if err != nil {
						errCh <- fmt.Errorf("backend recv %d: %w", i, err)
						return
					}
					if err := st.Send(req); err != nil {
						errCh <- fmt.Errorf("backend send %d: %w", i, err)
						return
					}
					if err := st.CloseWrite(); err != nil {
						errCh <- fmt.Errorf("backend close %d: %w", i, err)
						return
					}
					if _, err := st.Recv(ctx); !errors.Is(err, io.EOF) {
						errCh <- fmt.Errorf("backend stream %d ended with %v, want EOF", i, err)
						return
					}
				}
				errCh <- nil
			}()

			for i := 0; i < rounds; i++ {
				st, err := client.OpenStream(ctx, "rpc")
				if err != nil {
					t.Fatalf("open stream %d: %v", i, err)
				}
				want := fmt.Sprintf("ping %d", i)
				if err := st.Send([]byte(want)); err != nil {
					t.Fatalf("send %d: %v", i, err)
				}
				if err := st.CloseWrite(); err != nil {
					t.Fatalf("close write %d: %v", i, err)
				}
				got, err := st.Recv(ctx)
				if err != nil {
					t.Fatalf("stream %d: recv: %v", i, err)
				}
				if string(got) != want {
					t.Fatalf("stream %d: got %q, want %q", i, got, want)
				}
				if _, err := st.Recv(ctx); !errors.Is(err, io.EOF) {
					t.Fatalf("stream %d ended with %v, want EOF", i, err)
				}
			}
			if err := <-errCh; err != nil {
				t.Fatal(err)
			}
		})
	}
}

// When one side has used up the other's allowance of open streams (here
// a backend that leaves every stream unread), the relay refuses the
// streams it cannot forward and keeps forwarding. Once the allowance
// returns, new streams work again on the same session.
func TestE2EBridgeForwardsAgainAfterStreamExhaustion(t *testing.T) {
	// More than any hop's allowance; the test fails if nothing is refused.
	const maxStreams = 400

	for _, carrier := range []struct {
		name         string
		webTransport bool
	}{{"quic", false}, {"webtransport", true}} {
		t.Run(carrier.name, func(t *testing.T) {
			t.Parallel()
			backend, client, ctx, _ := pairedSessionCarrier(t, nil, carrier.webTransport)

			// The backend answers each stream and holds it without
			// reading its end, until told to read them all to the end.
			drain := make(chan struct{})
			backendErr := make(chan error, 1)
			go func() {
				var held []*pigeon.Stream
				accepted := make(chan *pigeon.Stream)
				go func() {
					for {
						st, err := backend.AcceptStream(ctx, "rpc")
						if err != nil {
							return
						}
						select {
						case accepted <- st:
						case <-ctx.Done():
							return
						}
					}
				}()
				serve := func(st *pigeon.Stream) error {
					req, err := st.Recv(ctx)
					if err != nil {
						return fmt.Errorf("backend recv: %w", err)
					}
					if err := st.Send(req); err != nil {
						return fmt.Errorf("backend send: %w", err)
					}
					// Half-close: Close would stop reading the stream and return
					// its slot, and this test holds the slots on purpose.
					return st.CloseWrite()
				}
				draining := false
				for {
					select {
					case st := <-accepted:
						if err := serve(st); err != nil {
							backendErr <- err
							return
						}
						if draining {
							_, _ = st.Recv(ctx)
						} else {
							held = append(held, st)
						}
					case <-drain:
						drain = nil
						draining = true
						for _, st := range held {
							_, _ = st.Recv(ctx)
						}
						held = nil
					case <-ctx.Done():
						return
					}
				}
			}()

			rpc := func(i int) error {
				st, err := client.OpenStream(ctx, "rpc")
				if err != nil {
					return fmt.Errorf("open: %w", err)
				}
				want := fmt.Sprintf("ping %d", i)
				if err := st.Send([]byte(want)); err != nil {
					return fmt.Errorf("send: %w", err)
				}
				if err := st.CloseWrite(); err != nil {
					return fmt.Errorf("close write: %w", err)
				}
				rctx, cancel := context.WithTimeout(ctx, 2*time.Second)
				defer cancel()
				got, err := st.Recv(rctx)
				if err != nil {
					_ = st.Reset()
					return fmt.Errorf("recv: %w", err)
				}
				if string(got) != want {
					return fmt.Errorf("got %q, want %q", got, want)
				}
				_, _ = st.Recv(ctx)
				return nil
			}

			refused := -1
			for i := 0; i < maxStreams; i++ {
				if err := rpc(i); err != nil {
					t.Logf("stream %d refused: %v", i, err)
					refused = i
					break
				}
			}
			if refused < 0 {
				t.Fatalf("%d streams left unread and none was refused; the test no longer reaches exhaustion", maxStreams)
			}

			close(drain)
			// The allowance comes back a few round trips after the
			// backend reads its streams to the end.
			deadline := time.Now().Add(15 * time.Second)
			for i := maxStreams; ; i++ {
				err := rpc(i)
				if err == nil {
					break
				}
				if time.Now().After(deadline) {
					t.Fatalf("no stream got through after the backend drained: %v", err)
				}
				time.Sleep(100 * time.Millisecond)
			}
			select {
			case err := <-backendErr:
				t.Fatal(err)
			default:
			}
		})
	}
}
