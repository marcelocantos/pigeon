// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package com.marcelocantos.pigeon.jni

/**
 * Low-level JNI bindings to the pigeon C core (c/jni/pigeon_jni.c).
 *
 * Every handshake and every AEAD operation runs in C; Kotlin only moves
 * handles and bytes. Native memory is referenced by opaque `Long`
 * handles. The public Kotlin types (`peer.Session`, `Stream`,
 * `Datagram`, `peer.pair`, `peer.connectPaired`) refcount every handle
 * (`peer.NativeRef`) so that a `*Free` here runs only once no call is in
 * flight on the handle and its children are freed. Call these directly
 * only from tests.
 *
 * Failures from the core throw `com.marcelocantos.pigeon.PigeonException`
 * carrying the `PIGEON_ERR_*` code; bad arguments throw
 * `IllegalArgumentException`.
 *
 * Bytes that come from a peer or a token (stream names, relay URLs)
 * cross as `ByteArray`, never as JNI strings; Kotlin decodes them as
 * strict UTF-8.
 *
 * The shared library `libpigeon-jni` is loaded from the class
 * initialiser: the test JVM finds it on `java.library.path` (set by the
 * Gradle build); on Android `System.loadLibrary` resolves it from the
 * APK.
 */
object PigeonNative {

    init {
        try {
            System.loadLibrary("pigeon-jni")
        } catch (e: UnsatisfiedLinkError) {
            throw UnsatisfiedLinkError(
                "Failed to load libpigeon-jni: ${e.message}. " +
                "java.library.path=${System.getProperty("java.library.path")}",
            )
        }
    }

    /** No-op accessor that triggers static initialisation. */
    fun ensureLoaded() = Unit

    // --- Identity keys ---

    /** Generate an X25519 key pair. Returns 64 bytes: 32-byte private || 32-byte public. */
    @JvmStatic external fun keypair(): ByteArray

    /** The X25519 public key of a 32-byte private key. */
    @JvmStatic external fun publicKey(privateKey: ByteArray): ByteArray

    /** InstanceID(publicKey): base64url-nopad(SHA-256(publicKey)[:16]). */
    @JvmStatic external fun instanceId(publicKey: ByteArray): String

    // --- Wire helpers ---

    /** Encode an unsigned varint in Go's binary.PutUvarint format. */
    @JvmStatic external fun uvarintEncode(v: Long): ByteArray

    // --- Sessions built by a test handshake ---

    /**
     * TEST ONLY. Two sessions over the in-process C loopback, built by a
     * real in-memory Noise session handshake (fresh static keys and
     * psk). Returns `[initiator, responder]`. The loopback never blocks
     * and is not thread-safe.
     */
    @JvmStatic external fun newLoopbackPair(
        dgChannelNames: Array<String>?,
        dgChannelIds: LongArray?,
    ): LongArray

    /**
     * TEST ONLY. Run the in-memory Noise session handshake over two
     * connected JVM-callback transports (`peer.JniQuicTransport`) and
     * return `[initiatorSession, responderSession]`. Each session keeps
     * a global ref to its transport until [sessionFree].
     */
    @JvmStatic external fun jniTransportSessionPair(
        initiator: Any,
        responder: Any,
        dgChannelNames: Array<String>?,
        dgChannelIds: LongArray?,
    ): LongArray

    // --- Session ---

    /** Graceful close: a close record on the primary stream, then FIN. Does not free. */
    @JvmStatic external fun sessionClose(sessionHandle: Long)

    /**
     * Read the primary stream until the peer's verified close record
     * (returns) or an end: throws [com.marcelocantos.pigeon.PigeonException]
     * with SESSION_LOST when the connection ended without one, and with
     * the abort's code when a record the primary stream may not carry
     * aborted the session. Blocks; one at a time per session.
     */
    @JvmStatic external fun sessionAwaitClose(sessionHandle: Long)

    @JvmStatic external fun sessionFree(sessionHandle: Long)

    /** InstanceID of the peer's authenticated static key. */
    @JvmStatic external fun sessionPeerInstanceId(sessionHandle: Long): String

    /** Open a fresh outbound stream. Returns a pigeon_stream*. */
    @JvmStatic external fun sessionOpenStream(sessionHandle: Long, name: String): Long

