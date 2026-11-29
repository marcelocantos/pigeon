// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package com.marcelocantos.pigeon.testing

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
                "$path: HTTP $status${expectedStatus?.let { ", expected $it" } ?: ""}"
            }
            return c.inputStream.bufferedReader().use { it.readText() }
        } finally { c.disconnect() }
    }

    /** The fixture reported DEVICE_ORACLE_PASS and exited 0. */
    fun awaitPass() {
        check(fixture.waitFor(10, TimeUnit.SECONDS) && fixture.exitValue() == 0) {
            "fixture did not pass: ${fixtureLog()}"
        }
        check(fixtureLog().contains("DEVICE_ORACLE_PASS")) { "no PASS line: ${fixtureLog()}" }
    }

    override fun close() {
        fixture.destroyForcibly()
        relay.destroyForcibly()
        check(fixture.waitFor(5, TimeUnit.SECONDS)) { "fixture survived forced stop" }
        check(relay.waitFor(5, TimeUnit.SECONDS)) { "relay survived forced stop" }
    }

    companion object {
        private fun text(path: Path): String =
            if (Files.exists(path)) String(Files.readAllBytes(path), Charsets.UTF_8) else ""

        private fun repoRoot(): Path {
            var dir = Path.of(System.getProperty("user.dir")).toAbsolutePath()
            while (!Files.exists(dir.resolve("go.mod"))) {
                dir = dir.parent ?: error("go.mod not found above working directory")
            }
            return dir
        }

        private fun build(repo: Path, out: Path, pkg: String) {
            val log = out.resolveSibling("${out.fileName}.build.log")
            val p = ProcessBuilder("go", "build", "-o", out.toString(), pkg)
                .directory(repo.toFile()).redirectErrorStream(true)
                .redirectOutput(log.toFile())
                .apply { environment()["GOWORK"] = "off" }
                .start()
            try {
                check(p.waitFor(180, TimeUnit.SECONDS)) { "go build $pkg timed out; log: $log" }
                check(p.exitValue() == 0) { "go build $pkg: ${text(log)}" }
            } finally {
                if (p.isAlive) {
                    p.destroyForcibly()
                    check(p.waitFor(5, TimeUnit.SECONDS)) { "go build $pkg did not exit after kill" }
                }
            }
        }

        // Built once per test JVM.
        private val binaries: Pair<Path, Path> by lazy {
            val repo = repoRoot()
            val dir = Files.createTempDirectory("pigeon-go-fixture-bin-")
            val relay = dir.resolve("relay")
            val fixture = dir.resolve("fixture")
            build(repo, relay, "./cmd/pigeon")
            build(repo, fixture, "./cmd/pigeon-android-fixture")
            relay to fixture
        }

        fun freePort(tcp: Boolean): Int = if (tcp) ServerSocket(0).use { it.localPort }
            else DatagramSocket(0).use { it.localPort }

        fun start(): GoFixture {
            val (relayBin, fixtureBin) = binaries
            val tmp = Files.createTempDirectory("pigeon-go-fixture-")
            val udp = freePort(false)
            val tcp = freePort(true)
            // The relay writes its self-signed certificate, which the Go
            // fixture and the Kotlin clients trust explicitly (🎯T72.2).
            val cert = tmp.resolve("relay-cert.pem")
            val relay = ProcessBuilder(relayBin.toString(), "-port", tcp.toString(), "-quic-port", udp.toString(),
                "-cert-out", cert.toString())
                .redirectErrorStream(true).redirectOutput(tmp.resolve("relay.log").toFile())
                .apply { environment()["PIGEON_TOKEN"] = "" }.start()
            var fixture: Process? = null
            try {
                waitForFile(relay, cert, tmp.resolve("relay.log"))
                val log = tmp.resolve("fixture.log")
                fixture = ProcessBuilder(fixtureBin.toString(), "-relay", "https://127.0.0.1:$udp",
                    "-control", "127.0.0.1:0", "-timeout", "150s", "-relay-ca", cert.toString())
                    .redirectErrorStream(true).redirectOutput(log.toFile()).start()
                val controlPort = waitForControl(fixture, log)
                return GoFixture(tmp, relay, fixture, udp, cert.toString(), "http://127.0.0.1:$controlPort")
            } catch (t: Throwable) {
                fixture?.destroyForcibly()
                relay.destroyForcibly()
                throw t
            }
        }

        private fun waitForFile(process: Process, path: Path, log: Path) {
            val deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(16)
            while (!Files.exists(path)) {
                check(process.isAlive) { "relay exited: ${text(log)}" }
                check(System.nanoTime() < deadline) { "relay wrote no certificate: ${text(log)}" }
                process.waitFor(50, TimeUnit.MILLISECONDS)
            }
        }

        // The fixture prints CONTROL=<addr> once its HTTP endpoint is bound;
        // poll its log for that line.
        private fun waitForControl(process: Process, log: Path): Int {
            val deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(16)
            val re = Regex("(?m)^CONTROL=127\\.0\\.0\\.1:(\\d+)$")
            while (System.nanoTime() < deadline) {
                check(process.isAlive) { "fixture exited: ${text(log)}" }
                re.find(text(log))?.let { return it.groupValues[1].toInt() }
                process.waitFor(100, TimeUnit.MILLISECONDS)
            }
            error("fixture control port unavailable: ${text(log)}")
        }
    }
}
