// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package com.marcelocantos.pigeon.crypto

import com.marcelocantos.pigeon.jni.PigeonNative
import java.nio.ByteBuffer
import java.nio.charset.CodingErrorAction
import java.time.Instant
import java.time.temporal.ChronoUnit
import java.util.Base64

/** The default lifetime of a [PairingArtifact] when none is specified. */
val DEFAULT_PAIRING_TTL: java.time.Duration = java.time.Duration.ofDays(30)

/** Thrown when a [PairingArtifact] is used past its `expiresAt` timestamp. */
class PairingExpiredException(val expiresAt: Instant) :
    Exception("pigeon: pairing artifact expired at $expiresAt")

/**
 * The stored pairing record (docs/protocol-v2.md section 9): the C
 * core's "PGR" version 2 encoding of the peer's authenticated static
 * public key, its instance ID, the pairing secret, the relay URL and
 * this side's role.
 *
 * The bytes are opaque to Kotlin: [fromBytes] has the C core decode and
 * check them, and the session handshake checks them again against the
 * identity in use. The record holds no private key, but it does hold
 * the pairing secret: store it under OS protection
 * ([AndroidKeystoreCredentialStore] on Android).
 */
class PairingRecord private constructor(
    private val encoded: ByteArray,
    /** This side's role in sessions with the peer. */
    val role: Role,
    private val localStatic: ByteArray,
    private val peerStatic: ByteArray,
    /** InstanceID of the peer's static key, computed by the core. */
    val peerInstanceID: String,
    /** The relay the peer parks on (empty on a responder's record). */
    val relayURL: String,
) {
    enum class Role(val wire: Int) { INITIATOR(1), RESPONDER(2) }

    /** The static public key of the identity this record belongs to. */
    val localStaticPublic: ByteArray get() = localStatic.copyOf()

    /** The peer's authenticated static public key. */
    val peerStaticPublic: ByteArray get() = peerStatic.copyOf()

    /** The encoded record. Holds the pairing secret: wipe the copy when done. */
    fun toBytes(): ByteArray = encoded.copyOf()

    override fun equals(other: Any?): Boolean =
        other is PairingRecord && encoded.contentEquals(other.encoded)

    override fun hashCode(): Int = encoded.contentHashCode()

    override fun toString(): String = "PairingRecord(role=$role, peer=$peerInstanceID, relay=$relayURL)"

    companion object {
        /** Decode and check a stored record (throws PigeonException(MALFORMED)). */
        fun fromBytes(bytes: ByteArray): PairingRecord {
            val f = PigeonNative.recordInspect(bytes)
            val role = when (f[0].single().toInt()) {
                1 -> Role.INITIATOR
                2 -> Role.RESPONDER
                else -> throw IllegalArgumentException("invalid pairing record role")
            }
            return PairingRecord(bytes.copyOf(), role, f[1], f[2], strictUtf8(f[3]), strictUtf8(f[4]))
        }
    }
}

/**
 * The persistable, expirable envelope around a stored [PairingRecord]:
 * what a [CredentialStore] keeps across restarts.
 *
 * JSON form (shared with the Swift SDK):
 * `{"record":"<base64 PGR bytes>","issued_at":"<ISO-8601>","expires_at":"<ISO-8601>"}`,
 * with `expires_at` = the Unix epoch for "never". [toText] is
 * base64url-nopad of that JSON. Neither form carries a private key, and
 * neither carries the pairing token (a bearer secret that must not be
 * stored after the ceremony).
 */
