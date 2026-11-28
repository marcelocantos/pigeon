// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package com.marcelocantos.pigeon.crypto

import java.io.File
import java.nio.ByteBuffer
import java.nio.channels.FileChannel
import java.nio.file.Files
import java.nio.file.NoSuchFileException
import java.nio.file.StandardCopyOption
import java.nio.file.StandardOpenOption
import java.nio.file.attribute.PosixFilePermission
import java.nio.file.attribute.PosixFilePermissions
import java.time.Instant

/** Thrown when no credential is currently stored. */
class NoCredentialException : Exception("pigeon: no credential stored")

/**
 * Persists what a device keeps after pairing: the [PairingArtifact]
 * (which holds the pairing secret) and this device's [Identity] (its
 * static private key). Both are secrets.
 *
 * On Android use [AndroidKeystoreCredentialStore]: it seals both with an
 * AES-GCM key held in the Android Keystore. [FileCredentialStore] is for
 * the desktop JVM and tests: owner-only plaintext files.
 */
interface CredentialStore {
    /** Replaces any existing artifact. */
    fun save(artifact: PairingArtifact)
    /** Returns the stored artifact or throws [NoCredentialException]. */
    fun load(): PairingArtifact
    /** Removes the stored artifact. No-op if absent. */
    fun delete()
    /**
     * Loads and reports whether the stored artifact's `expiresAt` is in
     * the past. Throws [NoCredentialException] when nothing is stored.
     */
    fun isExpired(): Boolean

    /** Replaces any stored identity. */
    fun saveIdentity(identity: Identity)
    /** Returns the stored identity or throws [NoCredentialException]. */
    fun loadIdentity(): Identity
    /** Removes the stored identity. No-op if absent. */
    fun deleteIdentity()
}

/**
 * File-backed credential store for the desktop JVM. The artifact's
 * canonical JSON goes to [path] and the identity's private key to
 * [identityPath], each as a plaintext file readable only by its owner.
 *
 * Each write creates a temporary file in the target directory with
 * owner-only permissions from the start (POSIX; elsewhere the default
 * ACLs apply), writes and syncs it, then atomically renames it over the
 * target: the secret is never in a file other users could open, and a
 * crash leaves the old or the new file, never a torn one.
 *
 * Not for Android: use [AndroidKeystoreCredentialStore].
 */
class FileCredentialStore(
    val path: File,
    val identityPath: File = File(path.path + ".identity"),
    var now: () -> Instant = { Instant.now() },
) : CredentialStore {

    override fun save(artifact: PairingArtifact) {
        val bytes = artifact.toJson().toByteArray(Charsets.UTF_8)
        try { writePrivateFile(path, bytes) } finally { bytes.fill(0) }
    }

    override fun load(): PairingArtifact {
        val bytes = readOrNull(path) ?: throw NoCredentialException()
        try { return PairingArtifact.fromJson(strictUtf8(bytes)) } finally { bytes.fill(0) }
    }

    override fun delete() {
        Files.deleteIfExists(path.toPath())
    }

    override fun isExpired(): Boolean = load().isExpired(now())

    override fun saveIdentity(identity: Identity) {
        val key = identity.exportPrivateKey()
        try { writePrivateFile(identityPath, key) } finally { key.fill(0) }
    }

    override fun loadIdentity(): Identity {
        val key = readOrNull(identityPath) ?: throw NoCredentialException()
        try { return Identity.fromPrivateKey(key) } finally { key.fill(0) }
    }

    override fun deleteIdentity() {
        Files.deleteIfExists(identityPath.toPath())
    }
}

private fun readOrNull(file: File): ByteArray? =
    try { Files.readAllBytes(file.toPath()) } catch (_: NoSuchFileException) { null }

/**
 * Atomically replace [target] with [data] in a file only its owner can
 * read: create the temporary file owner-only BEFORE any byte is written,
 * sync it, then rename it over the target.
 */
internal fun writePrivateFile(target: File, data: ByteArray) {
    val dir = (target.absoluteFile.parentFile ?: File(".")).toPath()
    val posix = dir.fileSystem.supportedFileAttributeViews().contains("posix")
    if (!Files.isDirectory(dir)) {
        if (posix) {
            Files.createDirectories(dir, PosixFilePermissions.asFileAttribute(
                setOf(PosixFilePermission.OWNER_READ, PosixFilePermission.OWNER_WRITE, PosixFilePermission.OWNER_EXECUTE)))
        } else {
            Files.createDirectories(dir)
        }
    }
    val prefix = "." + target.name + "."
    val tmp = if (posix) {
        Files.createTempFile(dir, prefix, ".tmp", PosixFilePermissions.asFileAttribute(
            setOf(PosixFilePermission.OWNER_READ, PosixFilePermission.OWNER_WRITE)))
    } else {
        Files.createTempFile(dir, prefix, ".tmp")
    }
    try {
        FileChannel.open(tmp, StandardOpenOption.WRITE, StandardOpenOption.TRUNCATE_EXISTING).use { ch ->
            val buf = ByteBuffer.wrap(data)
            while (buf.hasRemaining()) ch.write(buf)
            ch.force(true)
        }
        Files.move(tmp, target.toPath(), StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING)
    } catch (t: Throwable) {
        try { Files.deleteIfExists(tmp) } catch (e: Exception) { t.addSuppressed(e) }
        throw t
    }
}
