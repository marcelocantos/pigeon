// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package com.marcelocantos.pigeon.relay

import com.marcelocantos.pigeon.crypto.E2EChannel
import com.marcelocantos.pigeon.crypto.PigeonWire
import java.io.InputStream
import java.io.OutputStream
import java.net.HttpURLConnection
import java.net.URL
import java.nio.ByteBuffer

/**
 * Transport abstraction for a QUIC-like connection.
 * Applications provide an implementation backed by their QUIC library
 * (Cronet, quiche, etc.).
 *
 * Legacy single-channel wire. New code should target the multi-stream
 * peer API in [com.marcelocantos.pigeon.peer.Session] (T30), which
 * delegates to the C peer library via JNI. This interface and
 * [PigeonConn] remain for backwards-compat with the pre-T22 wire
 * protocol and will be removed once all consumers have ported.
 */
@Deprecated("Use com.marcelocantos.pigeon.peer.Session for the multi-stream wire (T30).")
interface QuicTransport {
    /** The bidirectional stream for reliable messages. */
    val inputStream: InputStream
    val outputStream: OutputStream

    /** Send an unreliable datagram. */
    fun sendDatagram(data: ByteArray)

    /** Receive the next datagram (blocking). */
    fun receiveDatagram(): ByteArray

    /** Close the transport. */
    fun close()
}

// Internal message types -- first byte of encrypted plaintext.
// These match the Go constants in conn.go.
private const val MSG_APP: Byte = 0x00
private const val MAX_MESSAGE_SIZE = 1_048_576 // 1 MiB

/**
 * Connection to a pigeon relay. Wraps a [QuicTransport] with the pigeon
 * protocol: length-prefixed framing, handshake, and optional E2E encryption.
 *
 * Mirrors the Go `pigeon.Conn` type. Create via [register] or [connect].
 *
 * Legacy single-channel wire — superseded by
 * [com.marcelocantos.pigeon.peer.Session] (T30). Retained for
 * backwards-compat with the pre-T22 wire protocol.
 */
@Deprecated("Use com.marcelocantos.pigeon.peer.Session for the multi-stream wire (T30).")
class PigeonConn internal constructor(
    private val transport: QuicTransport,
    /** The relay-assigned instance ID. */
    val instanceID: String,
    /**
     * For a [register] with an empty instance ID: the relay-issued capability
     * that [listen] on [instanceID] must present (🎯T73.10). null otherwise.
     */
    val listenCapability: ByteArray? = null,
) {
    private var channel: E2EChannel? = null
    private var dgChannel: E2EChannel? = null
    private val writeLock = Any()

    /** Set E2E encryption for stream messages. */
    fun setChannel(ch: E2EChannel) {
        channel = ch
    }

    /** Set E2E encryption for datagrams. */
    fun setDatagramChannel(ch: E2EChannel) {
        dgChannel = ch
    }

    /**
     * Send a message on the primary stream. Thread-safe.
     * In raw mode, data is sent as-is with length-prefix framing.
     * In encrypted mode, data is framed with a message-type byte and encrypted.
     */
    fun send(data: ByteArray) {
        val ch = channel
        val payload = if (ch != null) {
            val framed = ByteArray(1 + data.size)
            framed[0] = MSG_APP
            System.arraycopy(data, 0, framed, 1, data.size)
            ch.encrypt(framed)
        } else {
            data
        }

        synchronized(writeLock) {
            writeMessage(transport.outputStream, payload)
        }
    }

    /**
     * Receive a message from the primary stream.
     * In raw mode, returns the raw bytes. In encrypted mode, decrypts and
     * returns the application payload, silently discarding control messages.
     */
    fun recv(): ByteArray {
        while (true) {
            val data = readMessage(transport.inputStream)
            val ch = channel ?: return data

            val plaintext = ch.decrypt(data)
            when (plaintext[0]) {
                MSG_APP -> return plaintext.copyOfRange(1, plaintext.size)
                else -> continue // control message, discard
            }
        }
    }

    /** Send an unreliable datagram. */
    fun sendDatagram(data: ByteArray) {
        val payload = dgChannel?.encrypt(data) ?: data
        transport.sendDatagram(payload)
    }

    /** Receive the next datagram. */
    fun receiveDatagram(): ByteArray {
        val data = transport.receiveDatagram()
        return dgChannel?.decrypt(data) ?: data
    }

    /** Close the connection. */
    fun close() {
        transport.close()
    }
}

/**
 * Register as a backend with the relay.
 *
 * Under the T45 remote-Listen L1 model this opens the backend's control
 * connection: the relay assigns (or echoes) the instance ID and holds the
 * connection open for the instance's lifetime as a liveness signal. No
 * client traffic flows on it — each accepted client rides its own listen
 * connection (see [listen]).
 *
 * Sends the `register[:token[:instanceID]]` greeting over [transport],
 * proves ownership of a requested [instanceID] with [identity] (🎯T73.10),
 * and reads the relay-assigned instance ID. With an empty [instanceID]
 * the relay assigns one and returns a listen capability
 * ([PigeonConn.listenCapability]) after it.
 *
 * @param transport a QUIC transport connected to the relay with ALPN "pigeon"
 * @param token optional bearer token for authentication
 * @param instanceID optional requested instance ID (relay echoes it back)
 * @param identity the keypair [instanceID] derives from; required with [instanceID]
 * @return a [PigeonConn] holding the control connection
 */
