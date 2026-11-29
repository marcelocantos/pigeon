// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package main

import (
	"context"
	"errors"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"strings"
	"time"

	"github.com/marcelocantos/pigeon"
	"github.com/marcelocantos/pigeon/crypto"
	"github.com/marcelocantos/pigeon/pairing"
)

// runGoClient is the Go SDK's journey client (`pigeon-journey client-go
// <dir>`): the contract in main.go's package comment.
func runGoClient(dir string) error {
	ctx, cancel := context.WithTimeout(context.Background(), 4*time.Minute)
	defer cancel()
	const sdk = "go"
	identityPath := filepath.Join(dir, "identity.json")
	recordPath := filepath.Join(dir, "record")

	// Pair, store, and drop everything.
	token, err := os.ReadFile(filepath.Join(dir, "token"))
	if err != nil {
		return err
	}
	tlsCfg, err := clientTLSFromDir(dir) // the run's CA: verification on
	if err != nil {
		return err
	}
	var code string
	{
		id, err := crypto.NewFileIdentity(identityPath)
		if err != nil {
			return err
		}
		cer, err := pairing.Initiate(ctx, &pairing.InitiateArgs{Rendezvous: strings.TrimSpace(string(token)), Identity: id, TLS: tlsCfg})
		if err != nil {
			return fmt.Errorf("pair: %w", err)
		}
		code, err = cer.Code(ctx)
		if err != nil {
			cer.Close()
			return fmt.Errorf("pair: code: %w", err)
		}
		if err := writeSecret(filepath.Join(dir, "code"), code); err != nil {
			cer.Close()
			return err
		}
		rec, err := cer.Confirm(ctx)
		cer.Close()
		if err != nil {
			return fmt.Errorf("pair: confirm: %w", err)
		}
		blob, err := rec.Marshal()
		if err != nil {
			return err
		}
		if err := os.WriteFile(recordPath, blob, 0o600); err != nil {
			return err
		}
	}

	if _, err := waitFile(ctx, filepath.Join(dir, "ready"), nil, 3*time.Minute); err != nil {
		return err
	}

	// Reconnect from what was stored.
	id, err := crypto.NewFileIdentity(identityPath)
	if err != nil {
		return err
	}
	blob, err := os.ReadFile(recordPath)
	if err != nil {
		return err
	}
	rec, err := crypto.UnmarshalPairingRecord(blob, id.PublicKey())
	if err != nil {
		return err
	}
	sess, err := pigeon.Connect(ctx, &pigeon.ConnectArgs{
		Record:    rec,
		Identity:  id,
		TLS:       tlsCfg,
		Datagrams: map[string]uint64{datagramName: datagramID},
	})
	if err != nil {
		return fmt.Errorf("reconnect: %w", err)
	}
	defer sess.Close()

	st, err := sess.OpenStream(ctx, streamName)
	if err != nil {
		return err
	}
	if err := st.Send([]byte(upMsg(sdk))); err != nil {
		return err
	}
	reply, err := st.Recv(ctx)
	if err != nil {
		return fmt.Errorf("stream recv: %w", err)
	}
	if string(reply) != downMsg(sdk) {
		return fmt.Errorf("stream reply %q", reply)
	}
	if _, err := st.Recv(ctx); !errors.Is(err, io.EOF) {
		return fmt.Errorf("stream end: %v, want the backend's close record", err)
	}

	dg := sess.Datagram(datagramName)
	got := ""
	for i := 0; i < 20 && got == ""; i++ {
		if err := dg.Send([]byte(dgUpMsg(sdk))); err != nil {
			return err
		}
		rctx, rcancel := context.WithTimeout(ctx, 500*time.Millisecond)
		part, err := dg.Recv(rctx)
		rcancel()
		if err == nil {
			got = string(part.Payload)
		}
	}
	if got != dgDownMsg(sdk) {
		return fmt.Errorf("datagram reply %q", got)
	}

	if err := st.CloseWrite(); err != nil {
		return err
	}
	if err := sess.Close(); err != nil {
		return err
	}
	line := fmt.Sprintf("JOURNEY-RESULT sdk=%s code=%s peer=%s stream=ok datagram=ok close=ok", sdk, code, sess.PeerID())
	fmt.Println(line)
	return writeSecret(filepath.Join(dir, "result"), line+"\n")
}
