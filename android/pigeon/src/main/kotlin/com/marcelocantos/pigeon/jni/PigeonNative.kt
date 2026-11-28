// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package com.marcelocantos.pigeon.jni

/**
 * Low-level JNI bindings to the pigeon C peer library.
 *
 * Each method maps directly to a `pigeon_*` C symbol. Ownership of
 * native memory is expressed via opaque `Long` handles; the higher-
 * level Kotlin types (`com.marcelocantos.pigeon.peer.Session`,
 * `Stream`, `Datagram`) wrap these handles in `AutoCloseable` types
 * and are the API consumers should normally use.
 *
 * The shared library `libpigeon-jni` is loaded eagerly from the class
 * initialiser: the test JVM looks for it on `java.library.path`,
 * which the Gradle build feeds via `pigeon-jni.libDir`. On Android
 * `System.loadLibrary` resolves it from the APK's jniLibs folder.
 *
 * If the library can't be found at class-init time the static
 * initialiser throws `UnsatisfiedLinkError`. Callers that want a
 * graceful skip can bracket their JNI code in
 * `try { PigeonNative.ensureLoaded(); ... } catch (UnsatisfiedLinkError)`.
 */
object PigeonNative {

    init {
        // Allow the build to push native libs onto java.library.path
        // via the Gradle test configuration. Both the Android NDK and
        // a desktop JNI build use the same library name; resolution is
        // the JVM's responsibility.
        try {
            System.loadLibrary("pigeon-jni")
        } catch (e: UnsatisfiedLinkError) {
            // Re-throw with extra context so the test failure message
            // points at the Gradle build instead of a cryptic
            // 'no pigeon-jni in java.library.path' string.
            throw UnsatisfiedLinkError(
                "Failed to load libpigeon-jni: ${e.message}. " +
                "java.library.path=${System.getProperty("java.library.path")}",
            )
        }
    }

    /** No-op accessor that triggers static initialisation. */
    fun ensureLoaded() = Unit

    // --- Crypto ---

    /** Generate an X25519 key pair. Returns 64 bytes: 32-byte priv || 32-byte pub. */
    @JvmStatic external fun keypair(): ByteArray

    /** Derive a 32-byte session key from local priv + peer pub + HKDF info. */
    @JvmStatic external fun deriveSessionKey(
        priv: ByteArray,
        peerPub: ByteArray,
        info: ByteArray?,
    ): ByteArray

    /** 6-digit order-independent confirmation code. Returns the digits as a String. */
    @JvmStatic external fun deriveConfirmationCode(
        pubA: ByteArray,
        pubB: ByteArray,
    ): String

    // --- Wire helpers ---

    /** Encode an unsigned varint in Go's binary.PutUvarint format. */
    @JvmStatic external fun uvarintEncode(v: Long): ByteArray

    /**
     * Encode the stream-header: `[uvarint name-len][name]`. Post-T45 the
     * 4-byte clientTag prefix is gone — each session rides its own
     * end-to-end QUIC connection, so the header is symmetric on both sides.
     */
    @JvmStatic external fun encodeStreamHeader(
        name: String,
    ): ByteArray

    // --- Channel ---

    /**
     * Returns an opaque protocol-v1 pigeon_channel pointer (mode = 0
     * strict, 1 datagrams). A v1 AEAD primitive for the Kotlin Channel and
     * the cross-language vectors; no session can be built from it.
     * Removed by 🎯T73.8.
     */
    @JvmStatic external fun channelInit(
        sendKey: ByteArray,
        recvKey: ByteArray,
        mode: Int,
    ): Long

    @JvmStatic external fun channelFree(handle: Long)

    @JvmStatic external fun channelEncrypt(handle: Long, plaintext: ByteArray): ByteArray

    @JvmStatic external fun channelDecrypt(handle: Long, ciphertext: ByteArray): ByteArray

    // --- Sessions (loopback test transport) ---

    /**
     * TEST ONLY. Create two sessions over an in-process loopback
     * transport by running a real in-memory Noise session handshake
     * (fresh static keys and psk). Returns `[initiator, responder]`.
     * Each handle owns its pigeon_session and a shared loopback pair
     * (refcounted). No key material is supplied.
     *
     * `dgChannelNames` and `dgChannelIds` declare the agreed-upon
     * datagram channel table; both peers get the same list. Pass
     * null/empty to skip datagram channels.
     */
    @JvmStatic external fun newLoopbackPair(
        dgChannelNames: Array<String>?,
        dgChannelIds: LongArray?,
    ): LongArray

    @JvmStatic external fun sessionFree(handle: Long)

    /** Open a fresh outbound stream on this session. Returns a pigeon_stream*. */
    @JvmStatic external fun sessionOpenStream(sessionHandle: Long, name: String): Long

    /**
     * Accept the next peer-opened stream (its name comes from its sealed
     * open record) and return a pigeon_stream*. `nameOut[0]` is set to
     * the stream name. Returns 0 if no stream is pending.
     */
    @JvmStatic external fun sessionAcceptStream(
        sessionHandle: Long,
        nameOut: Array<String?>,
    ): Long