fun register(
    transport: QuicTransport,
    token: String? = null,
    host: String? = null,
    instanceID: String = "",
    identity: RelayIdentity? = null,
): PigeonConn {
    require(instanceID.isEmpty() || identity != null) { "a requested instance ID needs its identity" }
    if (host != null) wakeRelay(host)
    val greeting = PigeonWire.encodeRelayGreetingRegister(token ?: "", instanceID)
    writeMessage(transport.outputStream, greeting)
    if (instanceID.isNotEmpty()) {
        RelayAuth.answer(transport, RelayAuth.ROLE_REGISTER, instanceID, identity, null)
    }
    val ack = readMessage(transport.inputStream)
    if (instanceID.isNotEmpty()) return PigeonConn(transport, String(ack, Charsets.UTF_8))
    check(ack.size > RelayAuth.CAPABILITY_SIZE) { "register ack lacks a listen capability" }
    val split = ack.size - RelayAuth.CAPABILITY_SIZE
    return PigeonConn(transport, String(ack, 0, split, Charsets.UTF_8), ack.copyOfRange(split, ack.size))
}

/**
 * Park a listen connection at the relay for the given instance.
 *
 * The relay acks with the instance ID, then parks the connection until a
 * client matches it, at which point the relay bridges the two whole
 * connections end-to-end. The returned [PigeonConn] then carries that one
 * client's traffic.
 *
 * Sends the `listen[:token[:instanceID]]` greeting over [transport] and
 * answers the relay's ownership challenge (🎯T73.10): with [identity] for
 * a key-derived ID, or with [listenCapability] (from the register ack)
 * for a relay-assigned one.
 *
 * @param transport a QUIC transport connected to the relay with ALPN "pigeon"
 * @param instanceID the instance to listen on (from [register])
 * @param token optional bearer token for authentication
 * @return a [PigeonConn] bound to the bridged client once one arrives
 */
fun listen(
    transport: QuicTransport,
    instanceID: String,
    token: String? = null,
    host: String? = null,
    identity: RelayIdentity? = null,
    listenCapability: ByteArray? = null,
): PigeonConn {
    require(identity != null || listenCapability != null) { "listen needs an identity or listen capability" }
    if (host != null) wakeRelay(host)
    val greeting = PigeonWire.encodeRelayGreetingListen(token ?: "", instanceID)
    writeMessage(transport.outputStream, greeting)
    RelayAuth.answer(transport, RelayAuth.ROLE_LISTEN, instanceID, identity, listenCapability)
    // Ack carries the instance ID; the connection then parks until a
    // client is bridged onto it.
    readMessage(transport.inputStream)
    return PigeonConn(transport, instanceID)
}

/**
 * Connect as a client to a specific backend instance.
 *
 * Sends the `connect:<instanceID>` greeting over [transport] and reads the
 * relay's "ok" ack, which returns only once the relay has matched a parked
 * backend listen and the end-to-end bridge is live — so the caller can
 * begin talking to the backend immediately afterward.
 *
 * @param transport a QUIC transport connected to the relay with ALPN "pigeon"
 * @param instanceID the relay-assigned instance ID of the target backend
 * @return a [PigeonConn] ready for bidirectional messaging
 */
fun connect(transport: QuicTransport, instanceID: String, host: String? = null): PigeonConn {
    if (host != null) wakeRelay(host)
    writeMessage(transport.outputStream, PigeonWire.encodeRelayGreetingConnect(instanceID))
    // "ok" ack means the relay has bridged this connection onto a backend
    // listen end-to-end.
    readMessage(transport.inputStream)
    return PigeonConn(transport, instanceID)
}

/**
 * Wake a Fly.io relay that may be auto-stopped.
 *
 * Sends an HTTPS request to /health, which triggers Fly's proxy to
 * start the machine. No-op if the relay is already running.
 * Best-effort — exceptions are silently ignored.
 *
 * @param host relay hostname (e.g., "carrier-pigeon.fly.dev")
 * @param port HTTPS port (typically 443)
 */
fun wakeRelay(host: String, port: Int = 443) {
    try {
        val url = URL("https://$host:$port/health")
        val conn = url.openConnection() as HttpURLConnection
        conn.connectTimeout = 10_000
        conn.readTimeout = 10_000
        conn.requestMethod = "GET"
        conn.responseCode // triggers the request
        conn.disconnect()
    } catch (_: Exception) {
        // Best-effort.
    }
}

// ---- Length-prefixed framing (matches Go writeMessage/readMessage) ----

internal fun writeMessage(out: OutputStream, data: ByteArray) {
    require(data.size <= MAX_MESSAGE_SIZE) { "message too large: ${data.size} > $MAX_MESSAGE_SIZE" }
    val header = ByteBuffer.allocate(4).putInt(data.size).array()
    out.write(header)
    out.write(data)
    out.flush()
}

internal fun readMessage(inp: InputStream): ByteArray {
    val header = readExact(inp, 4)
    val length = ByteBuffer.wrap(header).int
    if (length < 0 || length > MAX_MESSAGE_SIZE) {
        throw IllegalStateException("message too large: $length")
    }
    return readExact(inp, length)
}

/** Read exactly [n] bytes or throw. */
private fun readExact(inp: InputStream, n: Int): ByteArray {
    val buf = ByteArray(n)
    var offset = 0
    while (offset < n) {
        val read = inp.read(buf, offset, n - offset)
        if (read < 0) throw IllegalStateException("stream closed")
        offset += read
    }
    return buf
}
