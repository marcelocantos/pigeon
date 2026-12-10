// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package com.marcelocantos.pigeon.peer

import com.marcelocantos.pigeon.PigeonException
import com.marcelocantos.pigeon.crypto.strictUtf8
import com.marcelocantos.pigeon.jni.PigeonNative
import java.nio.charset.CharacterCodingException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.flow
import kotlinx.coroutines.flow.flowOn

/** Pre-declared datagram channel binding. Mirrors the C `pigeon_dgchannel_def`. */
data class DatagramChannelDef(val name: String, val id: Long)

/**
 * One end-to-end session with a paired peer: a v2 `pigeon_session` built
 * only by a completed Noise handshake ([connectPaired], or the test
 * pairs below). The record layer (per-stream keys, close records, the
 * datagram replay window) runs in the C core; this class owns handles.
 *
 * Threading: any thread may open streams and send; each stream's
 * receive side and each datagram channel's receive side take one caller
 * at a time, concurrently with senders.
 *
 * Lifetime (audit M8): [close] closes every stream and datagram channel
 * first, then the session. No native memory is freed while a call is
 * inside it: a call parked in the transport is woken (a stream reset,
 * or, for a session from [connectPaired], a shutdown of its connection)
 * and the memory goes once the last call has returned.
 */
class Session internal constructor(
    private val handle: Long,
    private val connection: NativeConnection?,
) : AutoCloseable {

    internal val ref = NativeRef("session", connection?.ref) { PigeonNative.sessionFree(handle) }
    private val lock = Any()
    private var closing = false
    private val children = LinkedHashSet<AutoCloseable>()

    /** InstanceID of the peer's authenticated static key. */
    val peerInstanceID: String get() = ref.use { PigeonNative.sessionPeerInstanceId(handle) }

    /**
     * Reads the primary stream from the start of the session, as the Go
     * and TypeScript SDKs do (docs/protocol-v2.md section 11.4): a record
     * it may not carry (anything but the peer's close) aborts the session
     * when it arrives, not when the application next closes it. The peer's
     * close record is answered with this side's, so a peer that waits for
     * it can close knowing nothing it sent was lost. A session that ended
     * any other way fails its later calls itself; nothing is reported
     * here. Started for a session that owns a connection; the in-process
     * test pairs have no transport that blocks.
     */
    internal fun startWatcher() {
        val t = Thread({ watchPrimary() }, "pigeon-session-watch")
        t.isDaemon = true
        t.start()
    }

    private fun watchPrimary() {
        try {
            ref.use {
                PigeonNative.sessionAwaitClose(handle)
                try { PigeonNative.sessionClose(handle) } catch (_: RuntimeException) {}
            }
        } catch (_: PigeonException) {
            // Lost or aborted: the core has ended the session and every later call says so.
        } catch (_: IllegalStateException) {
            // The session was closed before the watcher started.
        }
    }

    /**
     * Open a new outbound stream. The name (1..64 UTF-8 bytes) travels
     * only inside the stream's first sealed record.
     */
    suspend fun openStream(name: String): Stream = withIO { openStreamBlocking(name) }

    /** Blocking variant of [openStream]. */
    fun openStreamBlocking(name: String): Stream {
        val size = name.toByteArray(Charsets.UTF_8).size
        require(size in 1..MAX_STREAM_NAME_BYTES) { "stream name must be 1..$MAX_STREAM_NAME_BYTES UTF-8 bytes" }
        return ref.use {
            val h = PigeonNative.sessionOpenStream(handle, name)
            adopt({ Stream(h, name, this) }, { discardStream(h) })
        }
    }

    /**
     * Accept the next inbound stream (its name is read from its sealed
     * open record). Returns null if the transport has no stream to
     * accept (the test loopback never blocks).
     */
    suspend fun acceptStream(): Stream? = withIO { acceptStreamBlocking() }

    /** Blocking variant of [acceptStream]. */
    fun acceptStreamBlocking(): Stream? = ref.use {
        val nameOut = arrayOfNulls<ByteArray>(1)
        val h = PigeonNative.sessionAcceptStream(handle, nameOut)
        if (h == 0L) return@use null
        val name = try { strictUtf8(nameOut[0] ?: ByteArray(0)) } catch (e: CharacterCodingException) {
            discardStream(h)
            throw PigeonException("peer stream name is not UTF-8", PigeonException.PROTOCOL)
        }
        adopt({ Stream(h, name, this) }, { discardStream(h) })
    }

    /** A pre-declared datagram channel. Throws if [name] was not declared. */
    fun getDatagram(name: String): Datagram = ref.use {
        val h = PigeonNative.sessionGetDatagram(handle, name)
        adopt({ Datagram(h, name, this) }, { PigeonNative.datagramFree(h) })
    }

    // Register a child created inside ref.use. If the session closed
    // meanwhile, release the child at once instead.
    private fun <T : AutoCloseable> adopt(make: () -> T, discard: () -> Unit): T {
        val child = try { make() } catch (t: Throwable) { discard(); throw t }
        val added = synchronized(lock) { if (closing) false else children.add(child) }
        if (!added) {
            child.close()
            throw IllegalStateException("session closed")
        }
        return child
    }

    private fun discardStream(h: Long) {
        PigeonNative.streamReset(h)
        PigeonNative.streamFree(h)
    }

    internal fun forget(child: AutoCloseable) {
        synchronized(lock) { children.remove(child) }
    }

    /**
     * Close the session: its streams and datagram channels first (see
     * [Stream.close]), then a close record on the primary stream, then
     * (for a session from [connectPaired]) the connection. Idempotent.
     */
    override fun close() {
        val snapshot = synchronized(lock) {
            if (closing) return
            closing = true
            children.toList().also { children.clear() }
        }
        var failure: Throwable? = null
        for (child in snapshot) {
            try { child.close() } catch (t: Throwable) {
                if (failure == null) failure = t else failure.addSuppressed(t)
            }
        }
        ref.close { busy ->
            // Best effort: the peer may already be gone.
            try { PigeonNative.sessionClose(handle) } catch (_: RuntimeException) {}
            // A call still inside the session or a child (a parked
            // datagram recv or accept, a reset stream's recv on its way
            // out): shut the transport down so it returns.
            if (busy) connection?.shutdown()
        }
        connection?.close()
        failure?.let { throw it }
    }

    companion object {
        /** Largest stream name, in UTF-8 bytes (PIGEON_MAX_STREAM_NAME_LEN). */
        const val MAX_STREAM_NAME_BYTES = 64

        private fun dgNames(chans: List<DatagramChannelDef>): Array<String>? =
            if (chans.isEmpty()) null else chans.map { it.name }.toTypedArray()

        private fun dgIds(chans: List<DatagramChannelDef>): LongArray? =
            if (chans.isEmpty()) null else LongArray(chans.size) { chans[it].id }

        internal fun datagramNames(chans: List<DatagramChannelDef>) = dgNames(chans)
        internal fun datagramIds(chans: List<DatagramChannelDef>) = dgIds(chans)

        /**
         * TEST ONLY. Run a full in-memory Noise session handshake (fresh
         * static keys and psk) over two connected JVM-callback
         * transports and return the (initiator, responder) sessions. The
         * transports' own lifetimes stay with the caller: close them
         * after the sessions.
         */
        fun handshakePair(
            initiator: JniQuicTransport,
            responder: JniQuicTransport,
            datagramChannels: List<DatagramChannelDef> = emptyList(),
        ): Pair<Session, Session> {
            val handles = PigeonNative.jniTransportSessionPair(
                initiator, responder, dgNames(datagramChannels), dgIds(datagramChannels),
            )
            return Session(handles[0], null) to Session(handles[1], null)
        }

        /**
         * TEST ONLY. Two sessions over the in-process C loopback (which
         * never blocks and is not thread-safe), built by a full
         * in-memory Noise session handshake.
         */
        fun loopbackPair(
            datagramChannels: List<DatagramChannelDef> = emptyList(),
        ): Pair<Session, Session> {
            val handles = PigeonNative.newLoopbackPair(dgNames(datagramChannels), dgIds(datagramChannels))
            return Session(handles[0], null) to Session(handles[1], null)
        }
    }
}

