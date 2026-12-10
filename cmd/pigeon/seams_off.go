// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build !pigeon_tamper

package main

import "github.com/marcelocantos/pigeon"

// installTestSeams is the hook for the misbehaving-relay build tag
// (seams_tamper.go). The shipped relay has no seam: this does nothing,
// and neither the tamper engine nor its flag exists in the binary.
func installTestSeams(*pigeon.WebTransportServer) {}
