// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package com.marcelocantos.pigeon.crypto

import java.io.File

/** Shared loader for `c/test/vectors.json` (Go-generated cross-language oracle). */
internal object CanonicalCryptoVectors {

    data class Vectors(
        val alicePrivate: ByteArray,
        val alicePublic: ByteArray,
        val bobPrivate: ByteArray,
        val bobPublic: ByteArray,
        val sessionKey: ByteArray,
        val confirmationCode: String,
        val plaintext: String,
        val ciphertext: ByteArray,
        val symmetricMaster: ByteArray,
        val symmetricPlaintext: String,
        val symmetricCiphertextC2S: ByteArray,
        val symmetricCiphertextS2C: ByteArray,
    )

    fun load(): Vectors {
        val json = File(repoRoot(), "c/test/vectors.json").readText()
        return Vectors(
            alicePrivate = hexDecode(jsonStringField(json, "alice_private")),
            alicePublic = hexDecode(jsonStringField(json, "alice_public")),
            bobPrivate = hexDecode(jsonStringField(json, "bob_private")),
            bobPublic = hexDecode(jsonStringField(json, "bob_public")),
            sessionKey = hexDecode(jsonStringField(json, "session_key")),
            confirmationCode = jsonStringField(json, "confirmation_code"),
            plaintext = jsonStringField(json, "plaintext"),
            ciphertext = hexDecode(jsonStringField(json, "ciphertext")),
            symmetricMaster = hexDecode(jsonStringField(json, "symmetric_master")),
            symmetricPlaintext = jsonStringField(json, "symmetric_plaintext"),
            symmetricCiphertextC2S = hexDecode(jsonStringField(json, "symmetric_ciphertext_c2s")),
            symmetricCiphertextS2C = hexDecode(jsonStringField(json, "symmetric_ciphertext_s2c")),
        )
    }

    private fun repoRoot(): File {
        var dir: File? = File(System.getProperty("user.dir"))
        while (dir != null) {
            if (File(dir, "c/test/vectors.json").isFile) return dir
            dir = dir.parentFile
        }
        error("c/test/vectors.json not found from user.dir=${System.getProperty("user.dir")}")
    }

    private fun jsonStringField(json: String, key: String): String {
        val pattern = Regex("\"" + Regex.escape(key) + "\"\\s*:\\s*\"([^\"]*)\"")
        return pattern.find(json)?.groupValues?.get(1)
            ?: error("missing field $key in vectors.json")
    }

    fun hexDecode(hex: String): ByteArray {
        require(hex.length % 2 == 0) { "odd-length hex" }
        return ByteArray(hex.length / 2) { i ->
            hex.substring(i * 2, i * 2 + 2).toInt(16).toByte()
        }
    }
}
