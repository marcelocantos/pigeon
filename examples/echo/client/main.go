// echo-client — connects to a paired backend and demonstrates the
// new multi-channel pigeon API:
//   - "chat" stream: send each stdin line, print the backend's echo.
//   - "control" stream: type "/stats" to ask the backend its echo count.
//   - "ping" datagram: type "/ping <text>" to send a one-shot ping.
//   - "metric" datagram: type "/metric" to fetch the backend's count.
//
// Pair new backends with the sibling `pair` subcommand
// (./client pair --token ...).
//
// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package main

import (
	"bufio"
	"context"
	"encoding/base64"
	"encoding/json"
	"flag"
	"fmt"
	"log/slog"
	"os"
	"os/signal"
	"strings"
	"syscall"

	"github.com/marcelocantos/pigeon"
	"github.com/marcelocantos/pigeon/crypto"
)

// dgChannels matches the backend's declarations.
var dgChannels = map[string]uint64{
	"ping":   1,
	"metric": 2,
}

// The store is a JSON object mapping each backend's user-chosen name to
// its v2 pairing record (docs/protocol-v2.md section 9), base64url-nopad.
// The record names the backend by the instance ID computed from its
// authenticated static key, and holds the relay URL and the pairing
// secret (no private key); the file is written 0600.

func loadPeers(path string, identity crypto.Identity) (map[string]*crypto.PairingRecord, error) {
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
	for name, text := range stored {
		raw, err := base64.RawURLEncoding.DecodeString(text)
		if err != nil {
			return nil, fmt.Errorf("peer %s: %w", name, err)
		}
		rec, err := crypto.UnmarshalPairingRecord(raw, identity.PublicKey())
		if err != nil {
			return nil, fmt.Errorf("peer %s: %w", name, err)
		}
		if rec.Role != crypto.RoleInitiator {
			return nil, fmt.Errorf("peer %s: not a client-side record", name)
		}
		out[name] = rec
	}
	return out, nil
}

func savePeers(path string, peers map[string]*crypto.PairingRecord) error {
	stored := make(map[string]string, len(peers))
	for name, rec := range peers {
		raw, err := rec.Marshal()
		if err != nil {
			return fmt.Errorf("peer %s: %w", name, err)
		}
		stored[name] = base64.RawURLEncoding.EncodeToString(raw)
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

	store := flag.String("store", "peers.json", "path to persisted peer entries")
	idPath := flag.String("identity", "identity.json", "client identity keypair")
	peer := flag.String("peer", "", "name of the paired backend to connect to")
	flag.Parse()

	ctx, cancel := signal.NotifyContext(context.Background(), os.Interrupt, syscall.SIGTERM)
	defer cancel()

	if *peer == "" {
		slog.Error("--peer is required (or use `./client pair` to add a new one)")
		os.Exit(1)
	}

	identity, err := crypto.NewFileIdentity(*idPath)
	if err != nil {
		slog.Error("identity", "err", err)
		os.Exit(1)
	}

	peers, err := loadPeers(*store, identity)
	if err != nil {
		slog.Error("load store", "err", err)
		os.Exit(1)
	}
	entry, ok := peers[*peer]
	if !ok {
		slog.Error("unknown peer", "name", *peer)
		os.Exit(1)
	}

	// pigeon.Connect still runs the v1 activation, which needs a v1
	// record; reconnecting with the v2 record pairing stores is
	// re-enabled by 🎯T73.4 (the v2 session handshake). Until then the
	// client stops here.
	sess, err := connectV2(ctx, entry, identity)
	if err != nil {
		slog.Error("connect", "peer", entry.PeerInstanceID, "err", err)
		os.Exit(1)
	}
	defer sess.Close()

	chat, err := sess.OpenStream(ctx, "chat")
	if err != nil {
		slog.Error("open chat", "err", err)
		os.Exit(1)
	}
	ctrl, err := sess.OpenStream(ctx, "control")
	if err != nil {
		slog.Error("open control", "err", err)
		os.Exit(1)
	}
	ping := sess.Datagram("ping")
	metric := sess.Datagram("metric")

	// Reader goroutines for each incoming channel.
	go func() {
		for {
			msg, err := chat.Recv(ctx)
			if err != nil {
				return
			}
			fmt.Printf("[chat] %s\n", msg)
		}
	}()
	go func() {
		for {
			msg, err := ctrl.Recv(ctx)
			if err != nil {
				return
			}
			fmt.Printf("[ctrl] %s\n", msg)
		}
	}()
	go func() {
		for {
			p, err := ping.Recv(ctx)
			if err != nil {
				return
			}
			fmt.Printf("[ping] %s\n", p.Payload)
		}
	}()
	go func() {
		for {
			m, err := metric.Recv(ctx)
			if err != nil {
				return
			}
			fmt.Printf("[metric] %s\n", m.Payload)
		}
	}()

	fmt.Println("Connected. Type a chat message, or use one of:")
	fmt.Println("  /stats        — ask backend its echo count (control stream)")
	fmt.Println("  /ping <text>  — send a one-shot ping datagram")
	fmt.Println("  /metric       — request a metric datagram")

	scanner := bufio.NewScanner(os.Stdin)
	for scanner.Scan() {
		line := scanner.Text()
		switch {
		case line == "/stats":
			if err := ctrl.Send([]byte("stats")); err != nil {
				slog.Warn("ctrl send", "err", err)
				return
			}
		case strings.HasPrefix(line, "/ping "):
			if err := ping.Send([]byte(strings.TrimPrefix(line, "/ping "))); err != nil {
				slog.Warn("ping send", "err", err)
				return
			}
		case line == "/metric":
			if err := metric.Send([]byte("get")); err != nil {
				slog.Warn("metric send", "err", err)
				return
			}
		default:
			if err := chat.Send([]byte(line)); err != nil {
				slog.Warn("chat send", "err", err)
				return
			}
		}
	}
	if err := scanner.Err(); err != nil {
		slog.Warn("stdin", "err", err)
	}
}

// connectV2 is where the v2 session handshake on a v2 pairing record
// plugs in (🎯T73.4). pigeon.Connect takes only v1 records today.
func connectV2(_ context.Context, rec *crypto.PairingRecord, _ crypto.Identity) (*pigeon.Session, error) {
	return nil, fmt.Errorf("reconnect to %s with a v2 pairing record is re-enabled by T73.4", rec.PeerInstanceID)
}
