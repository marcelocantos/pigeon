// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package com.marcelocantos.pigeon.crypto

import com.marcelocantos.pigeon.PigeonException
import com.marcelocantos.pigeon.jni.PigeonNative
import java.io.File
import java.nio.file.Files
import java.nio.file.Path
import java.nio.file.attribute.PosixFilePermission
import java.security.SecureRandom
import java.time.Duration
import java.time.Instant
import java.util.Base64
import kotlin.test.assertContentEquals
import kotlin.test.assertEquals
import kotlin.test.assertFalse
import kotlin.test.assertNull
import kotlin.test.assertTrue
import org.junit.jupiter.api.Test
import org.junit.jupiter.api.assertThrows
import org.junit.jupiter.api.io.TempDir

/**
 * Build a "PGR" v2 record the way the C core lays it out
 * (docs/protocol-v2.md section 9). Test-only: real records come from
 * pairing; the C decoder checks these the same way.
 */
internal fun testRecordBytes(
    local: Identity,
    peer: Identity,
    role: PairingRecord.Role = PairingRecord.Role.INITIATOR,
    relayURL: String = "https://relay.example.com",
    peerInstanceID: String = peer.instanceID,
): ByteArray {
    val url = relayURL.toByteArray(Charsets.UTF_8)
    val secret = ByteArray(32).also { SecureRandom().nextBytes(it) }
    return byteArrayOf('P'.code.toByte(), 'G'.code.toByte(), 'R'.code.toByte(), 2, role.wire.toByte()) +
        local.publicKey + peer.publicKey + peerInstanceID.toByteArray(Charsets.US_ASCII) + secret +
        byteArrayOf(url.size.toByte()) + url
}

class PairingArtifactTest {

    private val local = Identity.generate()
    private val peer = Identity.generate()
    private val issued = Instant.parse("2026-04-25T12:00:00Z")

    private fun record() = PairingRecord.fromBytes(testRecordBytes(local, peer))

    private fun artifact(ttl: Duration = DEFAULT_PAIRING_TTL) = PairingArtifact.mint(record(), issued, ttl)

    @Test
    fun recordFieldsComeFromTheCoreDecoder() {
        val r = record()
        assertEquals(PairingRecord.Role.INITIATOR, r.role)
        assertEquals(peer.instanceID, r.peerInstanceID)
        assertEquals("https://relay.example.com", r.relayURL)
        assertContentEquals(local.publicKey, r.localStaticPublic)
        assertContentEquals(peer.publicKey, r.peerStaticPublic)
        assertFalse(r.toString().contains(Base64.getEncoder().encodeToString(r.toBytes())))
    }

    @Test
    fun recordDecoderRejectsTampering() {
        val good = testRecordBytes(local, peer)
        // Peer instance ID that is not InstanceID(peer key).
        val wrongID = testRecordBytes(local, peer, peerInstanceID = local.instanceID)
        assertEquals(PigeonException.MALFORMED,
            assertThrows<PigeonException> { PairingRecord.fromBytes(wrongID) }.code)
        // v1 record version.
        val v1 = good.copyOf().also { it[3] = 1 }
        assertThrows<PigeonException> { PairingRecord.fromBytes(v1) }
        // Trailing bytes and truncation.
        assertThrows<PigeonException> { PairingRecord.fromBytes(good + byteArrayOf(0)) }
        assertThrows<PigeonException> { PairingRecord.fromBytes(good.copyOf(good.size - 1)) }
        assertThrows<PigeonException> { PairingRecord.fromBytes(ByteArray(0)) }
    }

    @Test
    fun jsonRoundTripCarriesNoPrivateKey() {
        val a = artifact()
        val json = a.toJson()
        val restored = PairingArtifact.fromJson(json)
        assertEquals(a.record, restored.record)
        assertEquals(issued, restored.issuedAt)
        assertEquals(issued.plus(DEFAULT_PAIRING_TTL), restored.expiresAt)
        for (form in listOf(json, a.toText())) {
            val priv = local.exportPrivateKey()
            assertFalse(form.contains(Base64.getEncoder().encodeToString(priv)))
            assertFalse(form.contains(Base64.getUrlEncoder().withoutPadding().encodeToString(priv)))
        }
        assertEquals(setOf("record", "issued_at", "expires_at"), parseFlatJsonObject(json).keys)
    }

    @Test
    fun textRoundTrip() {
        val a = artifact()
        val text = a.toText()
        assertFalse(text.contains('+') || text.contains('/') || text.contains('='))
        assertEquals(a, PairingArtifact.fromText(text))
    }

