// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package com.marcelocantos.pigeon.crypto

import android.content.Context
import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import java.io.File
import java.nio.file.Files
import java.nio.file.NoSuchFileException
import java.security.KeyStore
import java.time.Instant
import javax.crypto.Cipher
import javax.crypto.KeyGenerator
import javax.crypto.SecretKey
import javax.crypto.spec.GCMParameterSpec

/**
 * The default [CredentialStore] on Android.
 *
 * An AES-256-GCM key generated inside the Android Keystore (it never
 * leaves it) seals the artifact JSON and the identity's private key.
 * The sealed files live in app-private, no-backup storage
 * (`Context.noBackupFilesDir/pigeon/`) — a restored backup would be
 * useless anyway, because the Keystore key does not travel with it —
 * and are written owner-only and atomically. The store name and the
 * kind of secret are bound in as AAD, so a sealed file cannot be
 * swapped for another.
 *
 * UNTESTED OFF-DEVICE: the Android Keystore does not exist on the
 * desktop JVM, so the unit tests only compile this class. It needs an
 * on-device (instrumentation) test before it is relied on.
 */
class AndroidKeystoreCredentialStore(
    context: Context,
    private val name: String = "pigeon",
    var now: () -> Instant = { Instant.now() },
) : CredentialStore {

    init {
        require(name.isNotEmpty() && name.all { it.isLetterOrDigit() || it == '-' || it == '_' }) {
            "store name must be letters, digits, '-' or '_'"
        }
    }

    private val dir = File(context.applicationContext.noBackupFilesDir, "pigeon")
    private val artifactFile = File(dir, "$name.pairing.sealed")
    private val identityFile = File(dir, "$name.identity.sealed")
    private val alias = "pigeon-credential-$name"

    override fun save(artifact: PairingArtifact) {
        val plain = artifact.toJson().toByteArray(Charsets.UTF_8)
        try { writePrivateFile(artifactFile, seal(plain, ARTIFACT)) } finally { plain.fill(0) }
    }

    override fun load(): PairingArtifact {
        val plain = open(readOrNull(artifactFile) ?: throw NoCredentialException(), ARTIFACT)
        try { return PairingArtifact.fromJson(strictUtf8(plain)) } finally { plain.fill(0) }
    }

    override fun delete() {
        Files.deleteIfExists(artifactFile.toPath())
    }

    override fun isExpired(): Boolean = load().isExpired(now())

    override fun saveIdentity(identity: Identity) {
        val key = identity.exportPrivateKey()
        try { writePrivateFile(identityFile, seal(key, IDENTITY)) } finally { key.fill(0) }
    }

    override fun loadIdentity(): Identity {
        val key = open(readOrNull(identityFile) ?: throw NoCredentialException(), IDENTITY)
        try { return Identity.fromPrivateKey(key) } finally { key.fill(0) }
    }

    override fun deleteIdentity() {
        Files.deleteIfExists(identityFile.toPath())
    }

    private fun readOrNull(file: File): ByteArray? =
        try { Files.readAllBytes(file.toPath()) } catch (_: NoSuchFileException) { null }

    private fun aad(kind: String) = "pigeon/credential/v1/$name/$kind".toByteArray(Charsets.UTF_8)

    private fun wrappingKey(): SecretKey {
        val ks = KeyStore.getInstance(KEYSTORE).apply { load(null) }
        (ks.getKey(alias, null) as? SecretKey)?.let { return it }
        val gen = KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, KEYSTORE)
        gen.init(
            KeyGenParameterSpec.Builder(alias, KeyProperties.PURPOSE_ENCRYPT or KeyProperties.PURPOSE_DECRYPT)
                .setBlockModes(KeyProperties.BLOCK_MODE_GCM)
                .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE)
                .setKeySize(KEY_BITS)
                .setRandomizedEncryptionRequired(true)
                .build(),
        )
        return gen.generateKey()
    }

    // Layout: version (1) || IV length (1) || IV || ciphertext+tag.
    private fun seal(plain: ByteArray, kind: String): ByteArray {
        val cipher = Cipher.getInstance(TRANSFORMATION)
        cipher.init(Cipher.ENCRYPT_MODE, wrappingKey()) // the Keystore picks a fresh IV
        cipher.updateAAD(aad(kind))
        val ct = cipher.doFinal(plain)
        val iv = cipher.iv
        return byteArrayOf(FORMAT_VERSION, iv.size.toByte()) + iv + ct
    }

    private fun open(sealed: ByteArray, kind: String): ByteArray {
        require(sealed.size > 2 && sealed[0] == FORMAT_VERSION) { "sealed credential has an unknown format" }
        val ivLen = sealed[1].toInt() and 0xFF
        require(ivLen in 12..16 && sealed.size >= 2 + ivLen + TAG_BITS / 8) { "sealed credential is truncated" }
        val cipher = Cipher.getInstance(TRANSFORMATION)
        cipher.init(Cipher.DECRYPT_MODE, wrappingKey(), GCMParameterSpec(TAG_BITS, sealed, 2, ivLen))
        cipher.updateAAD(aad(kind))
        return cipher.doFinal(sealed, 2 + ivLen, sealed.size - 2 - ivLen)
    }

    private companion object {
        const val KEYSTORE = "AndroidKeyStore"
        const val TRANSFORMATION = "AES/GCM/NoPadding"
        const val KEY_BITS = 256
        const val TAG_BITS = 128
        const val FORMAT_VERSION: Byte = 1
        const val ARTIFACT = "pairing-artifact"
        const val IDENTITY = "identity"
    }
}
