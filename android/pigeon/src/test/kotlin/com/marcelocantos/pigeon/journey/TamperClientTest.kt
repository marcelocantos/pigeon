// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package com.marcelocantos.pigeon.journey

import com.marcelocantos.pigeon.PigeonException
import com.marcelocantos.pigeon.crypto.Identity
import com.marcelocantos.pigeon.crypto.PairingRecord
import com.marcelocantos.pigeon.peer.DatagramChannelDef
import com.marcelocantos.pigeon.peer.RelayTLS
import com.marcelocantos.pigeon.peer.Session
import com.marcelocantos.pigeon.peer.Stream
import com.marcelocantos.pigeon.peer.connectPaired
import java.nio.file.Files
import java.nio.file.Path
import java.nio.file.StandardCopyOption
import java.nio.file.attribute.PosixFilePermissions
import kotlin.test.Test
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.async
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeoutOrNull
import org.junit.jupiter.api.Assumptions.assumeTrue

/**
 * The Kotlin SDK in the tamper harness (c/test/csdke2e, 🎯T97.4), run on
 * the desktop JVM through JNI. It runs only under the harness, which sets
 * PIGEON_JOURNEY_DIR: the client writes "pub" (its public key, hex), the
 * harness mints the pairing records and writes "record" then "ready", and
 * then for scenario i, after setting the tamper relay's plan, writes
 * "go.<i>". The client runs the workload of tamper_workload_test.go (two
 * streams and two datagram channels each way, a barrier stream, a close),
 * writes what it sent and what its SDK delivered to "log.<i>"
 * (tab-separated kind, channel, payload) and then "done.<i>". "quit" ends
 * it. A receive has no deadline: a wait that times out is abandoned and
 * closing the session ends it.
 */
class TamperClientTest {
    private companion object {
        const val HARNESS_WAIT_MS = 10 * 60_000L
    }


    private val msgs = 8
    private val dgs = 48
    private val streams = listOf("s1", "s2")
    private val channels = listOf("d1", "d2")
    private val barrier = "sync"

    private fun writeSecret(dir: Path, name: String, bytes: ByteArray) {
        val tmp = dir.resolve("$name.tmp")
        Files.write(tmp, bytes)
        Files.setPosixFilePermissions(tmp, PosixFilePermissions.fromString("rw-------"))
        Files.move(tmp, dir.resolve(name), StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING)
    }

    private fun filler(n: Int, seed: Int): String {
        val sb = StringBuilder(n)
        for (i in 0 until n) sb.append('a' + (i * 7 + seed) % 26)
        return sb.toString()
    }

    private fun streamPayload(sender: String, stream: String, j: Int) =
        "$sender|$stream|$j|${filler(20 + (j * 53) % 600, j)}"

    private fun dgPayload(sender: String, ch: String, j: Int) =
        "$sender|$ch|$j|${filler(20 + (j % 30) * 8, j)}"

    /** kind names how an error ended a stream or a connect, in the Go harness's words. */
    private fun kind(e: Throwable): String {
        if (e is PigeonException) {
            return when (e.code) {
                PigeonException.EOF -> "eof"
                PigeonException.TRUNCATED -> "truncated"
                PigeonException.RESET -> "reset"
                PigeonException.AUTH -> "auth"
                PigeonException.PROTOCOL -> "protocol"
                PigeonException.ABORTED -> "aborted"
                PigeonException.SESSION_LOST -> "lost"
                PigeonException.HANDSHAKE -> "handshake"
                PigeonException.TIMEOUT -> "timeout"
                PigeonException.UNKNOWN_PEER -> "unknown-peer"
                else -> "other:code${e.code}"
            }
        }
        return "other:${e.message}".replace('\t', ' ').replace('\n', ' ')
    }