    /**
     * Accept the next peer-opened stream; `nameOut[0]` receives its name
     * as UTF-8 bytes. Returns 0 if the transport has no stream to accept.
     */
    @JvmStatic external fun sessionAcceptStream(sessionHandle: Long, nameOut: Array<ByteArray?>): Long

    // --- Stream ---

    @JvmStatic external fun streamFree(handle: Long)

    @JvmStatic external fun streamSend(handle: Long, msg: ByteArray)

    @JvmStatic external fun streamRecv(handle: Long): ByteArray

    /** Graceful: a close record, then FIN. */
    @JvmStatic external fun streamClose(handle: Long)

    /** Abort (RESET_STREAM); wakes a receiver parked on this stream. Does not free. */
    @JvmStatic external fun streamReset(handle: Long)

    // --- Datagram ---

    @JvmStatic external fun sessionGetDatagram(sessionHandle: Long, name: String): Long

    @JvmStatic external fun datagramFree(handle: Long)

    @JvmStatic external fun datagramSend(handle: Long, payload: ByteArray)

    @JvmStatic external fun datagramRecv(handle: Long): ByteArray

    // --- Native ngtcp2 connection ---
    //
    // CONNECT has no token slot: a nonempty CONNECT token throws
    // IllegalArgumentException rather than being silently ignored.
    // The relay's certificate is verified unless insecureSkipVerify
    // (🎯T72.2): against caCertFile / caCertPem when either is given,
    // else the platform's roots. Ownership proof (🎯T73.10):
    // REGISTER with a non-empty instanceId and LISTEN on a key-derived ID
    // pass identityPrivateKey; LISTEN on a relay-assigned ID passes the
    // listenCapability from its register ack; CONNECT passes null for both.
    @JvmStatic external fun connectionOpen(
        host: String, port: String, instanceId: String, role: Int,
        token: String?, insecureSkipVerify: Boolean, caCertFile: String?, caCertPem: String?,
        timeoutMs: Int,
        identityPrivateKey: ByteArray?, listenCapability: ByteArray?,
    ): Long

    /**
     * Close the QUIC connection but keep its memory: every call parked on
     * it wakes and fails, and later calls fail at once. Idempotent.
     */
    @JvmStatic external fun connectionShutdown(connection: Long)

    /** Throws IllegalStateException if a session or ceremony still borrows the connection. */
    @JvmStatic external fun connectionClose(connection: Long)

    // --- Protocol v2 pairing (initiator) ---

    /** Decode the base64url-nopad token text (ASCII bytes). Free with [tokenFree]. */
    @JvmStatic external fun tokenDecode(text: ByteArray): Long

    @JvmStatic external fun tokenFree(token: Long)

    /** Expiry, seconds since the Unix epoch. */
    @JvmStatic external fun tokenExpiry(token: Long): Long

    /** `[relay instance ID, relay URL]` as bytes. */
    @JvmStatic external fun tokenRoute(token: Long): Array<ByteArray>

    /**
     * Bind an initiator ceremony to a CONNECT connection's primary stream.
     * The token must outlive the ceremony.
     */
    @JvmStatic external fun pairingInitiatorNew(connection: Long, token: Long, identityPrivateKey: ByteArray): Long

    /** Messages 1 and 2 and the confirm record; the code exists afterwards. */
    @JvmStatic external fun pairingHandshake(ceremony: Long)

    @JvmStatic external fun pairingCode(ceremony: Long): String

    /**
     * Verdicts and close. Returns the "PGR" v2 record bytes; throws
     * PigeonException(REJECTED) when either side rejected.
     */
    @JvmStatic external fun pairingFinish(ceremony: Long, accept: Boolean): ByteArray

    @JvmStatic external fun pairingFree(ceremony: Long)

    // --- Stored record and session handshake ---

    /**
     * Decode a "PGR" v2 record (checked by the core) and return
     * `[role, local static public, peer static public, peer instance ID,
     * relay URL]` as bytes.
     */
    @JvmStatic external fun recordInspect(record: ByteArray): Array<ByteArray>

    /**
     * Run the v2 session handshake as the initiator on a CONNECT
     * connection to the record's peer. Returns a session handle.
     */
    @JvmStatic external fun sessionConnect(
        connection: Long, identityPrivateKey: ByteArray, record: ByteArray,
        route: ByteArray?, dgNames: Array<String>?, dgIds: LongArray?,
    ): Long
}
