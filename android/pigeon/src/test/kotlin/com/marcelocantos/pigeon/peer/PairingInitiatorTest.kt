// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package com.marcelocantos.pigeon.peer

import com.marcelocantos.pigeon.PigeonException
import com.marcelocantos.pigeon.crypto.Identity
import com.marcelocantos.pigeon.crypto.PairingRecord
import com.marcelocantos.pigeon.crypto.testRecordBytes
import java.net.DatagramSocket
import java.security.SecureRandom
import java.util.Base64
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFailsWith
import kotlinx.coroutines.runBlocking

/** Pairing and reconnect argument checks that fail before any network I/O. */
class PairingInitiatorTest {

    // A v2 token (docs/protocol-v2.md section 8.2) for a relay nobody
    // listens on: a test that reached the network would fail differently.
    private fun token(expiry: Long, relayURL: String): String {
        val unused = DatagramSocket(0).use { it.localPort }
        val url = relayURL.replace("PORT", unused.toString()).toByteArray(Charsets.UTF_8)
        val id = "0123456789abcdef0123456789abcdef".toByteArray(Charsets.US_ASCII)
        val psk = ByteArray(32).also { SecureRandom().nextBytes(it) }
        val exp = ByteArray(8) { (expiry ushr (8 * it)).toByte() }
        val bin = byteArrayOf(2) + Identity.generate().publicKey + psk + exp +
            byteArrayOf(id.size.toByte()) + id + byteArrayOf(url.size.toByte()) + url
        return Base64.getUrlEncoder().withoutPadding().encodeToString(bin)
    }

    @Test fun tokenFieldsDecodeInTheCore() {
        PairingToken.decode(token(4_000_000_000, "https://127.0.0.1:PORT")).use { t ->
            assertEquals("0123456789abcdef0123456789abcdef", t.relayInstanceID)
            assertEquals(4_000_000_000, t.expiry.epochSecond)
        }
    }

    @Test fun malformedTokensAreRejected() = runBlocking {
        val identity = Identity.generate()
        for (bad in listOf("", "!!!", "AAAA", token(4_000_000_000, "https://127.0.0.1:PORT") + "A")) {
            val e = assertFailsWith<RuntimeException>(bad) { pair(bad, identity, { true }) }
            check(e is IllegalArgumentException || (e is PigeonException && e.code == PigeonException.MALFORMED)) {
                "token '$bad': $e"
            }
        }
    }

    @Test fun expiredTokenFailsBeforeAnyDial() = runBlocking {
        val e = assertFailsWith<PigeonException> {
            pair(token(1, "https://127.0.0.1:PORT"), Identity.generate(), { error("no code without a handshake") })
        }
        assertEquals(PigeonException.TOKEN_EXPIRED, e.code)
    }

    @Test fun reconnectRefusesARecordItCannotUse() = runBlocking {
        val me = Identity.generate()
        val peer = Identity.generate()
        val responder = PairingRecord.fromBytes(testRecordBytes(me, peer, role = PairingRecord.Role.RESPONDER))
        assertFailsWith<IllegalArgumentException> { connectPaired(responder, me) }
        val mine = PairingRecord.fromBytes(testRecordBytes(me, peer))
        assertFailsWith<IllegalArgumentException> { connectPaired(mine, Identity.generate()) }
        assertFailsWith<IllegalArgumentException> { connectPaired(mine, me, route = "x".repeat(MAX_ROUTE_BYTES + 1)) }
        assertFailsWith<IllegalArgumentException> { connectPaired(mine, me, route = "a\u0000b") }
        val plain = PairingRecord.fromBytes(testRecordBytes(me, peer, relayURL = "http://relay.example"))
        assertFailsWith<IllegalArgumentException> { connectPaired(plain, me) }
        Unit
    }
}