/**
 * A bidirectional, named stream of sealed records. Read with [recv] /
 * [incoming]; write with [send]. One receiver at a time; senders may
 * run concurrently with it.
 */
class Stream internal constructor(
    private val handle: Long,
    val name: String,
    private val session: Session,
) : AutoCloseable {

    private val ref = NativeRef("stream", session.ref) { PigeonNative.streamFree(handle) }

    suspend fun send(msg: ByteArray) = withIO { sendBlocking(msg) }

    fun sendBlocking(msg: ByteArray) = ref.use { PigeonNative.streamSend(handle, msg) }

    /**
     * The next message. Throws [PigeonException] with code
     * [PigeonException.EOF] after the peer's verified close record,
     * [PigeonException.TRUNCATED] if the stream ended without one, and
     * [PigeonException.RESET] if it was reset (also by a local [close]
     * from another thread).
     */
    suspend fun recv(): ByteArray = withIO { recvBlocking() }

    fun recvBlocking(): ByteArray = ref.use { PigeonNative.streamRecv(handle) }

    /**
     * Cold flow of inbound messages; completes after the peer's close
     * record and fails on any other end.
     */
    val incoming: Flow<ByteArray>
        get() = flow {
            while (true) {
                val msg = try { recvBlocking() } catch (e: PigeonException) {
                    if (e.code == PigeonException.EOF) break else throw e
                }
                emit(msg)
            }
        }.flowOn(Dispatchers.IO)

    /** End this side's direction (a close record, then FIN); [recv] still works. */
    fun closeWrite() = ref.use {
        try {
            PigeonNative.streamClose(handle)
        } catch (e: PigeonException) {
            // A close record the peer's stop (STOP_SENDING) kept from being sent is
            // not a failure: the direction is over either way.
            if (e.code != PigeonException.ERR) throw e
        }
    }

    /**
     * Close the stream. With no call in flight it ends gracefully (a
     * close record, then FIN). With a call in flight on another thread
     * it resets the stream, which makes that call return
     * ([PigeonException.RESET]); the native stream is freed once it has.
     * Idempotent.
     */
    override fun close() {
        try {
            ref.close { busy ->
                if (busy) {
                    PigeonNative.streamReset(handle)
                } else {
                    try { PigeonNative.streamClose(handle) } catch (_: RuntimeException) {}
                }
            }
        } finally {
            session.forget(this)
        }
    }
}

