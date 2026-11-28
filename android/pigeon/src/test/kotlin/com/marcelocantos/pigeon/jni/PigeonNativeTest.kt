// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package com.marcelocantos.pigeon.jni

import kotlin.test.Test
import kotlin.test.assertContentEquals
import kotlin.test.assertEquals
import kotlin.test.assertFailsWith
import kotlin.test.assertNotNull
import kotlin.test.assertTrue

/**
 * Low-level tests for [PigeonNative] — exercise the JNI surface
 * directly, no Kotlin idiomatic wrappers.
 *
 * Pinned wire-byte vectors mirror c/test/test_pigeon.c::test_stream_header
 * so any drift between implementations breaks here too. Three independent
 * implementations (Go native, C, Kotlin-via-C) all agree on the same
 * bytes by construction.
 */
class PigeonNativeTest {

    @Test
    fun keypairProducesDistinctKeys() {
        val a = PigeonNative.keypair()
        val b = PigeonNative.keypair()
        assertEquals(64, a.size)
        assertEquals(64, b.size)
        // Vanishingly unlikely to collide.
        assertTrue(!a.contentEquals(b), "two fresh keypairs should differ")
    }

    @Test
    fun publicKeyAndInstanceIdComeFromTheCore() {
        val kp = PigeonNative.keypair()
        val priv = kp.copyOfRange(0, 32)
        val pub = kp.copyOfRange(32, 64)
        assertContentEquals(pub, PigeonNative.publicKey(priv))
        val id = PigeonNative.instanceId(pub)
        assertEquals(22, id.length)
        assertTrue(id.all { it.isLetterOrDigit() || it == '-' || it == '_' }, id)
        assertFailsWith<IllegalArgumentException> { PigeonNative.publicKey(ByteArray(31)) }
        assertFailsWith<IllegalArgumentException> { PigeonNative.instanceId(ByteArray(33)) }
    }

    @Test
    fun streamHeaderEmptyName() {
        // Pinned vector: empty-name header is `[0x00]` (single varint zero).
        // Post-T45 the header is symmetric `[uvarint name-len][name]` —
        // no clientTag prefix.
        val hdr = PigeonNative.encodeStreamHeader("")
        assertContentEquals(byteArrayOf(0x00), hdr,
            "empty-name header must be a single zero byte")
    }

    @Test
    fun streamHeaderControl() {
        // Pinned vector: "control" header.
        val hdr = PigeonNative.encodeStreamHeader("control")
        assertContentEquals(
            byteArrayOf(0x07, 'c'.code.toByte(), 'o'.code.toByte(), 'n'.code.toByte(),
                't'.code.toByte(), 'r'.code.toByte(), 'o'.code.toByte(), 'l'.code.toByte()),
            hdr,
        )
    }

    @Test
    fun streamHeaderChat() {
        // Pinned vector: "chat" header — `varint(4) + "chat"`.
        val hdr = PigeonNative.encodeStreamHeader("chat")
        assertContentEquals(
            byteArrayOf(
                0x04,                            // varint(4)
                'c'.code.toByte(), 'h'.code.toByte(),
                'a'.code.toByte(), 't'.code.toByte(),
            ),
            hdr,
        )
    }

    @Test
    fun uvarintEncodesGoFormat() {
        assertContentEquals(byteArrayOf(0x00), PigeonNative.uvarintEncode(0))
        assertContentEquals(byteArrayOf(0x7f), PigeonNative.uvarintEncode(127))
        // Two bytes for 128.
        val v128 = PigeonNative.uvarintEncode(128)
        assertEquals(2, v128.size)
        assertEquals(0x80.toByte(), v128[0])
        assertEquals(0x01.toByte(), v128[1])
    }
}