    @JvmStatic external fun streamFree(handle: Long)

    @JvmStatic external fun streamSend(handle: Long, msg: ByteArray)

    @JvmStatic external fun streamRecv(handle: Long): ByteArray

    @JvmStatic external fun streamClose(handle: Long)

    // --- Datagrams ---

    @JvmStatic external fun sessionGetDatagram(sessionHandle: Long, name: String): Long

    @JvmStatic external fun datagramFree(handle: Long)

    @JvmStatic external fun datagramSend(handle: Long, payload: ByteArray)

    /** Returns the application payload, or an empty array if the channel-id didn't match. */
    @JvmStatic external fun datagramRecv(handle: Long): ByteArray

    // --- JVM-callback transport (T36) ---

    /**
     * TEST ONLY. Run the in-memory Noise session handshake over two
     * connected JVM-callback transports and return
     * `[initiatorSession, responderSession]`. The initiator opens the
     * primary stream; the responder accepts it.
     *
     * Each transport must be a JVM object exposing the seven methods the
     * C side resolves by name and signature:
     *
     *   - `openStream(): Long`                — `()J`
     *   - `acceptStream(): Long`              — `()J`
     *   - `sendOnStream(Long, ByteArray)`     — `(J[B)V`
     *   - `recvOnStream(Long): ByteArray`     — `(J)[B`
     *   - `closeStream(Long)`                 — `(J)V`
     *   - `sendDatagram(ByteArray)`           — `([B)V`
     *   - `recvDatagram(): ByteArray`         — `()[B`
     *
     * Handles returned by `openStream` / `acceptStream` are opaque
     * `Long` values minted by the transport — the C side stores them
     * inside `pigeon_stream_handle*` and hands them back on per-stream
     * calls. A return value of `0` from open/accept signals failure
     * (or "no stream pending" for accept).
     *
     * Methods that fail should throw — the JNI layer clears the
     * pending exception, returns -1 to the C library, and surfaces a
     * `RuntimeException` to the Kotlin caller at the next API
     * boundary.
     *
     * Each session retains a global ref to its transport until
     * [sessionFree]; the caller can drop its local references safely
     * once this method returns.
     */
    @JvmStatic external fun jniTransportSessionPair(
        initiator: Any,
        responder: Any,
        dgChannelNames: Array<String>?,
        dgChannelIds: LongArray?,
    ): LongArray

    /**
     * Accept for sessions backed by the JVM-callback transport; same
     * contract as [sessionAcceptStream].
     *
     * Returns 0 if no stream is currently pending. `nameOut[0]` is
     * populated with the decoded stream name on success.
     */
    @JvmStatic external fun sessionAcceptStreamGeneric(
        sessionHandle: Long,
        nameOut: Array<String?>,
    ): Long

    // --- Native ngtcp2 connection (T66.2) ---
    // All methods are blocking and one connection must be used on one thread
    // at a time. NativeBridge must close streams/datagrams, Session, Connection
    // in that order. Session owns its own native session, not the Connection.
    // CONNECT greeting has NO token field: nonempty CONNECT token throws
    // IllegalArgumentException, rather than being silently ignored.
    // REGISTER/LISTEN may send a token. Production passes verifyPeer=true;
    // an insecure connection requires an explicit device-test opt-out.
    // Ownership proof (🎯T73.10): REGISTER with a non-empty instanceId and
    // LISTEN on a key-derived ID pass identityPrivateKey (the 32-byte X25519
    // private key the ID derives from); LISTEN on a relay-assigned ID passes
    // the 32-byte listenCapability from its register ack. CONNECT passes
    // null for both.
    @JvmStatic external fun connectionOpen(
        host: String, port: String, instanceId: String, role: Int,
        token: String?, verifyPeer: Boolean, caCertFile: String?, timeoutMs: Int,
        identityPrivateKey: ByteArray?, listenCapability: ByteArray?,
    ): Long

    /** Pairing pipe on a CONNECT connection's primary stream: sends the v1
     * arrival marker, then carries ceremony messages verbatim. Not a
     * session (no record layer); free with [pairingPipeFree] before
     * [connectionClose]. */
    @JvmStatic external fun connectionPairingPipe(connection: Long): Long

    @JvmStatic external fun pairingPipeSend(pipe: Long, msg: ByteArray)

    @JvmStatic external fun pairingPipeRecv(pipe: Long): ByteArray

    @JvmStatic external fun pairingPipeFree(pipe: Long)

    /** Activated CONNECT over the C 420-byte PGR v1 PairingRecord wire format.
     * Runs C auth_request/auth_ok, then builds the v2 session (sending its
     * confirm record) before returning. Requires nonempty deviceId. */
    @JvmStatic external fun connectionActivate(
        connection: Long, deviceId: String, pairingRecord: ByteArray,
        dgNames: Array<String>?, dgIds: LongArray?,
    ): Long

    /** Throws IllegalStateException if a session or pipe still borrows the transport. */
    @JvmStatic external fun connectionClose(connection: Long)

}
