// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package com.marcelocantos.pigeon.peer

import com.marcelocantos.pigeon.crypto.Identity
import com.marcelocantos.pigeon.crypto.PairingRecord
import com.marcelocantos.pigeon.jni.PigeonNative
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

/**
 * How the native client checks the relay's TLS certificate (🎯T72.2).
 *
 * The default verifies: the relay's chain must reach a trusted root and
 * its certificate must name the relay host, or the connection fails
 * before the greeting (which carries any bearer token) is sent. The
 * trusted roots are [caCertFile] and/or [caCertPem] when either is set
 * (a private or self-signed relay; a certificate given here is a trust
 * anchor even if it is not a CA), otherwise the platform's: the system
 * CA directory on Android, the Security framework on a macOS JVM.
 *
 * [insecureSkipVerify] accepts any certificate for any host, so anyone
 * on the path can impersonate the relay and read the token. Throwaway
 * development relays only.
 */
data class RelayTLS(
    /** Path to a PEM bundle of trusted certificates. */
    val caCertFile: String? = null,
    /** A PEM bundle of trusted certificates. */
    val caCertPem: String? = null,
    val insecureSkipVerify: Boolean = false,
    /** Connect and relay-bridge timeout; 0 = the native default (10 s). */
    val timeoutMs: Int = 0,
) {
    init { require(timeoutMs >= 0) { "timeout must be nonnegative" } }
}

/** The session handshake deadline (PIGEON_SESSION_DEADLINE_MS). */
internal const val SESSION_DEADLINE_MS = 10_000L

/** Largest route, in UTF-8 bytes (PIGEON_SESSION_ROUTE_MAX). */
const val MAX_ROUTE_BYTES = 128

/**
 * Reconnect to a paired peer (docs/protocol-v2.md section 10): dial
 * `connect:<peer instance ID>` at the record's relay and run the
 * Noise_IKpsk2 "session" handshake in the C core with the record's
 * pairing secret and [identity]'s static key. [route] (UTF-8, at most
 * [MAX_ROUTE_BYTES], no NUL; empty = the default service) travels only
 * inside the handshake's encrypted payload.
 *
 * Returns a [Session] that owns its connection: closing the session
 * closes the connection. Throws `PigeonException` when the handshake
 * fails or misses its 10-second deadline (the peer has no record for
 * this device, a wrong record, an unreachable peer).
 */
suspend fun connectPaired(
    record: PairingRecord,
    identity: Identity,
    route: String = "",
    tls: RelayTLS = RelayTLS(),
    datagramChannels: List<DatagramChannelDef> = emptyList(),
): Session {
    require(record.role == PairingRecord.Role.INITIATOR) { "only an initiator record can reconnect" }
    require(record.localStaticPublic.contentEquals(identity.publicKey)) {
        "pairing record belongs to another identity"
    }
    val routeBytes = route.toByteArray(Charsets.UTF_8)
    require(routeBytes.size <= MAX_ROUTE_BYTES && !route.contains('\u0000')) {
        "route must be at most $MAX_ROUTE_BYTES UTF-8 bytes with no NUL"
    }
    val endpoint = RelayEndpoint.parse(record.relayURL)
    return withContext(Dispatchers.IO) {
        val conn = NativeConnection.connect(endpoint, record.peerInstanceID, tls)
        try {
            val priv = identity.privateKeyBytes()
            val rec = record.toBytes()
            val h = try {
                conn.withDeadline(SESSION_DEADLINE_MS) {
                    conn.ref.use {
                        PigeonNative.sessionConnect(conn.raw, priv, rec, routeBytes,
                            Session.datagramNames(datagramChannels), Session.datagramIds(datagramChannels))
                    }
                }
            } finally {
                priv.fill(0)
                rec.fill(0)
            }
            Session(h, conn).also { it.startWatcher() }
        } catch (t: Throwable) {
            conn.close()
            throw t
        }
    }
}
