// echo-backend daemon — accepts pigeon connections from paired clients
// and serves them on:
//   - "chat" stream: echoes each message back with an "echo: " prefix
//   - "control" stream: replies to "stats" with the running echo count
//   - "ping" datagram channel (id 1): echoes pings as "pong:..."
//   - "metric" datagram channel (id 2): replies with "echoes=N"
//
// Pair new clients with the sibling `pair` subcommand (./backend pair).
// The CLI dials the daemon's local backchannel socket; the daemon
// runs the responder side of the pairing ceremony, writes the resulting
// v2 PairingRecord into pairings.json, and the in-memory pairings map is
// updated atomically — no fsnotify, no restart.
//
// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package main

import (
	"context"
	"encoding/base64"
	"encoding/json"
	"flag"
	"fmt"
	"log/slog"
	"os"
	"os/signal"
	"sync"
	"sync/atomic"
	"syscall"

	"github.com/marcelocantos/pigeon"
	"github.com/marcelocantos/pigeon/backchannel"
	"github.com/marcelocantos/pigeon/crypto"
	"github.com/marcelocantos/pigeon/pairing"
)

// dgChannels declares the datagram channels both peers must agree on.
// Channel IDs are part of the wire protocol — changing them is a
// breaking change for clients in the field.
var dgChannels = map[string]uint64{
	"ping":   1,
	"metric": 2,
}

// appName is the backchannel disambiguator. Sharing it between the
// `pair` subcommand and the running daemon is how the CLI finds us.
const appName = "echo-backend"

// The store is a JSON object mapping each paired client's instance ID to
// its v2 pairing record (docs/protocol-v2.md section 9), base64url-nopad.
// The record holds the pairing secret but no private key; the file is
// written 0600. Keys are the instance IDs computed from the
// authenticated peer static keys, never names a client chose.

func loadPairings(path string, identity crypto.Identity) (map[string]*crypto.PairingRecord, error) {
	out := map[string]*crypto.PairingRecord{}
	b, err := os.ReadFile(path)
	if err != nil {
		if os.IsNotExist(err) {
			return out, nil
		}
		return nil, err
	}
	stored := map[string]string{}
	if err := json.Unmarshal(b, &stored); err != nil {
		return nil, err
	}
	for id, text := range stored {
		raw, err := base64.RawURLEncoding.DecodeString(text)
		if err != nil {
			return nil, fmt.Errorf("pairing %s: %w", id, err)
		}
		rec, err := crypto.UnmarshalPairingRecord(raw, identity.PublicKey())
		if err != nil {
			return nil, fmt.Errorf("pairing %s: %w", id, err)
		}
		if rec.PeerInstanceID != id || rec.Role != crypto.RoleResponder {
			return nil, fmt.Errorf("pairing %s: record is for peer %s", id, rec.PeerInstanceID)
		}
		out[id] = rec
	}
	return out, nil
}

func savePairings(path string, pairings map[string]*crypto.PairingRecord) error {
	stored := make(map[string]string, len(pairings))
	for id, rec := range pairings {
		raw, err := rec.Marshal()
		if err != nil {
			return fmt.Errorf("pairing %s: %w", id, err)
		}
		stored[id] = base64.RawURLEncoding.EncodeToString(raw)
	}
	b, err := json.MarshalIndent(stored, "", "  ")
	if err != nil {
		return err
	}
	return os.WriteFile(path, b, 0o600)
}

