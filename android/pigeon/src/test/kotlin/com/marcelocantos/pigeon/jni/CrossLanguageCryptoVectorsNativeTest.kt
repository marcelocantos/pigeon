// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package com.marcelocantos.pigeon.jni

import com.marcelocantos.pigeon.crypto.CanonicalCryptoVectors
import com.marcelocantos.pigeon.crypto.deriveKeyFromSecret
import kotlin.test.Test
import kotlin.test.assertContentEquals
import kotlin.test.assertEquals

/** JNI/C stack locked to `c/test/vectors.json` (production peer path). */
class CrossLanguageCryptoVectorsNativeTest {

    @Test
    fun canonicalVectorsJSONViaNativeC() {
        val v = CanonicalCryptoVectors.load()

        val sessionKey = PigeonNative.deriveSessionKey(
            v.alicePrivate,
            v.bobPublic,
            "test-session".toByteArray(),
        )
        assertContentEquals(v.sessionKey, sessionKey)

        val bobSessionKey = PigeonNative.deriveSessionKey(
            v.bobPrivate,
            v.alicePublic,
            "test-session".toByteArray(),
        )
        assertContentEquals(v.sessionKey, bobSessionKey)

        assertEquals(
            v.confirmationCode,
            PigeonNative.deriveConfirmationCode(v.alicePublic, v.bobPublic),
        )

        val bobSendKey = PigeonNative.deriveSessionKey(
            v.bobPrivate,
            v.alicePublic,
            "bob-to-alice".toByteArray(),
        )
        val bobRecvKey = PigeonNative.deriveSessionKey(
            v.bobPrivate,
            v.alicePublic,
            "alice-to-bob".toByteArray(),
        )
        val bobCh = PigeonNative.channelInit(bobSendKey, bobRecvKey, 0)
        try {
            val pt = PigeonNative.channelDecrypt(bobCh, v.ciphertext)
            assertEquals(v.plaintext, String(pt, Charsets.UTF_8))
        } finally {
            PigeonNative.channelFree(bobCh)
        }

        val serverSend = deriveKeyFromSecret(v.symmetricMaster, "server-to-client".toByteArray())
        val serverRecv = deriveKeyFromSecret(v.symmetricMaster, "client-to-server".toByteArray())
        val serverCh = PigeonNative.channelInit(serverSend, serverRecv, 0)
        val clientSend = deriveKeyFromSecret(v.symmetricMaster, "client-to-server".toByteArray())
        val clientRecv = deriveKeyFromSecret(v.symmetricMaster, "server-to-client".toByteArray())
        val clientCh = PigeonNative.channelInit(clientSend, clientRecv, 0)
        try {
            val symPtC2S = PigeonNative.channelDecrypt(serverCh, v.symmetricCiphertextC2S)
            assertEquals(v.symmetricPlaintext, String(symPtC2S, Charsets.UTF_8))
            val symPtS2C = PigeonNative.channelDecrypt(clientCh, v.symmetricCiphertextS2C)
            assertEquals(v.symmetricPlaintext, String(symPtS2C, Charsets.UTF_8))
        } finally {
            PigeonNative.channelFree(serverCh)
            PigeonNative.channelFree(clientCh)
        }
    }
}
