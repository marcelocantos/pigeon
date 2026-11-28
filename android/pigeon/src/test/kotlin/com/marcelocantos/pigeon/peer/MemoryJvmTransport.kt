// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package com.marcelocantos.pigeon.peer

import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.LinkedBlockingDeque
import java.util.concurrent.atomic.AtomicLong

/**
 * Thread-safe in-memory [JniQuicTransport] for JVM tests. Pair two with
 * [pair]: each endpoint's outbound wire is the other's inbound wire.
 * Stream handles are shared by both ends (the opener publishes its
 * handle into the peer's accept queue). [recvOnStream] blocks until a
 * message arrives or the stream is reset, so tests can park a native
 * recv inside the transport.
 */
internal class MemoryJvmTransport private constructor(
    private val inbound: Wire,
    private val outbound: Wire,
) : JniQuicTransport {

    class Wire {
        val streamMsgs = ConcurrentHashMap<Long, LinkedBlockingDeque<ByteArray>>()
        val acceptQueue = LinkedBlockingDeque<Long>()
        val datagrams = LinkedBlockingDeque<ByteArray>()
        val reset = ConcurrentHashMap.newKeySet<Long>()
        fun queue(h: Long): LinkedBlockingDeque<ByteArray> = streamMsgs.computeIfAbsent(h) { LinkedBlockingDeque() }
    }

    /** Called on the receiving thread just before [recvOnStream] blocks. */
    @Volatile var onRecvBlocking: ((Long) -> Unit)? = null

    override fun openStream(): Long {
        val h = nextHandle.incrementAndGet()
        outbound.acceptQueue.put(h)
        return h
    }

    // Non-blocking: 0 means "no stream pending right now".
    override fun acceptStream(): Long = inbound.acceptQueue.pollFirst() ?: 0L

    override fun sendOnStream(handle: Long, data: ByteArray) {
        check(handle !in outbound.reset && handle !in inbound.reset) { "stream $handle reset" }
        outbound.queue(handle).put(data.copyOf())
    }

    override fun recvOnStream(handle: Long): ByteArray {
        check(handle !in inbound.reset) { "stream $handle reset" }
        onRecvBlocking?.invoke(handle)
        val msg = inbound.queue(handle).takeFirst()
        check(msg !== RESET) { "stream $handle reset" }
        return msg
    }

    override fun closeStream(handle: Long) {
        // A write-side FIN: nothing to model beyond leaving the queues be.
    }

    override fun resetStream(handle: Long) {
        // Local reader first, then the peer's.
        inbound.reset.add(handle)
        inbound.queue(handle).put(RESET)
        outbound.reset.add(handle)
        outbound.queue(handle).put(RESET)
    }

    override fun sendDatagram(data: ByteArray) {
        outbound.datagrams.put(data.copyOf())
    }

    override fun recvDatagram(): ByteArray = inbound.datagrams.takeFirst()

    override fun close() {
        outbound.streamMsgs.clear()
        inbound.streamMsgs.clear()
        outbound.acceptQueue.clear()
        inbound.acceptQueue.clear()
    }

    companion object {
        private val nextHandle = AtomicLong(0)
        private val RESET = ByteArray(0)

        fun pair(): Pair<MemoryJvmTransport, MemoryJvmTransport> {
            val a = Wire()
            val b = Wire()
            return MemoryJvmTransport(a, b) to MemoryJvmTransport(b, a)
        }
    }
}