    private class Log {
        val lines = ArrayList<String>()
        @Synchronized fun add(kind: String, ch: String, payload: String) {
            lines.add("$kind\t$ch\t$payload")
        }
        @Synchronized fun text() = lines.joinToString("\n") + "\n"
    }

    @Test
    fun tamper() = runBlocking {
        val env = System.getenv("PIGEON_JOURNEY_DIR") ?: ""
        assumeTrue(env.isNotEmpty(), "runs only under the tamper harness (c/test/csdke2e)")
        val dir = Path.of(env)
        HarnessWatch.start(dir)
        val tls = RelayTLS(caCertFile = dir.resolve("relay-ca.pem").toString())
        val chans = listOf(DatagramChannelDef("d1", 1), DatagramChannelDef("d2", 2))

        val identity = Identity.generate()
        writeSecret(dir, "pub", (identity.publicKey.joinToString("") { "%02x".format(it) } + "\n").toByteArray())
        awaitHarness("ready") { Files.exists(dir.resolve("ready")) }
        val record = PairingRecord.fromBytes(Files.readAllBytes(dir.resolve("record")))

        var i = 0
        while (true) {
            awaitHarness("go.$i or quit") {
                Files.exists(dir.resolve("go.$i")) || Files.exists(dir.resolve("quit"))
            }
            if (!Files.exists(dir.resolve("go.$i"))) return@runBlocking
            val lg = Log()
            try {
                runScenario(lg, record, identity, tls, chans)
            } finally {
                writeSecret(dir, "log.$i", lg.text().toByteArray())
                writeSecret(dir, "done.$i", "done\n".toByteArray())
            }
            i++
        }
    }

    /**
     * Waits for the harness's next file. The harness spends under three
     * minutes between two; a client it has abandoned fails here.
     */
    private suspend fun awaitHarness(what: String, there: () -> Boolean) {
        withTimeoutOrNull(HARNESS_WAIT_MS) {
            while (!there()) delay(50)
        } ?: error("no $what within $HARNESS_WAIT_MS ms")
    }

