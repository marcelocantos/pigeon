// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package com.marcelocantos.pigeon.crypto

import kotlin.test.Test
import kotlin.test.assertContentEquals
import kotlin.test.assertEquals

/** JCA stack locked to `c/test/vectors.json` (legacy PigeonConn path). */
class CrossLanguageCryptoVectorsTest {

    @Test
    fun canonicalVectorsJSON() {
        val v = CanonicalCryptoVectors.load()

        val sessionKey = deriveSessionKeyFromRaw(
            v.alicePrivate,
            v.bobPublic,
            "test-session".toByteArray(),
        )
        assertContentEquals(v.sessionKey, sessionKey)

        val bobSessionKey = deriveSessionKeyFromRaw(
            v.bobPrivate,
            v.alicePublic,
            "test-session".toByteArray(),
        )
        assertContentEquals(v.sessionKey, bobSessionKey)

        assertEquals(v.confirmationCode, deriveConfirmationCode(v.alicePublic, v.bobPublic))

        val bobSendKey = deriveSessionKeyFromRaw(
            v.bobPrivate,
            v.alicePublic,
            "bob-to-alice".toByteArray(),
        )
        val bobRecvKey = deriveSessionKeyFromRaw(
            v.bobPrivate,
            v.alicePublic,
            "alice-to-bob".toByteArray(),
        )
        val bobCh = E2EChannel(bobSendKey, bobRecvKey)
        val pt = bobCh.decrypt(v.ciphertext)
        assertEquals(v.plaintext, String(pt, Charsets.UTF_8))

        val serverSym = E2EChannel(v.symmetricMaster, isServer = true)
        val clientSym = E2EChannel(v.symmetricMaster, isServer = false)
        assertEquals(
            v.symmetricPlaintext,
            String(serverSym.decrypt(v.symmetricCiphertextC2S), Charsets.UTF_8),
        )
        assertEquals(
            v.symmetricPlaintext,
            String(clientSym.decrypt(v.symmetricCiphertextS2C), Charsets.UTF_8),
        )
    }
}
