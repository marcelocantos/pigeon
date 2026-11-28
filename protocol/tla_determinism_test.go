// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package protocol_test

import (
	"bytes"
	"testing"

	"github.com/marcelocantos/pigeon/protocol"
)

func TestExportTLAIsDeterministic(t *testing.T) {
	p, err := protocol.LoadYAML("pairing.yaml")
	if err != nil {
		t.Fatal(err)
	}
	var first, second bytes.Buffer
	if err := p.ExportTLA(&first); err != nil {
		t.Fatal(err)
	}
	if err := p.ExportTLA(&second); err != nil {
		t.Fatal(err)
	}
	if !bytes.Equal(first.Bytes(), second.Bytes()) {
		t.Fatal("ExportTLA output must be stable across runs")
	}
}
