// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package com.marcelocantos.pigeon.peer

import com.marcelocantos.pigeon.jni.PigeonNative
import java.util.concurrent.Executors
import java.util.concurrent.ScheduledExecutorService
import java.util.concurrent.TimeUnit

/**
 * One native ngtcp2 CONNECT connection to the relay. A pairing ceremony
 * or a [Session] borrows it; [ref] frees it after them.
 */
internal class NativeConnection private constructor(private val handle: Long) {

    val ref = NativeRef("connection", null) { PigeonNative.connectionClose(handle) }

    /** The raw handle, for JNI calls made inside [ref].use. */
    val raw: Long get() = handle

    /**
     * Close the QUIC connection without freeing it: every call parked on
     * it returns with an error. No-op once [close] has run.
     */
    fun shutdown() {
        try { ref.use { PigeonNative.connectionShutdown(handle) } } catch (_: IllegalStateException) {}
    }

    /** Drop the owner's reference; the memory goes after every borrower. */
    fun close() {
        ref.close()
    }

    /**
     * Run a blocking handshake step and fail it if it has not returned
     * within [ms]: the C core has no clock, so the deadline shuts the
     * connection down, which makes the parked read return.
     */
    fun <T> withDeadline(ms: Long, block: () -> T): T {
        val lock = Any()
        var done = false
        val timer = deadlines.schedule({
            synchronized(lock) { if (!done) shutdown() }
        }, ms, TimeUnit.MILLISECONDS)
        try {
            return block()
        } finally {
            synchronized(lock) { done = true }
            timer.cancel(false)
        }
    }

    companion object {
        private const val ROLE_CONNECT = 0

        private val deadlines: ScheduledExecutorService =
            Executors.newSingleThreadScheduledExecutor { r ->
                Thread(r, "pigeon-handshake-deadline").apply { isDaemon = true }
            }

        /** Dial `connect:<instanceID>`; returns once the relay has sent its admission challenge (docs/protocol-v2.md section 5.5), which the handshake then carries in message 1. */
        fun connect(endpoint: RelayEndpoint, instanceID: String, tls: RelayTLS): NativeConnection {
            val h = PigeonNative.connectionOpen(endpoint.host, endpoint.port, instanceID, ROLE_CONNECT,
                null, tls.insecureSkipVerify, tls.caCertFile, tls.caCertPem, tls.timeoutMs, null, null)
            check(h != 0L) { "native relay connection failed" }
            return NativeConnection(h)
        }
    }
}
