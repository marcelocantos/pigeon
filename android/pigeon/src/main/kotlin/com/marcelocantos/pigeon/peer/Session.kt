// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package com.marcelocantos.pigeon.peer

import com.marcelocantos.pigeon.jni.PigeonNative
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.flow
import kotlinx.coroutines.flow.flowOn
import java.util.concurrent.atomic.AtomicLong

/**
 * Idiomatic Kotlin API for the pigeon peer library.
 *
 * This is a thin wrapper over [PigeonNative] (the JNI bindings to
 * `libpigeon-jni`). All wire-format and crypto logic lives in the C
 * library; the Kotlin types provide:
 *
 *   - structured ownership ([AutoCloseable]),
 *   - `suspend` send/recv that hop to [Dispatchers.IO] so callers
 *     don't accidentally block the main dispatcher,
 *   - [Flow] of inbound messages on a stream.
 *
 * The shape mirrors `pigeon.Session` (Go) and `Pigeon.Session`
 * (Swift). Application code on Android / desktop JVM should use
 * these classes directly; the older `com.marcelocantos.pigeon.relay.PigeonConn`
 * remains for backwards-compat with the legacy single-channel wire
 * (deprecated — to be removed once the multi-stream ngtcp2 transport
 * lands and we have a Java-callback transport bridge).
 */

/** Pre-declared datagram channel binding. Mirror the C `pigeon_dgchannel_def`. */
data class DatagramChannelDef(val name: String, val id: Long)

/**
 * Protocol-v1 AEAD channel over the C core's v1 AES-GCM primitive. It
 * is a standalone crypto primitive: no [Session] can be built from it
 * (sessions come only from a completed handshake). Kept for the
 * cross-language v1 vectors until 🎯T73.8 removes it.
 */
class Channel internal constructor(internal val handle: Long) : AutoCloseable {

    companion object {
        const val MODE_STRICT = 0
        const val MODE_DATAGRAMS = 1

        /** Channel with separate send / recv keys. */
        fun directional(sendKey: ByteArray, recvKey: ByteArray, mode: Int = MODE_STRICT): Channel {
            require(sendKey.size == 32 && recvKey.size == 32) { "keys must be 32 bytes" }
            return Channel(PigeonNative.channelInit(sendKey, recvKey, mode))
        }

        /** Symmetric channel (both sides use the same key). */
        fun shared(key: ByteArray, mode: Int = MODE_STRICT): Channel {
            require(key.size == 32) { "key must be 32 bytes" }
            return Channel(PigeonNative.channelInit(key, key, mode))
        }
    }

    private var closed = false

    fun encrypt(plaintext: ByteArray): ByteArray {
        check(!closed) { "channel closed" }
        return PigeonNative.channelEncrypt(handle, plaintext)
    }

    fun decrypt(ciphertext: ByteArray): ByteArray {
        check(!closed) { "channel closed" }
        return PigeonNative.channelDecrypt(handle, ciphertext)
    }

    override fun close() {
        if (closed) return
        closed = true
        PigeonNative.channelFree(handle)
    }
}

/**
 * A peer-to-peer association: backend ↔ one paired client (or vice
 * versa from the client side). Wraps a v2 `pigeon_session*`, which
 * exists only after a completed handshake — no constructor takes key
 * material (🎯T73 decision 7).
 *
 * Two transport flavours are supported in tests:
 *
 *   - The in-process C loopback ([Session.loopbackPair]).
 *   - A JVM-callback transport pair ([Session.handshakePair]): each
 *     vtable slot thunks through JNI back into a Kotlin object that
 *     implements [JniQuicTransport] (Kwik on desktop JVM).
 *
 * Both run a real in-memory Noise handshake. The JNI-callback transport
 * object's [JniQuicTransport.close] is *not* called automatically — the
 * application owns the transport's lifetime.
 */