    @Test
    fun parsesTheSwiftEncoderShape() {
        // Swift's JSONEncoder escapes '/' and may order keys differently.
        val rec = Base64.getEncoder().encodeToString(testRecordBytes(local, peer)).replace("/", "\\/")
        val json = """{"expires_at":"1970-01-01T00:00:00Z","record":"$rec","issued_at":"2026-04-25T12:00:00Z"}"""
        val a = PairingArtifact.fromJson(json)
        assertNull(a.expiresAt)
        assertEquals(issued, a.issuedAt)
        assertEquals(peer.instanceID, a.record.peerInstanceID)
    }

    @Test
    fun jsonParserIsFlatAndBounded() {
        val rec = Base64.getEncoder().encodeToString(testRecordBytes(local, peer))
        for (bad in listOf(
            """{"record":{"x":"y"},"issued_at":"2026-04-25T12:00:00Z","expires_at":"1970-01-01T00:00:00Z"}""",
            """{"record":"$rec","issued_at":["x"],"expires_at":"1970-01-01T00:00:00Z"}""",
            """{"record":"$rec","record":"$rec","issued_at":"2026-04-25T12:00:00Z","expires_at":"1970-01-01T00:00:00Z"}""",
            """{"record":"$rec","issued_at":"2026-04-25T12:00:00Z","expires_at":"1970-01-01T00:00:00Z"} x""",
            """{"issued_at":"2026-04-25T12:00:00Z","expires_at":"1970-01-01T00:00:00Z"}""",
            "{".repeat(100_000),
            "[".repeat(3_000),
        )) {
            assertThrows<IllegalArgumentException>(bad.take(60)) { PairingArtifact.fromJson(bad) }
        }
    }

    @Test
    fun expiry() {
        val a = artifact(ttl = Duration.ofHours(24))
        assertFalse(a.isExpired(issued))
        assertFalse(a.isExpired(issued.plus(Duration.ofHours(1))))
        assertTrue(a.isExpired(issued.plus(Duration.ofHours(24))))
        assertThrows<PairingExpiredException> { a.checkNotExpired(issued.plus(Duration.ofHours(48))) }
        val never = artifact(ttl = Duration.ZERO)
        assertNull(never.expiresAt)
        assertFalse(never.isExpired(Instant.now().plus(Duration.ofDays(36500))))
        assertNull(PairingArtifact.fromJson(never.toJson()).expiresAt)
    }

    @Test
    fun identityRoundTripsThroughItsPrivateKey() {
        val restored = Identity.fromPrivateKey(local.exportPrivateKey())
        assertContentEquals(local.publicKey, restored.publicKey)
        assertEquals(local.instanceID, restored.instanceID)
        assertEquals(22, local.instanceID.length)
        assertThrows<IllegalArgumentException> { Identity.fromPrivateKey(ByteArray(31)) }
        assertEquals(PigeonNative.instanceId(local.publicKey), local.instanceID)
    }

    @Test
    fun fileCredentialStoreRoundTrip(@TempDir dir: Path) {
        val store = FileCredentialStore(File(dir.toFile(), "nested/artifact.json"))
        assertThrows<NoCredentialException> { store.load() }
        assertThrows<NoCredentialException> { store.isExpired() }
        assertThrows<NoCredentialException> { store.loadIdentity() }

        val a = artifact()
        store.save(a)
        assertEquals(a, store.load())
        store.saveIdentity(local)
        assertContentEquals(local.publicKey, store.loadIdentity().publicKey)

        store.delete()
        store.deleteIdentity()
        assertFalse(store.path.exists())
        assertFalse(store.identityPath.exists())
        store.delete() // no-op when absent
        store.deleteIdentity()
    }

    @Test
    fun fileCredentialStoreFilesAreOwnerOnlyAndLeaveNoTemporaries(@TempDir dir: Path) {
        val store = FileCredentialStore(File(dir.toFile(), "artifact.json"))
        store.save(artifact())
        store.save(artifact()) // replace in place
        store.saveIdentity(local)
        val ownerOnly = setOf(PosixFilePermission.OWNER_READ, PosixFilePermission.OWNER_WRITE)
        assertEquals(ownerOnly, Files.getPosixFilePermissions(store.path.toPath()))
        assertEquals(ownerOnly, Files.getPosixFilePermissions(store.identityPath.toPath()))
        assertEquals(setOf("artifact.json", "artifact.json.identity"),
            dir.toFile().list()!!.toSet())
    }

    @Test
    fun fileCredentialStoreIsExpired(@TempDir dir: Path) {
        val store = FileCredentialStore(File(dir.toFile(), "artifact.json"))
        store.save(artifact(ttl = Duration.ofHours(24)))
        store.now = { issued.plus(Duration.ofHours(1)) }
        assertFalse(store.isExpired())
        store.now = { issued.plus(Duration.ofHours(48)) }
        assertTrue(store.isExpired())
    }
}
