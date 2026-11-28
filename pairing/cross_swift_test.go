// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pairing

import "testing"

// TestCrossLanguagePairingGoAcceptorSwiftInitiator paired the Go acceptor
// (the C core's v1 hello/welcome/reveal/confirm JSON ceremony, via the
// removed cwire.RunAcceptor) with the Swift v1 driver in
// Sources/PigeonCore/PairingCeremony.swift, run as the pairing-peer-swift
// subprocess. Go and C now pair with protocol v2 (🎯T73.5) while Swift
// still speaks v1, so the two cannot pair, and the v1 Go API the test
// drove no longer exists (its last version is in commit 022cf89).
// 🎯T73.7 moves Swift pairing onto the v2 C core and restores this
// cross-language test against it.
func TestCrossLanguagePairingGoAcceptorSwiftInitiator(t *testing.T) {
	t.Skip("re-enabled by T73.7: Swift still pairs with protocol v1; Go and C pair with v2 (T73.5)")
}
