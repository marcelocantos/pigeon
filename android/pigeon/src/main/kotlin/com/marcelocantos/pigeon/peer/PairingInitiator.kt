// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package com.marcelocantos.pigeon.peer

import com.marcelocantos.pigeon.PigeonException
import com.marcelocantos.pigeon.crypto.Identity
import com.marcelocantos.pigeon.crypto.PairingRecord
import com.marcelocantos.pigeon.crypto.strictUtf8
import com.marcelocantos.pigeon.jni.PigeonNative
import java.time.Instant
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

/** The handshake deadline (PIGEON_PAIRING_DEADLINE_MS). */
internal const val PAIRING_DEADLINE_MS = 10_000L

/** How long a rejecting side waits for its reject to reach the peer. */
internal const val REJECT_LINGER_MS = 10_000L

/** A decoded pairing token (docs/protocol-v2.md section 8.2). Holds the psk until [close]. */
internal class PairingToken private constructor(val handle: Long) : AutoCloseable {
    val relayInstanceID: String
    val relayURL: String
    val expiry: Instant = Instant.ofEpochSecond(PigeonNative.tokenExpiry(handle))

    init {
        val route = PigeonNative.tokenRoute(handle)
        relayInstanceID = strictUtf8(route[0])
        relayURL = strictUtf8(route[1])
    }

    fun expired(now: Instant): Boolean = !now.isBefore(expiry)

    override fun close() = PigeonNative.tokenFree(handle)

    companion object {
        /** Decode the token text (throws PigeonException(MALFORMED)). Does not check the expiry. */
        fun decode(text: String): PairingToken {
            val trimmed = text.trim()
            require(trimmed.all { it.code in 0x21..0x7e }) { "pairing token must be base64url text" }
            val bytes = trimmed.toByteArray(Charsets.US_ASCII)
            val h = try { PigeonNative.tokenDecode(bytes) } finally { bytes.fill(0) }
            return try { PairingToken(h) } catch (t: Throwable) { PigeonNative.tokenFree(h); throw t }
        }
    }
}

/**
 * Pair this device with the device that showed [token] (its QR code
 * text), as the protocol v2 initiator (docs/protocol-v2.md section 8):
 * dial the token's relay, run the Noise_IKpsk2 "pair" handshake in the
 * C core, show the 6-digit code to [confirm], and exchange verdicts.
 *
 * [confirm] must compare the code with the one the other device shows
 * and return true only on a match. Returns the stored record once both
 * sides accepted; persist it (with [identity]) in a
 * `CredentialStore`, then reach the peer with [connectPaired].
 *
 * Throws [PigeonException] with [PigeonException.REJECTED] when either
 * side rejected (nothing is stored), [PigeonException.TOKEN_EXPIRED]
 * for an expired token (before any network I/O),
 * [PigeonException.MALFORMED] for a bad token, and
 * [PigeonException.HANDSHAKE] (or a transport error) when the handshake
 * fails or misses its 10-second deadline.
 */
suspend fun pair(
    token: String,
    identity: Identity,
    confirm: suspend (code: String) -> Boolean,
    tls: RelayTLS = RelayTLS(),
): PairingRecord {
    return PairingToken.decode(token).use { tok ->
        if (tok.expired(Instant.now())) {
            throw PigeonException("pairing token expired", PigeonException.TOKEN_EXPIRED)
        }
        val endpoint = RelayEndpoint.parse(tok.relayURL)
        val conn = withContext(Dispatchers.IO) { NativeConnection.connect(endpoint, tok.relayInstanceID, tls) }
        try {
            val priv = identity.privateKeyBytes()
            val ceremony = try {
                conn.ref.use { PigeonNative.pairingInitiatorNew(conn.raw, tok.handle, priv) }
            } finally {
                priv.fill(0)
            }
            try {
                withContext(Dispatchers.IO) {
                    conn.withDeadline(PAIRING_DEADLINE_MS) { conn.ref.use { PigeonNative.pairingHandshake(ceremony) } }
                }
                val accept = confirm(PigeonNative.pairingCode(ceremony))
                val bytes = withContext(Dispatchers.IO) {
                    if (accept) {
                        // The verdict wait is the users' time: no deadline.
                        conn.ref.use { PigeonNative.pairingFinish(ceremony, true) }
                    } else {
                        conn.withDeadline(REJECT_LINGER_MS) { conn.ref.use { PigeonNative.pairingFinish(ceremony, false) } }
                    }
                }
                try { return PairingRecord.fromBytes(bytes) } finally { bytes.fill(0) }
            } finally {
                PigeonNative.pairingFree(ceremony)
            }
        } finally {
            conn.close()
        }
    }
}
