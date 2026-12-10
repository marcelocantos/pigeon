// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build pigeon_tamper

package main

import (
	"flag"
	"log/slog"
	"net"
	"net/http"
	"os"

	"github.com/marcelocantos/pigeon"
)

// 🎯T97.4: the tamper relay. This file is compiled only with
// -tags pigeon_tamper; the shipped relay never contains it.
var tamperControl = flag.String("tamper-control", "", "TEST BUILD ONLY: serve the tamper relay's control endpoint at this address (see tamper_relay.go)")

func installTestSeams(srv *pigeon.WebTransportServer) {
	if *tamperControl == "" {
		return
	}
	t := pigeon.NewTamper()
	t.Install(srv)
	ln, err := net.Listen("tcp", *tamperControl)
	if err != nil {
		slog.Error("tamper control: listen failed", "err", err)
		os.Exit(1)
	}
	slog.Warn("TAMPER RELAY: this build misbehaves on purpose", "control", ln.Addr().String())
	go func() { _ = http.Serve(ln, t.ControlHandler()) }()
}