data class PairingArtifact(
    val record: PairingRecord,
    val issuedAt: Instant = Instant.now(),
    /** `null` means the artifact never expires. */
    val expiresAt: Instant? = null,
) {
    /** Reports whether the artifact is past its expiry at [now]. */
    fun isExpired(now: Instant = Instant.now()): Boolean {
        val exp = expiresAt ?: return false
        return !now.isBefore(exp)
    }

    /** Throws [PairingExpiredException] if the artifact has expired at [now]. */
    fun checkNotExpired(now: Instant = Instant.now()) {
        if (isExpired(now)) throw PairingExpiredException(expiresAt!!)
    }

    /** Canonical JSON. Holds the pairing secret: store it under OS protection. */
    fun toJson(): String {
        val rec = record.toBytes()
        try {
            return buildString {
                append("{\"record\":\"").append(Base64.getEncoder().encodeToString(rec)).append("\",")
                append("\"issued_at\":\"").append(iso(issuedAt)).append("\",")
                append("\"expires_at\":\"").append(iso(expiresAt ?: Instant.EPOCH)).append("\"}")
            }
        } finally {
            rec.fill(0)
        }
    }

    /** base64url-nopad of [toJson]. */
    fun toText(): String =
        Base64.getUrlEncoder().withoutPadding().encodeToString(toJson().toByteArray(Charsets.UTF_8))

    companion object {
        /** An artifact wrapping [record] with a TTL (default 30 days; zero or negative = never). */
        fun mint(
            record: PairingRecord,
            issuedAt: Instant = Instant.now(),
            ttl: java.time.Duration = DEFAULT_PAIRING_TTL,
        ): PairingArtifact {
            val expiresAt = if (!ttl.isNegative && !ttl.isZero) issuedAt.plus(ttl) else null
            return PairingArtifact(record, issuedAt, expiresAt)
        }

        /** Parse the canonical JSON. Unknown keys are ignored; nesting is rejected. */
        fun fromJson(json: String): PairingArtifact {
            val obj = parseFlatJsonObject(json)
            fun field(key: String) = obj[key] ?: throw IllegalArgumentException("pairing artifact missing $key")
            val rec = try { Base64.getDecoder().decode(field("record")) } catch (e: IllegalArgumentException) {
                throw IllegalArgumentException("pairing artifact record is not base64", e)
            }
            try {
                val record = PairingRecord.fromBytes(rec)
                val issuedAt = Instant.parse(field("issued_at"))
                val exp = Instant.parse(field("expires_at"))
                return PairingArtifact(record, issuedAt, if (exp == Instant.EPOCH) null else exp)
            } finally {
                rec.fill(0)
            }
        }

        /** Decode the text encoding produced by [toText]. */
        fun fromText(text: String): PairingArtifact {
            val json = try { Base64.getUrlDecoder().decode(text.trim()) } catch (e: IllegalArgumentException) {
                throw IllegalArgumentException("pairing artifact text is not base64url", e)
            }
            return fromJson(strictUtf8(json))
        }

        /** Largest artifact JSON accepted (a record is at most 379 bytes). */
        internal const val MAX_JSON_LENGTH = 4096
    }
}

private fun iso(t: Instant): String = t.truncatedTo(ChronoUnit.SECONDS).toString()

internal fun strictUtf8(bytes: ByteArray): String =
    Charsets.UTF_8.newDecoder()
        .onMalformedInput(CodingErrorAction.REPORT)
        .onUnmappableCharacter(CodingErrorAction.REPORT)
        .decode(ByteBuffer.wrap(bytes))
        .toString()

/**
 * Parse one JSON object whose values are all strings: `{"k":"v",...}`.
 * Iterative and flat by construction (a nested object, array, number,
 * boolean or null is rejected), so hostile input cannot recurse; the
 * length is capped. Duplicate keys are rejected.
 */
internal fun parseFlatJsonObject(src: String): Map<String, String> {
    require(src.length <= PairingArtifact.MAX_JSON_LENGTH) { "JSON too long" }
    var i = 0
    fun fail(msg: String): Nothing = throw IllegalArgumentException("JSON: $msg at $i")
    fun skipWs() { while (i < src.length && src[i] in " \t\r\n") i++ }
    fun expect(c: Char) { if (i >= src.length || src[i] != c) fail("expected '$c'"); i++ }
    fun string(): String {
        expect('"')
        val sb = StringBuilder()
        while (true) {
            if (i >= src.length) fail("unterminated string")
            val c = src[i++]
            when {
                c == '"' -> return sb.toString()
                c == '\\' -> {
                    if (i >= src.length) fail("bad escape")
                    when (val e = src[i++]) {
                        '"' -> sb.append('"')
                        '\\' -> sb.append('\\')
                        '/' -> sb.append('/')
                        'b' -> sb.append('\b')
                        'f' -> sb.append('\u000C')
                        'n' -> sb.append('\n')
                        'r' -> sb.append('\r')
                        't' -> sb.append('\t')
                        'u' -> {
                            if (i + 4 > src.length) fail("bad unicode escape")
                            val code = src.substring(i, i + 4).toIntOrNull(16) ?: fail("bad unicode escape")
                            sb.append(code.toChar())
                            i += 4
                        }
                        else -> fail("bad escape '$e'")
                    }
                }
                c.code < 0x20 -> fail("control character in string")
                else -> sb.append(c)
            }
        }
    }
    val out = LinkedHashMap<String, String>()
    skipWs()
    expect('{')
    skipWs()
    if (i < src.length && src[i] == '}') {
        i++
    } else {
        while (true) {
            skipWs()
            val key = string()
            skipWs()
            expect(':')
            skipWs()
            if (i >= src.length || src[i] != '"') fail("only string values are allowed")
            val value = string()
            if (out.put(key, value) != null) fail("duplicate key")
            skipWs()
            if (i < src.length && src[i] == ',') { i++; continue }
            expect('}')
            break
        }
    }
    skipWs()
    if (i != src.length) fail("trailing characters")
    return out
}
