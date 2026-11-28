// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"bytes"
	"testing"
)

// TestRelayGreetingWireVectors locks the relay greeting variants. The
// register and listen forms share four wire shapes depending on which of
// (token, instance_id) are present; the encoder picks the right one.
func TestRelayGreetingWireVectors(t *testing.T) {
	t.Run("connect", func(t *testing.T) {
		got := EncodeRelayGreetingConnect("xyz123")
		want := []byte("connect:xyz123")
		if !bytes.Equal(got, want) {
			t.Fatalf("got %q want %q", got, want)
		}
		dec, err := DecodeRelayGreeting(got)
		if err != nil {
			t.Fatalf("decode: %v", err)
		}
		if dec.Variant != RelayGreetingConnect {
			t.Fatalf("variant: %v", dec.Variant)
		}
		if dec.InstanceId != "xyz123" {
			t.Fatalf("instance: %q", dec.InstanceId)
		}
	})

	suffixCases := []struct {
		name     string
		token    string
		instance string
		bare     string // expected wire for the "register"/"listen" prefix
	}{
		{"bare", "", "", ""},
		{"id only", "", "id-7", "::id-7"},
		{"token only", "secret", "", ":secret:"},
		{"both", "tok", "id-2", ":tok:id-2"},
	}
	variants := []struct {
		prefix  string
		variant RelayGreetingVariant
		encode  func(token, instance string) []byte
	}{
		{"register", RelayGreetingRegister, EncodeRelayGreetingRegister},
		{"listen", RelayGreetingListen, EncodeRelayGreetingListen},
	}
	for _, v := range variants {
		for _, tc := range suffixCases {
			t.Run(v.prefix+"/"+tc.name, func(t *testing.T) {
				want := v.prefix + tc.bare
				got := v.encode(tc.token, tc.instance)
				if string(got) != want {
					t.Fatalf("got %q want %q", got, want)
				}
				dec, err := DecodeRelayGreeting(got)
				if err != nil {
					t.Fatalf("decode: %v", err)
				}
				if dec.Variant != v.variant {
					t.Fatalf("variant: %v", dec.Variant)
				}
				if dec.Token != tc.token {
					t.Fatalf("token: got %q want %q", dec.Token, tc.token)
				}
				if dec.InstanceId != tc.instance {
					t.Fatalf("instance: got %q want %q", dec.InstanceId, tc.instance)
				}
			})
		}
	}
}
