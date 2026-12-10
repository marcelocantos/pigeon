// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
package com.marcelocantos.pigeon

import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import com.marcelocantos.pigeon.crypto.Identity
import com.marcelocantos.pigeon.peer.RelayTLS
import com.marcelocantos.pigeon.peer.connectPaired
import com.marcelocantos.pigeon.peer.pair
import java.net.HttpURLConnection
import java.net.URL
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Test
import org.junit.runner.RunWith

/** A physical-device oracle: fresh Go/Kotlin SAS, then a new encrypted session.
 * No JVM loopback, mock transport, or success-shaped skip is permitted. */
@RunWith(AndroidJUnit4::class)
class DeviceEchoTest {
    private fun control(url: String, method: String, body: String? = null): Int {
        val connection = URL(url).openConnection() as HttpURLConnection
        try {
            connection.requestMethod = method
            connection.connectTimeout = 5_000
            connection.readTimeout = 45_000
            if (body != null) {
                connection.doOutput = true
                connection.outputStream.use { it.write(body.toByteArray(Charsets.UTF_8)) }
            }
            return connection.responseCode
        } finally { connection.disconnect() }
    }

    @Test fun freshPairingThenEncryptedChat() = runBlocking {
        val args = InstrumentationRegistry.getArguments()
        val token = requireNotNull(args.getString("token")) { "missing fresh fixture token" }
        val relay = requireNotNull(args.getString("relay")) { "missing UDP relay URL" }
        val controlURL = requireNotNull(args.getString("control")) { "missing LAN fixture control URL" }
        require(token.isNotBlank() && relay.startsWith("https://") && controlURL.startsWith("http://")) {
            "device oracle arguments invalid"
        }
        val identity = Identity.generate()
        try {
        // A self-signed LAN relay is allowed ONLY by this explicit test parameter.
        // The public API and all production calls default to certificate verification.
        // The LAN relay's self-signed certificate is not on the device:
        // an explicit opt-out (🎯T72.2 residue: on-device verification).
        val localTLS = RelayTLS(insecureSkipVerify = true)
        val pairing = pair(token, identity,
            confirm = { sas -> control("$controlURL/sas", "POST", sas) == 204 }, tls = localTLS)
        assertEquals("fixture backend did not register after SAS", 204, control("$controlURL/ready", "GET"))
        connectPaired(pairing, identity, tls = localTLS).use { session ->
            session.openStream("chat").use { chat ->
                chat.send("ping".toByteArray(Charsets.UTF_8))
                assertArrayEquals("echo: ping".toByteArray(Charsets.UTF_8), chat.recv())
                // ACK over the same encrypted stream, only after byte-exact echo.
                chat.send("ack: echo: ping".toByteArray(Charsets.UTF_8))
                assertEquals("fixture did not receive byte-exact encrypted ACK", 204,
                    control("$controlURL/ack", "GET"))
            }
        }
        } finally {
            identity.close()
        }
    }
}
