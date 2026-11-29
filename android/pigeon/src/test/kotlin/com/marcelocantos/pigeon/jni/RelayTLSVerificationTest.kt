// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
package com.marcelocantos.pigeon.jni

import com.marcelocantos.pigeon.crypto.Identity
import com.marcelocantos.pigeon.peer.RelayTLS
import com.marcelocantos.pigeon.peer.pair
import com.marcelocantos.pigeon.testing.GoFixture
import kotlinx.coroutines.runBlocking
import org.junit.jupiter.api.Assertions.assertThrows
import org.junit.jupiter.api.Assertions.assertTrue
import org.junit.jupiter.api.Test

/**
 * 🎯T72.2 on the host JVM through JNI and the C core: with the default
 * [RelayTLS] the client verifies the relay's certificate against the
 * platform's roots, so a private relay's self-signed certificate is
 * refused before the greeting; trusting that certificate, or the
 * explicit opt-out, connects.
 */
class RelayTLSVerificationTest {
    private val roleRegister = 1
    private val verifyFailed = "relay certificate verification failed"

    @Test fun defaultTLSRefusesAnUntrustedRelay() = runBlocking {
        GoFixture.start().use { fx ->
            val port = fx.relayPort.toString()
            val refused = assertThrows(RuntimeException::class.java) {
                PigeonNative.connectionOpen("127.0.0.1", port, "", roleRegister,
                    "secret", false, null, null, 5_000, null, null)
            }
            assertTrue(refused.message!!.contains(verifyFailed), refused.message)

            // pair() with the default RelayTLS is refused the same way.
            val token = fx.http("/token").trim()
            val pairRefused = assertThrows(RuntimeException::class.java) {
                runBlocking { pair(token, Identity.generate(), confirm = { true }) }
            }
            assertTrue(pairRefused.message!!.contains(verifyFailed), pairRefused.message)

            // Trusting the relay's certificate, and the explicit opt-out, connect.
            for (tls in listOf(RelayTLS(caCertFile = fx.relayCertFile), RelayTLS(insecureSkipVerify = true))) {
                val h = PigeonNative.connectionOpen("127.0.0.1", port, "", roleRegister,
                    null, tls.insecureSkipVerify, tls.caCertFile, tls.caCertPem, 5_000, null, null)
                assertTrue(h != 0L)
                PigeonNative.connectionClose(h)
            }
        }
    }
}
