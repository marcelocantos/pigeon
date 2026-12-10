// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package com.marcelocantos.pigeon.peer

import com.marcelocantos.pigeon.crypto.Identity
import com.marcelocantos.pigeon.crypto.PairingArtifact
import com.marcelocantos.pigeon.crypto.PairingRecord
import com.marcelocantos.pigeon.testing.GoFixture
import java.net.HttpURLConnection
import kotlin.test.Test
import kotlin.test.assertContentEquals
import kotlin.test.assertEquals
import kotlinx.coroutines.runBlocking

/**
 * The Kotlin SDK pairs with a Go v2 backend through a local relay
 * (Noise_IKpsk2 "pair", code checked by the backend), stores and reloads
 * the record as an app would, reconnects on a fresh connection
 * (Noise_IKpsk2 "session") and exchanges stream messages both ways.
 * Every handshake and record runs in the C core via JNI.
 */
class GoBackendPairingTest {

    @Test
    fun pairsWithAndReconnectsToAGoBackend() = runBlocking {
        GoFixture.start().use { fx ->
            val token = fx.http("/token").trim()
            val identity = Identity.generate()
            try {
            val tls = RelayTLS(caCertFile = fx.relayCertFile) // trust the private relay's self-signed certificate
            var shown = ""
            val record = pair(token, identity, confirm = { code ->
                shown = code
                // 204 only if the backend derived the same code.
                fx.http("/sas", code, expectedStatus = HttpURLConnection.HTTP_NO_CONTENT)
                true
            }, tls = tls)
            assertEquals(6, shown.length)
            assertEquals(PairingRecord.Role.INITIATOR, record.role)
            assertContentEquals(identity.publicKey, record.localStaticPublic)

            // What an app persists, and reloads after a restart.
            val stored = PairingArtifact.fromText(PairingArtifact.mint(record).toText())
            assertEquals(record, stored.record)

            fx.http("/ready", expectedStatus = HttpURLConnection.HTTP_NO_CONTENT)
            connectPaired(stored.record, identity, tls = tls).use { session ->
                assertEquals(record.peerInstanceID, session.peerInstanceID)
                session.openStream("chat").use { chat ->
                    chat.send("ping".toByteArray())
                    assertContentEquals("echo: ping".toByteArray(), chat.recv())
                    chat.send("ack: echo: ping".toByteArray())
                    fx.http("/ack", expectedStatus = HttpURLConnection.HTTP_NO_CONTENT)
                }
            }
            fx.awaitPass()
            } finally {
                identity.close()
            }
        }
    }
}
