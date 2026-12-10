// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package com.marcelocantos.pigeon.crypto

import kotlin.test.Test
import kotlin.test.assertContentEquals
import kotlin.test.assertEquals
import kotlin.test.assertFailsWith
import kotlin.test.assertTrue

/** 🎯T97.13: an [Identity] wipes its private key when closed. */
class IdentityWipeTest {

    // The array the identity holds, read the way a heap dump would see it.
    private fun heldKey(identity: Identity): ByteArray {
        val f = Identity::class.java.getDeclaredField("privateKey")
        f.isAccessible = true
        return f.get(identity) as ByteArray
    }

    @Test
    fun closeZeroesTheHeldKeyAndRefusesItsUse() {
        val identity = Identity.generate()
        val held = heldKey(identity)
        assertTrue(held.any { it != 0.toByte() }, "a fresh key is not all zero")
        val pub = identity.publicKey
        val id = identity.instanceID

        identity.close()

        assertTrue(held.all { it == 0.toByte() }, "close zeroes the array the identity held")
        assertFailsWith<IllegalStateException> { identity.exportPrivateKey() }
        // The public half stays readable, and closing again is harmless.
        assertContentEquals(pub, identity.publicKey)
        assertEquals(id, identity.instanceID)
        identity.close()
    }

    @Test
    fun useBlockClosesIdentity() {
        val identity = Identity.generate()
        val held = heldKey(identity)
        identity.use { assertTrue(it.exportPrivateKey().any { b -> b != 0.toByte() }) }
        assertTrue(held.all { it == 0.toByte() })
    }
}