/**
 * A pre-declared datagram channel multiplexed onto the connection's
 * single datagram pipe (the channel ID and fragment header are inside
 * the ciphertext).
 */
class Datagram internal constructor(
    private val handle: Long,
    val name: String,
    private val session: Session,
) : AutoCloseable {

    private val ref = NativeRef("datagram", session.ref) { PigeonNative.datagramFree(handle) }

    suspend fun send(payload: ByteArray) = withIO { sendBlocking(payload) }

    fun sendBlocking(payload: ByteArray) = ref.use { PigeonNative.datagramSend(handle, payload) }

    /**
     * Receive the next datagram part on this channel. A valid datagram of
     * another declared channel is held for that channel's receive, not
     * consumed.
     */
    suspend fun recv(): ByteArray = withIO { recvBlocking() }

    fun recvBlocking(): ByteArray = ref.use { PigeonNative.datagramRecv(handle) }

    /**
     * Close the channel. A receive parked in the transport keeps the
     * native binding alive until it returns; closing the [Session] wakes
     * it. Idempotent.
     */
    override fun close() {
        try { ref.close() } finally { session.forget(this) }
    }
}

// --- Internals ---

private suspend inline fun <T> withIO(crossinline block: () -> T): T =
    kotlinx.coroutines.withContext(Dispatchers.IO) { block() }
