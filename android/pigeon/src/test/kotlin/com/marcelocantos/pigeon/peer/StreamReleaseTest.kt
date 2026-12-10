// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package com.marcelocantos.pigeon.peer

import com.marcelocantos.pigeon.PigeonException
import com.marcelocantos.pigeon.crypto.Identity
import com.marcelocantos.pigeon.testing.GoFixture
import java.net.HttpURLConnection
import kotlin.test.Test
import kotlin.test.assertContentEquals
import kotlin.test.assertEquals
import kotlin.test.assertFailsWith
import kotlin.test.assertNotNull
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout

/**
 * 🎯T97.12: a stream the application has finished with holds nothing. The
 * Kotlin SDK runs more request/response streams than a QUIC peer allows
 * open at once (100) through a real relay against a Go backend that
 * replies, closes and never reads the device's end; then abandons streams
 * after the reply without reading them to the end; then takes streams the
 * backend opens and abandons them too. Every stream must go through, so
 * [Stream.close] returned each stream's QUIC slot.
 */
class StreamReleaseTest {

    @Test
    fun streamsFinishedWithCloseReturnTheirSlots() = runBlocking {
        GoFixture.start(serveRpc = true).use { fx ->
            val token = fx.http("/token").trim()
            val identity = Identity.generate()
            try {
            val tls = RelayTLS(caCertFile = fx.relayCertFile)
            val record = pair(token, identity, confirm = { code ->
                fx.http("/sas", code, expectedStatus = HttpURLConnection.HTTP_NO_CONTENT)
                true
            }, tls = tls)
            fx.http("/ready", expectedStatus = HttpURLConnection.HTTP_NO_CONTENT)
            connectPaired(record, identity, tls = tls).use { session ->
                session.openStream("chat").use { chat ->
                    chat.send("ping".toByteArray())
                    assertContentEquals("echo: ping".toByteArray(), chat.recv())
                    chat.send("ack: echo: ping".toByteArray())
                    fx.http("/ack", expectedStatus = HttpURLConnection.HTTP_NO_CONTENT)
                }
                val rounds = 250 // well past one hop's allowance of 100

                // The backend replies and closes without reading our end; we
                // read the reply and the end, then close.
                repeat(rounds) { i ->
                    val st = withTimeout(30_000) { session.openStream("rpc") }
                    st.send("req $i".toByteArray())
                    st.closeWrite()
                    assertContentEquals("rpc: req $i".toByteArray(), st.recv())
                    assertEquals(PigeonException.EOF, assertFailsWith<PigeonException> { st.recv() }.code)
                    st.close()
                }

                // We abandon each stream after the reply, never reading its end.
                repeat(rounds) { i ->
                    val st = withTimeout(30_000) { session.openStream("rpc") }
                    st.send("abandon $i".toByteArray())
                    assertContentEquals("rpc: abandon $i".toByteArray(), st.recv())
                    st.close()
                }

                // Streams the backend opens; we read one message and abandon them.
                repeat(rounds) { i ->
                    val rpc = withTimeout(30_000) { session.openStream("rpc") }
                    rpc.send("tick".toByteArray())
                    val tick = assertNotNull(withTimeout(30_000) { session.acceptStream() }, "tick stream $i")
                    assertEquals("tick", tick.name)
                    assertContentEquals("tick".toByteArray(), tick.recv())
                    tick.close()
                    assertContentEquals("rpc: tick".toByteArray(), rpc.recv())
                    rpc.close()
                }
            }
            fx.awaitPass()
            } finally {
                identity.close()
            }
        }
    }
}
