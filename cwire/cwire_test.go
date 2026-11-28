// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package cwire_test

import (
	"bytes"
	"encoding/binary"
	"testing"

	"github.com/marcelocantos/pigeon/cwire"
)

// TestUvarintMatchesGo proves the C uvarint encoder emits the same
// bytes as encoding/binary.PutUvarint for the same input. This is the
// foundational byte-parity check between Go and C.
func TestUvarintMatchesGo(t *testing.T) {
	cases := []uint64{0, 1, 127, 128, 300, 16384, 1 << 32, 1 << 63}
	for _, v := range cases {
		want := make([]byte, binary.MaxVarintLen64)
		want = want[:binary.PutUvarint(want, v)]
		got := cwire.EncodeUvarint(v)
		if !bytes.Equal(got, want) {
			t.Errorf("v=%d: C %x != Go %x", v, got, want)
		}

		v2, n, err := cwire.DecodeUvarint(want)
		if err != nil {
			t.Errorf("v=%d: decode: %v", v, err)
			continue
		}
		if n != len(want) {
			t.Errorf("v=%d: decode consumed %d, want %d", v, n, len(want))
		}
		if v2 != v {
			t.Errorf("v=%d: decode value %d", v, v2)
		}
	}
}
