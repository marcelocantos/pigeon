// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import "errors"

// ErrDatagramTooLarge is returned when a payload would need more than
// 65535 parts under the current max datagram payload.
var ErrDatagramTooLarge = errors.New("datagram too large to fragment")

// DatagramPart is one delivered piece of a logical datagram message
// (🎯T59). Whole messages arrive as a single part with Index=0, Total=1
// and MsgID=0. Multi-part messages share MsgID; parts are delivered as
// each QUIC datagram arrives — the library does not reassemble.
//
// The channel ID and the part header travel inside the datagram's
// ciphertext (docs/protocol-v2.md section 12.3); the only cleartext is
// the sequence number.
type DatagramPart struct {
	MsgID   uint32
	Index   uint16
	Total   uint16
	Payload []byte
}
