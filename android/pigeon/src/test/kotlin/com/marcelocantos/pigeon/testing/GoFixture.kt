// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package com.marcelocantos.pigeon.testing

import java.io.IOException
import java.net.DatagramSocket
import java.net.HttpURLConnection
import java.net.ServerSocket
import java.net.URL
import java.nio.file.Files
import java.nio.file.Path
import java.util.concurrent.TimeUnit

/**
 * A private Go relay (cmd/pigeon) on loopback ports plus the one-shot Go
 * v2 backend fixture (cmd/pigeon-android-fixture): it registers for
 * pairing, serves the token on /token, checks the code on /sas, then
 * registers its backend (/ready), accepts one reconnect and runs the
 * "chat" exchange ping -> "echo: ping" -> "ack: echo: ping" (/ack).
 * No device, mock transport or public relay.
 */
internal class GoFixture private constructor(
    private val tmp: Path,
    private val relay: Process,
    private val fixture: Process,
    /** The relay's QUIC port on 127.0.0.1. */
    val relayPort: Int,
    /** The relay's self-signed certificate (PEM), for RelayTLS(caCertFile = ...). */
    val relayCertFile: String,
    /** The fixture's HTTP control base URL. */
    val control: String,
) : AutoCloseable {

    fun fixtureLog(): String = text(tmp.resolve("fixture.log"))
    fun relayLog(): String = text(tmp.resolve("relay.log"))

    /**
     * What the fixture and relay processes are doing, with their logs:
     * the cause behind a failed control call (a refused connection only
     * says the fixture has gone).
     */
    fun diagnostics(): String {
        fun state(p: Process) = if (p.isAlive) "running" else "exited ${p.exitValue()}"
        return "fixture ${state(fixture)}, relay ${state(relay)}\n" +
            "--- fixture log ---\n${fixtureLog()}\n--- relay log ---\n${relayLog()}"
    }

    fun http(path: String, body: String? = null, expectedStatus: Int? = null): String {
        val c = URL("$control$path").openConnection() as HttpURLConnection
        try {
            c.connectTimeout = 3_000
            c.readTimeout = 40_000
            if (body != null) {
                c.requestMethod = "POST"
                c.doOutput = true
                c.outputStream.use { it.write(body.toByteArray(Charsets.UTF_8)) }
            }
            val status = c.responseCode
            check(if (expectedStatus == null) status in 200..299 else status == expectedStatus) {
                "$path: HTTP $status${expectedStatus?.let { ", expected $it" } ?: ""}; ${diagnostics()}"
            }
            return c.inputStream.bufferedReader().use { it.readText() }
        } catch (e: IOException) {
            throw IllegalStateException("$path: $e; ${diagnostics()}", e)
        } finally { c.disconnect() }
    }

    /** The fixture reported DEVICE_ORACLE_PASS and exited 0. */
    fun awaitPass() {
        check(fixture.waitFor(PROCESS_WAIT_S, TimeUnit.SECONDS) && fixture.exitValue() == 0) {
            "fixture did not pass: ${diagnostics()}"
        }
        check(fixtureLog().contains("DEVICE_ORACLE_PASS")) { "no PASS line: ${diagnostics()}" }
    }

    override fun close() {
        fixture.destroyForcibly()
        relay.destroyForcibly()
        check(fixture.waitFor(5, TimeUnit.SECONDS)) { "fixture survived forced stop" }
        check(relay.waitFor(5, TimeUnit.SECONDS)) { "relay survived forced stop" }
        tmp.toFile().deleteRecursively()
    }

    companion object {
        // Bounds on waits that end as soon as the process is ready (or
        // done): generous, because a loaded machine (`make bullseye` runs
        // every suite at once) can take many seconds to start a process.
        private const val PROCESS_WAIT_S = 60L
        private const val BUILD_WAIT_S = 600L // GOFLAGS=-a rebuilds the standard library

        private fun text(path: Path): String =
            if (Files.exists(path)) String(Files.readAllBytes(path), Charsets.UTF_8) else ""

        private fun repoRoot(): Path {
            var dir = Path.of(System.getProperty("user.dir")).toAbsolutePath()
            while (!Files.exists(dir.resolve("go.mod"))) {
                dir = dir.parent ?: error("go.mod not found above working directory")
            }
            return dir
        }

        // Builds both commands in one go build, so a GOFLAGS=-a rebuild of
        // the standard library and the C core is paid once.
        private fun build(repo: Path, outDir: Path, vararg pkgs: String) {
            val log = outDir.resolve("build.log")
            val p = ProcessBuilder(listOf("go", "build", "-o", "$outDir/") + pkgs)
                .directory(repo.toFile()).redirectErrorStream(true)
                .redirectOutput(log.toFile())
                .apply { environment()["GOWORK"] = "off" }
                .start()
            try {
                check(p.waitFor(BUILD_WAIT_S, TimeUnit.SECONDS)) { "go build timed out; log: ${text(log)}" }
                check(p.exitValue() == 0) { "go build: ${text(log)}" }
            } finally {
                if (p.isAlive) {
                    p.destroyForcibly()
                    check(p.waitFor(5, TimeUnit.SECONDS)) { "go build did not exit after kill" }
                }
            }
        }

        // Built once per test JVM, and removed when it exits.
        private val binaries: Pair<Path, Path> by lazy {
            val dir = Files.createTempDirectory("pigeon-go-fixture-bin-")
            Runtime.getRuntime().addShutdownHook(Thread { dir.toFile().deleteRecursively() })
            build(repoRoot(), dir, "./cmd/pigeon", "./cmd/pigeon-android-fixture")
            dir.resolve("pigeon") to dir.resolve("pigeon-android-fixture")
        }

        fun freePort(tcp: Boolean): Int = if (tcp) ServerSocket(0).use { it.localPort }
            else DatagramSocket(0).use { it.localPort }

        /** [serveRpc]: the backend also answers "rpc" streams after the chat (🎯T97.12). */
        fun start(serveRpc: Boolean = false): GoFixture {
            val (relayBin, fixtureBin) = binaries
            val tmp = Files.createTempDirectory("pigeon-go-fixture-")
            // The relay binds its own free ports (0) and reports them once
            // it is listening: probing for a free port and handing it over
            // races every other process binding ports meanwhile, and a
            // relay that lost its QUIC port kept running, so the fixture's
            // dial timed out and it exited. It writes its self-signed
            // certificate, which the Go fixture and the Kotlin clients
            // trust explicitly (🎯T72.2).
            val cert = tmp.resolve("relay-cert.pem")
            val relayLog = tmp.resolve("relay.log")
            val relay = ProcessBuilder(relayBin.toString(), "-udp-host", "127.0.0.1", "-port", "0", "-quic-port", "0",
                "-cert-out", cert.toString())
                .redirectErrorStream(true).redirectOutput(relayLog.toFile())
                .apply { environment()["PIGEON_TOKEN"] = "" }.start()
            var fixture: Process? = null
            try {
                val udp = waitForLine(relay, "relay", relayLog, RELAY_READY)
                check(Files.exists(cert)) { "relay listening without its certificate: ${text(relayLog)}" }
                val log = tmp.resolve("fixture.log")
                fixture = ProcessBuilder(listOf(fixtureBin.toString(), "-relay", "https://127.0.0.1:$udp",
                    "-control", "127.0.0.1:0", "-timeout", "150s", "-relay-ca", cert.toString()) +
                    (if (serveRpc) listOf("-serve-rpc") else emptyList()))
                    .redirectErrorStream(true).redirectOutput(log.toFile()).start()
                val controlPort = waitForLine(fixture, "fixture", log, FIXTURE_READY)
                return GoFixture(tmp, relay, fixture, udp, cert.toString(), "http://127.0.0.1:$controlPort")
            } catch (t: Throwable) {
                fixture?.destroyForcibly()
                relay.destroyForcibly()
                throw t
            }
        }

        // The relay logs this once both ports are bound and the
        // certificate is written; the group is its QUIC port.
        private val RELAY_READY = Regex("""msg="pigeon starting" wt-addr=\S+ quic-addr=\S*:(\d+)""")

        // The fixture prints CONTROL=<addr> once its HTTP endpoint is bound.
        private val FIXTURE_READY = Regex("(?m)^CONTROL=127\\.0\\.0\\.1:(\\d+)$")

        // Polls the process's log for its readiness line and returns the
        // port it names.
        private fun waitForLine(process: Process, what: String, log: Path, re: Regex): Int {
            val deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(PROCESS_WAIT_S)
            while (System.nanoTime() < deadline) {
                re.find(text(log))?.let { return it.groupValues[1].toInt() }
                check(process.isAlive) { "$what exited ${process.exitValue()}: ${text(log)}" }
                process.waitFor(50, TimeUnit.MILLISECONDS)
            }
            error("$what not ready after ${PROCESS_WAIT_S}s: ${text(log)}")
        }
    }
}
