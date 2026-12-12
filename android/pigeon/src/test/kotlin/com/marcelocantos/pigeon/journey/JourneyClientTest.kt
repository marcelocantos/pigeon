// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package com.marcelocantos.pigeon.journey

import com.marcelocantos.pigeon.PigeonException
import com.marcelocantos.pigeon.crypto.Identity
import com.marcelocantos.pigeon.crypto.PairingArtifact
import com.marcelocantos.pigeon.peer.DatagramChannelDef
import com.marcelocantos.pigeon.peer.RelayTLS
import com.marcelocantos.pigeon.peer.connectPaired
import com.marcelocantos.pigeon.peer.pair
import java.nio.file.Files
import java.nio.file.Path
import java.nio.file.StandardCopyOption
import java.nio.file.attribute.PosixFilePermissions
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFailsWith
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.async
import kotlinx.coroutines.delay
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeoutOrNull
import org.junit.jupiter.api.Assumptions.assumeTrue

/**
 * The Kotlin SDK's journey client (cmd/pigeon-journey, 🎯T73.13), run on
 * the desktop JVM through JNI. It runs only under the journey, which
 * sets PIGEON_JOURNEY_DIR; the journey fails if it does not write its
 * result, so a skip here cannot pass the journey. The contract is in
 * cmd/pigeon-journey/main.go.
 */
class JourneyClientTest {

    private val sdk = "kotlin"

    private fun writeSecret(dir: Path, name: String, bytes: ByteArray) {
        val tmp = dir.resolve("$name.tmp")
        Files.write(tmp, bytes)
        Files.setPosixFilePermissions(tmp, PosixFilePermissions.fromString("rw-------"))
        Files.move(tmp, dir.resolve(name), StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING)
    }

    @Test
    fun journey() = runBlocking {
        val env = System.getenv("PIGEON_JOURNEY_DIR") ?: ""
        assumeTrue(env.isNotEmpty(), "runs only under cmd/pigeon-journey")
        val dir = Path.of(env)
        HarnessWatch.start(dir)
        // The run's CA: the client verifies the relay's chain and host.
        val tls = RelayTLS(caCertFile = dir.resolve("relay-ca.pem").toString())
        val channels = listOf(DatagramChannelDef("dg", 1))

        // Pair, store, and drop everything.
        val token = String(Files.readAllBytes(dir.resolve("token")), Charsets.UTF_8).trim()
        var code = ""
        run {
            val identity = Identity.generate()
            val record = pair(token, identity, confirm = { c ->
                code = c
                writeSecret(dir, "code", c.toByteArray())
                true
            }, tls = tls)
            writeSecret(dir, "record", PairingArtifact.mint(record).toText().toByteArray())
            writeSecret(dir, "identity", identity.exportPrivateKey())
        }

        val ready = dir.resolve("ready")
        val deadline = System.nanoTime() + 180_000_000_000L
        while (!Files.exists(ready)) {
            check(System.nanoTime() < deadline) { "no ready file" }
            delay(100)
        }

        // Reconnect from what was stored.
        val identity = Identity.fromPrivateKey(Files.readAllBytes(dir.resolve("identity")))
        val record = PairingArtifact.fromText(String(Files.readAllBytes(dir.resolve("record")), Charsets.UTF_8)).record
        val session = connectPaired(record, identity, tls = tls, datagramChannels = channels)
        val peer = session.peerInstanceID
        session.use {
            val st = session.openStream("echo")
            st.send("up from $sdk".toByteArray())
            assertEquals("down to $sdk", String(st.recv(), Charsets.UTF_8))
            val end = assertFailsWith<PigeonException> { st.recv() }
            assertEquals(PigeonException.EOF, end.code, "the backend's close record ends the stream")

            // Datagrams are unreliable: one receive waits while the
            // datagram is resent until the reply arrives. (A receive has
            // no deadline; closing the session ends it.)
            val dg = session.getDatagram("dg")
            val reply = async(Dispatchers.IO) { String(dg.recv(), Charsets.UTF_8) }
            var got: String? = null
            for (i in 0 until 20) {
                dg.send("dg up from $sdk".toByteArray())
                got = withTimeoutOrNull(500) { reply.await() }
                if (got != null) break
            }
            assertEquals("dg down to $sdk", got)
            st.closeWrite()
        }
        val line = "JOURNEY-RESULT sdk=$sdk code=$code peer=$peer stream=ok datagram=ok close=ok"
        println(line)
        writeSecret(dir, "result", "$line\n".toByteArray())
    }
}
