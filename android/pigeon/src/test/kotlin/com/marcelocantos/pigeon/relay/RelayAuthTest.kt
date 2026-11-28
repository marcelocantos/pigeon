// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package com.marcelocantos.pigeon.relay

import kotlin.test.Test
import kotlin.test.assertContentEquals
import kotlin.test.assertFailsWith

/**
 * 🎯T73.10: the Kotlin relay-auth proof matches the frozen Go vector
 * (relay_auth_test.go TestRelayAuthVector). Static private key
 * 0x01..0x20, relay ephemeral private key 0x40..0x5f.
 */
class RelayAuthTest {
    private fun hex(s: String): ByteArray =
        ByteArray(s.length / 2) { s.substring(2 * it, 2 * it + 2).toInt(16).toByte() }

    private val instanceID = "qqj_9wO1CyKX9PbhNQj3JA"
    private val staticPublic = hex("07a37cbc142093c8b755dc1b10e86cb426374ad16aa853ed0bdfc0b2b86d1c7c")
    private val challenge = hex("79a631eede1bf9c98f12032cdeadd0e7a079398fc786b88cc846ec89af85a51a")
    private val identity = RelayIdentity(ByteArray(32) { (0x01 + it).toByte() }, staticPublic)

    @Test
    fun `register proof matches Go vector`() {
        val want = hex("07a37cbc142093c8b755dc1b10e86cb426374ad16aa853ed0bdfc0b2b86d1c7c" +
            "dd4e88c058660f50fe61ae0d909f417d7638cd7ccf897ba8da7f02e638ea0a79")
        assertContentEquals(want, RelayAuth.proof(identity, RelayAuth.ROLE_REGISTER, instanceID, challenge))
    }

    @Test
    fun `listen proof matches Go vector`() {
        val want = hex("07a37cbc142093c8b755dc1b10e86cb426374ad16aa853ed0bdfc0b2b86d1c7c" +
            "2f23f15ba06e40bd5f883ef238c635c2da9f918fc0830c1521f6b5932738541a")
        assertContentEquals(want, RelayAuth.proof(identity, RelayAuth.ROLE_LISTEN, instanceID, challenge))
    }

    @Test
    fun `all-zero challenge is rejected`() {
        assertFailsWith<Exception> {
            RelayAuth.proof(identity, RelayAuth.ROLE_REGISTER, instanceID, ByteArray(32))
        }
    }
}
