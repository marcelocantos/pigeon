// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
package com.marcelocantos.pigeon.jni

import com.marcelocantos.pigeon.PigeonException
import com.marcelocantos.pigeon.crypto.Identity
import com.marcelocantos.pigeon.peer.RelayTLS
import com.marcelocantos.pigeon.peer.connectPaired
import com.marcelocantos.pigeon.peer.pair
import com.marcelocantos.pigeon.testing.GoFixture
import java.io.File
import java.net.HttpURLConnection
import java.util.concurrent.CountDownLatch
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit
import kotlinx.coroutines.runBlocking
import org.junit.jupiter.api.Assertions.assertArrayEquals
import org.junit.jupiter.api.Assertions.assertThrows
import org.junit.jupiter.api.Assertions.assertTrue
import org.junit.jupiter.api.Test

/** A real desktop JNI ngtcp2 connection against a private Go relay and the
 * one-shot Go v2 backend. No device, mock transport, public relay, or
 * success-shaped skip. The native Android-arm64 binary still needs the
 * separate device instrumentation oracle. */
class NativeConnectionLifecycleTest {

    @Test fun failedConnectLiveOwnershipAndRecvFirstReply() = runBlocking {
        GoFixture.start().use { fx ->
            val token = fx.http("/token").trim()
            check(token.isNotEmpty()) { "fixture returned empty pairing token" }
            val identity = Identity.generate()
            val tls = RelayTLS(caCertFile = fx.relayCertFile, timeoutMs = 5_000) // the private relay's certificate
            val record = pair(token, identity,
                confirm = { code -> fx.http("/sas", code); true }, tls = tls)
            fx.http("/ready")

            // Native QUIC failure must return no handle and leave a subsequent
            // legitimate connection possible. The unused port is local/private.
            val unused = GoFixture.freePort(false)
            val beforeFailedDials = File("/dev/fd").list()?.size
                ?: error("/dev/fd unavailable for native failed-connect leak oracle")
            repeat(8) {
                assertThrows(RuntimeException::class.java) {
                    PigeonNative.connectionOpen("127.0.0.1", unused.toString(),
                        record.peerInstanceID, 0, null, false, fx.relayCertFile, null, 250, null, null)
                }
            }
            val afterFailedDials = File("/dev/fd").list()?.size
                ?: error("/dev/fd disappeared during failed-connect leak oracle")
            assertTrue(afterFailedDials <= beforeFailedDials + 3,
                "failed native connects leaked descriptors: $beforeFailedDials -> $afterFailedDials")

            val session = connectPaired(record, identity, tls = tls)
            val pool = Executors.newSingleThreadExecutor()
            try {
                val stream = session.openStreamBlocking("chat")
                // Receive is already waiting before the second JVM lane
                // enters native send. A connection-wide blocking mutex
                // would time out here instead of delivering the echo.
                val entered = CountDownLatch(1)
                val receiving = pool.submit<ByteArray> {
                    entered.countDown()
                    stream.recvBlocking()
                }
                check(entered.await(2, TimeUnit.SECONDS)) { "receive lane never started" }
                Thread.sleep(100)
                stream.sendBlocking("ping".toByteArray())
                val reply = try { receiving.get(12, TimeUnit.SECONDS) } catch (t: Throwable) {
                    throw AssertionError("native recv failed; fixture: ${fx.fixtureLog()}; relay: ${fx.relayLog()}", t)
                }
                assertArrayEquals("echo: ping".toByteArray(), reply)
                // An application-level acknowledgment, not a timing delay:
                // the backend may report PASS only after the native caller
                // has verified the exact encrypted echo bytes.
                stream.sendBlocking("ack: echo: ping".toByteArray())
                fx.http("/ack", expectedStatus = HttpURLConnection.HTTP_NO_CONTENT)
                fx.awaitPass()

                // Close the session while a recv is parked on the live
                // connection: close must wake it (connection shutdown) and
                // free nothing under it.
                val parked = pool.submit<Throwable?> {
                    try { stream.recvBlocking(); null } catch (t: Throwable) { t }
                }
                session.close()
                val err = parked.get(5, TimeUnit.SECONDS)
                assertTrue(err is PigeonException || err is IllegalStateException, "parked recv ended with $err")
            } finally {
                pool.shutdownNow()
                session.close()
            }
        }
    }
}