class Session internal constructor(
    private val handleRef: AtomicLong,
    private val useGenericAccept: Boolean = false,
) : AutoCloseable {

    val handle: Long get() = handleRef.get()

    /**
     * Open a new outbound stream with the given name. The name travels
     * only inside the stream's first sealed record.
     */
    suspend fun openStream(name: String): Stream = withIO {
        require(name.length <= 63) { "stream name too long" }
        Stream(PigeonNative.sessionOpenStream(handle, name), name)
    }

    /**
     * Synchronous variant of [openStream] — no dispatcher hop. Useful
     * inside tests and from non-suspend contexts.
     */
    fun openStreamBlocking(name: String): Stream {
        require(name.length <= 63) { "stream name too long" }
        return Stream(PigeonNative.sessionOpenStream(handle, name), name)
    }

    /**
     * Accept the next inbound stream (its name is read from its sealed
     * open record). Returns null if no stream is currently pending
     * (the loopback transport never blocks).
     */
    suspend fun acceptStream(): Stream? = withIO { acceptStreamBlocking() }

    /** Synchronous variant of [acceptStream]. */
    fun acceptStreamBlocking(): Stream? {
        val nameOut = arrayOfNulls<String>(1)
        val h = if (useGenericAccept) {
            PigeonNative.sessionAcceptStreamGeneric(handle, nameOut)
        } else {
            PigeonNative.sessionAcceptStream(handle, nameOut)
        }
        if (h == 0L) return null
        return Stream(h, nameOut[0] ?: "")
    }

    /**
     * Look up a pre-declared datagram channel by name. Throws if the
     * name wasn't in the session's datagram-channel list.
     */
    fun getDatagram(name: String): Datagram {
        return Datagram(PigeonNative.sessionGetDatagram(handle, name), name)
    }

    override fun close() {
        val h = handleRef.getAndSet(0L)
        if (h != 0L) PigeonNative.sessionFree(h)
    }

    companion object {
        private fun dgNames(chans: List<DatagramChannelDef>): Array<String>? =
            if (chans.isEmpty()) null else chans.map { it.name }.toTypedArray()

        private fun dgIds(chans: List<DatagramChannelDef>): LongArray? =
            if (chans.isEmpty()) null else LongArray(chans.size) { chans[it].id }

        /**
         * TEST ONLY. Run a full in-memory Noise session handshake (fresh
         * static keys and psk) over two connected JVM-callback
         * transports and return the (initiator, responder) sessions.
         * The initiator opens the primary stream; the responder accepts
         * it. Each session keeps a global ref to its transport until
         * [close]; the transports' own lifetimes stay with the caller.
         */
        fun handshakePair(
            initiator: JniQuicTransport,
            responder: JniQuicTransport,
            datagramChannels: List<DatagramChannelDef> = emptyList(),
        ): Pair<Session, Session> {
            val handles = PigeonNative.jniTransportSessionPair(
                initiator, responder,
                dgNames(datagramChannels), dgIds(datagramChannels),
            )
            return Session(AtomicLong(handles[0]), useGenericAccept = true) to
                Session(AtomicLong(handles[1]), useGenericAccept = true)
        }

        /**
         * TEST ONLY. Create two sessions over an in-process loopback by
         * running a full in-memory Noise session handshake. Returns the
         * (initiator, responder) pair; both get the same datagram
         * declarations.
         */
        fun loopbackPair(
            datagramChannels: List<DatagramChannelDef> = emptyList(),
        ): Pair<Session, Session> {
            val handles = PigeonNative.newLoopbackPair(
                dgNames(datagramChannels), dgIds(datagramChannels),
            )
            return Session(AtomicLong(handles[0])) to Session(AtomicLong(handles[1]))
        }
    }
}

/**
 * A bidirectional, named stream of sealed records. Read with [recv] /
 * [incoming]; write with [send].
 *
 * Streams are not goroutine-safe in C; do not call [send] from two
 * coroutines concurrently. The Kotlin wrapper does not lock on
 * principle (the underlying ngtcp2 transport will impose its own
 * thread-safety model and we want the wrapper to be a thin shell).
 */
class Stream internal constructor(
    private val handleRef: AtomicLong,
    val name: String,
) : AutoCloseable {

    internal constructor(handle: Long, name: String) : this(AtomicLong(handle), name)

    val handle: Long get() = handleRef.get()

    suspend fun send(msg: ByteArray) = withIO {
        PigeonNative.streamSend(handle, msg)
    }

    fun sendBlocking(msg: ByteArray) {
        PigeonNative.streamSend(handle, msg)
    }

    suspend fun recv(): ByteArray = withIO {
        PigeonNative.streamRecv(handle)
    }

    fun recvBlocking(): ByteArray = PigeonNative.streamRecv(handle)

    /**
     * Cold flow of inbound messages. Each collection issues blocking
     * [PigeonNative.streamRecv] calls on [Dispatchers.IO]. The flow
     * terminates when the underlying recv returns an error (e.g. the
     * peer closed the stream) — that propagates as a `RuntimeException`
     * thrown from the C layer.
     */
    val incoming: Flow<ByteArray>
        get() = flow {
            while (true) {
                emit(PigeonNative.streamRecv(handle))
            }
        }.flowOn(Dispatchers.IO)

    override fun close() {
        val h = handleRef.getAndSet(0L)
        if (h != 0L) {
            PigeonNative.streamClose(h)
            PigeonNative.streamFree(h)
        }
    }
}

/**
 * A pre-declared datagram channel multiplexed onto the connection's
 * single datagram pipe (QUIC has no per-stream datagrams; the channel ID
 * and fragment header are inside the ciphertext).
 */
class Datagram internal constructor(
    private val handleRef: AtomicLong,
    val name: String,
) : AutoCloseable {

    internal constructor(handle: Long, name: String) : this(AtomicLong(handle), name)

    val handle: Long get() = handleRef.get()

    suspend fun send(payload: ByteArray) = withIO {
        PigeonNative.datagramSend(handle, payload)
    }

    fun sendBlocking(payload: ByteArray) {
        PigeonNative.datagramSend(handle, payload)
    }

    /**
     * Receive the next datagram on this channel. The C layer returns
     * an empty array if the channel-id of the next datagram doesn't
     * match this binding; in production code the caller demuxes from
     * a single recv-pump rather than calling this per-channel.
     */
    suspend fun recv(): ByteArray = withIO {
        PigeonNative.datagramRecv(handle)
    }

    fun recvBlocking(): ByteArray = PigeonNative.datagramRecv(handle)

    override fun close() {
        val h = handleRef.getAndSet(0L)
        if (h != 0L) PigeonNative.datagramFree(h)
    }
}

// --- Internals ---

private suspend inline fun <T> withIO(crossinline block: () -> T): T =
    kotlinx.coroutines.withContext(Dispatchers.IO) { block() }
