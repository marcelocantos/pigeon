// echo-client `pair` subcommand — runs one initiator-side pairing
// ceremony against a token produced by `./backend pair`, prompts for
// confirmation, and writes the resulting v2 pairing record to peers.json.
//
// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package main

import (
	"bufio"
	"context"
	"flag"
	"fmt"
	"log/slog"
	"os"
	"os/signal"
	"strings"
	"syscall"

	"github.com/marcelocantos/pigeon/crypto"
	"github.com/marcelocantos/pigeon/pairing"
)

func pairCmd(args []string) {
	fs := flag.NewFlagSet("pair", flag.ExitOnError)
	store := fs.String("store", "peers.json", "path to persisted peer entries")
	idPath := fs.String("identity", "identity.json", "client identity keypair")
	name := fs.String("name", "", "name to store the new pairing under")
	token := fs.String("token", "", "rendezvous token from `backend pair`")
	fs.Parse(args)

	ctx, cancel := signal.NotifyContext(context.Background(), os.Interrupt, syscall.SIGTERM)
	defer cancel()

	if *name == "" || *token == "" {
		slog.Error("--name and --token are required")
		os.Exit(1)
	}

	identity, err := crypto.NewFileIdentity(*idPath)
	if err != nil {
		slog.Error("identity", "err", err)
		os.Exit(1)
	}

	cer, err := pairing.Initiate(ctx, &pairing.InitiateArgs{
		Rendezvous: *token,
		Identity:   identity,
	})
	if err != nil {
		slog.Error("initiate", "err", err)
		os.Exit(1)
	}
	defer cer.Close()

	code, err := cer.Code(ctx)
	if err != nil {
		slog.Error("derive code", "err", err)
		return
	}
	fmt.Printf("Confirmation code: %s\n", code)
	fmt.Print("Does the code match the one shown on the backend? [y/N] ")

	ans, _ := bufio.NewReader(os.Stdin).ReadString('\n')
	if strings.TrimSpace(strings.ToLower(ans)) != "y" {
		// Send the reject verdict; neither side stores a record.
		if err := cer.Reject(ctx); err != nil {
			slog.Warn("reject", "err", err)
		}
		slog.Info("ceremony rejected")
		return
	}

	rec, err := cer.Confirm(ctx)
	if err != nil {
		slog.Error("confirm ceremony", "err", err)
		return
	}

	peers, err := loadPeers(*store, identity)
	if err != nil {
		slog.Error("load store", "err", err)
		return
	}
	peers[*name] = rec
	if err := savePeers(*store, peers); err != nil {
		slog.Error("save store", "err", err)
		return
	}
	slog.Info("paired", "name", *name, "peer", rec.PeerInstanceID, "total", len(peers))
}