    private suspend fun runScenario(
        lg: Log, record: PairingRecord, identity: Identity, tls: RelayTLS, chans: List<DatagramChannelDef>,
    ) = coroutineScope scenario@{
        val me = "c"
        val session: Session = try {
            withTimeoutOrNull(30_000) { connectPaired(record, identity, tls = tls, datagramChannels = chans) }
        } catch (e: Throwable) {
            lg.add("CONNECT", "", kind(e))
            return@scenario
        } ?: run {
            lg.add("CONNECT", "", "timeout")
            return@scenario
        }
        lg.add("CONNECT", "", "ok")
        var aborted = false
        fun note(k: String) {
            if (k == "auth" || k == "protocol" || k == "aborted") aborted = true
        }

        try {
            // A: the streams and the barrier.
            val open = HashMap<String, Stream>()
            for (name in streams + barrier) {
                try {
                    val st = withTimeoutOrNull(5_000) { session.openStream(name) }
                    if (st != null) open[name] = st else lg.add("END", name, "open:timeout")
                } catch (e: Throwable) {
                    lg.add("END", name, "open:${kind(e)}")
                    // The session's watcher may already have aborted it (a stray primary record).
                    note(kind(e))
                }
            }

            // The datagram receive loops run until the session closes.
            var quiet = false
            val dg = HashMap<String, com.marcelocantos.pigeon.peer.Datagram>()
            for (ch in channels) dg[ch] = session.getDatagram(ch)
            val loops = channels.map { ch ->
                async(Dispatchers.IO) {
                    while (true) {
                        try {
                            val b = dg[ch]!!.recv()
                            if (!quiet) lg.add("DGRECV", ch, String(b, Charsets.UTF_8))
                        } catch (e: PigeonException) {
                            break
                        } catch (e: Throwable) {
                            break
                        }
                    }
                }
            }

            // B: the messages, interleaved, then each stream's close.
            val sendOK = open.keys.filter { it in streams }.toMutableSet()
            for (j in 0 until msgs) {
                for (name in streams) {
                    val st = open[name] ?: continue
                    if (name !in sendOK) continue
                    val pl = streamPayload(me, name, j)
                    lg.add("SEND", name, pl)
                    try {
                        st.send(pl.toByteArray())
                    } catch (e: Throwable) {
                        lg.add("SENDERR", name, kind(e))
                        note(kind(e))
                        sendOK.remove(name)
                    }
                }
            }
            for (name in streams) {
                val st = open[name] ?: continue
                if (name !in sendOK) continue
                try {
                    st.closeWrite()
                    lg.add("SENDCLOSE", name, "")
                } catch (e: Throwable) {
                    lg.add("SENDERR", name, "close:${kind(e)}")
                }
            }

            // C: the datagrams, paced.
            for (j in 0 until dgs) {
                for (ch in channels) {
                    val pl = dgPayload(me, ch, j)
                    lg.add("DGSEND", ch, pl)
                    try {
                        dg[ch]!!.send(pl.toByteArray())
                    } catch (e: Throwable) {
                        lg.add("SENDERR", ch, "dg:${kind(e)}")
                    }
                }
                delay(6)
            }

            // D: every stream to its end.
            val deadline = System.nanoTime() + 6_000_000_000L
            for (name in streams) {
                val st = open[name] ?: continue
                while (true) {
                    val left = (deadline - System.nanoTime()) / 1_000_000
                    if (left <= 0) {
                        lg.add("END", name, "timeout")
                        break
                    }
                    val got = CompletableDeferred<Result<ByteArray>>()
                    val job = launch(Dispatchers.IO) { got.complete(runCatching { st.recv() }) }
                    val r = withTimeoutOrNull(minOf(left, 3_000)) { got.await() }
                    if (r == null) {
                        lg.add("END", name, "timeout")
                        job.cancel()
                        break
                    }
                    if (r.isSuccess) {
                        lg.add("RECV", name, String(r.getOrThrow(), Charsets.UTF_8))
                        continue
                    }
                    val e = r.exceptionOrNull()!!
                    lg.add("END", name, kind(e))
                    note(kind(e))
                    if (e is PigeonException && e.code == PigeonException.EOF) {
                        // Bytes after the close record abort the session, but only a read looks.
                        val again = CompletableDeferred<Result<ByteArray>>()
                        launch(Dispatchers.IO) { again.complete(runCatching { st.recv() }) }
                        val r2 = withTimeoutOrNull(300) { again.await() }
                        if (r2 != null && r2.isSuccess) {
                            lg.add("RECV", name, String(r2.getOrThrow(), Charsets.UTF_8))
                        } else if (r2 != null) {
                            val k = kind(r2.exceptionOrNull()!!)
                            lg.add("AFTER", name, k)
                            note(k)
                        }
                    }
                    break
                }
            }

            // E: the datagrams still in flight.
            delay(500)
            quiet = true

            // The barrier: the responder says "done" once it has read everything.
            open[barrier]?.let { st ->
                val got = CompletableDeferred<Result<ByteArray>>()
                launch(Dispatchers.IO) { got.complete(runCatching { st.recv() }) }
                val r = withTimeoutOrNull(6_000) { got.await() }
                when {
                    r == null -> lg.add("END", barrier, "timeout")
                    r.isSuccess -> lg.add("RECV", barrier, String(r.getOrThrow(), Charsets.UTF_8))
                    else -> lg.add("END", barrier, kind(r.exceptionOrNull()!!))
                }
            }

            // F: the session's end. The Kotlin SDK reports no end of its own: an
            // abort is the one a stream reported; otherwise this side's close.
            lg.add("SESSION", "", if (aborted) "aborted" else "local-closed")
            loops.forEach { it.cancel() }
        } finally {
            withTimeoutOrNull(5_000) { runCatching { session.close() } }
        }
    }
}