func main() {
	if len(os.Args) > 1 && os.Args[1] == "pair" {
		pairCmd(os.Args[2:])
		return
	}

	relay := flag.String("relay", "relay.example.com", "pigeon relay address")
	store := flag.String("store", "pairings.json", "path to persisted PairingRecords")
	idPath := flag.String("identity", "identity.json", "backend identity keypair")
	flag.Parse()

	ctx, cancel := signal.NotifyContext(context.Background(), os.Interrupt, syscall.SIGTERM)
	defer cancel()

	identity, err := loadIdentity(*idPath)
	if err != nil {
		slog.Error("identity", "err", err)
		os.Exit(1)
	}

	pairings, err := loadPairings(*store, identity)
	if err != nil {
		slog.Error("load store", "err", err)
		os.Exit(1)
	}
	slog.Info("loaded pairings", "total", len(pairings))

	var mu sync.RWMutex

	// Long-lived pairer for the backchannel handler to drive.
	pairer, err := pairing.Register(ctx, &pairing.Args{
		Relay:    *relay,
		Identity: identity,
	})
	if err != nil {
		slog.Error("pairing register", "err", err)
		os.Exit(1)
	}
	defer pairer.Close()

	bc, err := backchannel.Listen(&backchannel.ListenArgs{AppName: appName})
	if err != nil {
		slog.Error("backchannel listen", "err", err)
		os.Exit(1)
	}
	defer bc.Close()
	slog.Info("backchannel ready", "path", bc.Path())

	// Accept loop for the CLI side. Each accepted Session runs one
	// pairing ceremony, then closes; the daemon stays up.
	go func() {
		for {
			sess, err := bc.Accept(ctx)
			if err != nil {
				if ctx.Err() != nil {
					return
				}
				slog.Warn("backchannel accept", "err", err)
				continue
			}
			go handlePairingCLI(ctx, sess, pairer, &mu, &pairings, *store)
		}
	}()

	lis, id, err := pigeon.Register(ctx, &pigeon.RegisterArgs{
		Identity: identity,
		// pigeon.Register still runs the v1 activation, which needs a v1
		// record; the v2 records pairing now stores serve sessions once
		// 🎯T73.4 lands the v2 session handshake. Until then every
		// paired client is refused here.
		Pairing: func(clientID string) (*crypto.PairingRecordV1, error) {
			mu.RLock()
			_, paired := pairings[clientID]
			mu.RUnlock()
			if !paired {
				return nil, fmt.Errorf("unknown client %q", clientID)
			}
			return nil, fmt.Errorf("client %q is paired, but reconnect with a v2 pairing record is re-enabled by T73.4", clientID)
		},
		Relay:     *relay,
		Datagrams: dgChannels,
	})
	if err != nil {
		slog.Error("register", "err", err)
		os.Exit(1)
	}
	defer lis.Close()
	slog.Info("backend ready", "instance_id", id)

	for {
		sess, err := lis.Accept(ctx)
		if err != nil {
			if ctx.Err() != nil {
				return
			}
			slog.Warn("accept", "err", err)
			continue
		}
		go serveClient(ctx, sess)
	}
}

// serveClient handles all four channels for one connected client.
func serveClient(ctx context.Context, sess *pigeon.Session) {
	defer sess.Close()
	peer := sess.PeerID()
	slog.Info("client connected", "peer", peer)
	defer slog.Info("client disconnected", "peer", peer)

	var echoes atomic.Int64

	// chat: echo with prefix.
	go func() {
		chat, err := sess.AcceptStream(ctx, "chat")
		if err != nil {
			return
		}
		for {
			msg, err := chat.Recv(ctx)
			if err != nil {
				return
			}
			if err := chat.Send(append([]byte("echo: "), msg...)); err != nil {
				return
			}
			echoes.Add(1)
		}
	}()

	// control: reply to "stats" with the current echo count.
	go func() {
		ctrl, err := sess.AcceptStream(ctx, "control")
		if err != nil {
			return
		}
		for {
			msg, err := ctrl.Recv(ctx)
			if err != nil {
				return
			}
			switch string(msg) {
			case "stats":
				_ = ctrl.Send(fmt.Appendf(nil, "echoes=%d", echoes.Load()))
			default:
				_ = ctrl.Send(fmt.Appendf(nil, "unknown command: %s", msg))
			}
		}
	}()

	// ping: echo as "pong:<payload>", count toward echoes.
	go func() {
		ping := sess.Datagram("ping")
		for {
			p, err := ping.Recv(ctx)
			if err != nil {
				return
			}
			_ = ping.Send(append([]byte("pong:"), p.Payload...))
			echoes.Add(1)
		}
	}()

	// metric: ignore inbound payload, reply with current echo count.
	go func() {
		metric := sess.Datagram("metric")
		for {
			if _, err := metric.Recv(ctx); err != nil {
				return
			}
			_ = metric.Send(fmt.Appendf(nil, "echoes=%d", echoes.Load()))
		}
	}()

	<-ctx.Done()
}
