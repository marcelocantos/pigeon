// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package cwire

// #include "pigeon.h"
import "C"

import "unsafe"

// PairingRecordV1 mirrors the PROTOCOL v1 pigeon_v1_pairing_record that
// the v1 auth_request / auth_ok activation path (Connect,
// AcceptOnTransport, the Listener) derives its keys from. It holds a
// local private key, which v2 forbids; it is removed with that path by
// 🎯T73.4. v2 pairing produces crypto.PairingRecord (Pairing.Finish).
type PairingRecordV1 struct {
	PeerInstanceID string
	LocalPrivKey   []byte // 32 bytes, X25519
	LocalPubKey    []byte // 32 bytes, X25519
	PeerPubKey     []byte // 32 bytes, X25519
}

func recordFromC(rec *C.pigeon_v1_pairing_record) *PairingRecordV1 {
	pr := &PairingRecordV1{
		PeerInstanceID: C.GoString(&rec.peer_instance_id[0]),
		LocalPrivKey:   make([]byte, 32),
		LocalPubKey:    make([]byte, 32),
		PeerPubKey:     make([]byte, 32),
	}
	copy(pr.LocalPrivKey, (*[32]byte)(unsafe.Pointer(&rec.local_private_key[0]))[:])
	copy(pr.LocalPubKey, (*[32]byte)(unsafe.Pointer(&rec.local_public_key[0]))[:])
	copy(pr.PeerPubKey, (*[32]byte)(unsafe.Pointer(&rec.peer_public_key[0]))[:])
	return pr
}
