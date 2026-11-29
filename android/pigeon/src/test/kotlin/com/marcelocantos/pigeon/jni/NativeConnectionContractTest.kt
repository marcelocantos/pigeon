// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
package com.marcelocantos.pigeon.jni

import com.marcelocantos.pigeon.PigeonException
import org.junit.jupiter.api.Assertions.assertEquals
import org.junit.jupiter.api.Assertions.assertThrows
import org.junit.jupiter.api.Assertions.assertTrue
import org.junit.jupiter.api.Test

/** JNI boundary checks that fail before any network dial. */
class NativeConnectionContractTest {
    @Test fun pairingAndSessionHandshakeNeedALiveConnectConnection() {
        // No ceremony or session without a CONNECT connection's primary stream.
        assertThrows(IllegalArgumentException::class.java) {
            PigeonNative.pairingInitiatorNew(0, 0, ByteArray(32))
        }
        assertThrows(IllegalArgumentException::class.java) {
            PigeonNative.sessionConnect(0, ByteArray(32), ByteArray(124), null, null, null)
        }
        PigeonNative.pairingFree(0)
        PigeonNative.tokenFree(0)
        PigeonNative.connectionShutdown(0)
    }

    @Test fun connectTokenIsRejectedRatherThanIgnored() {
        val error = assertThrows(IllegalArgumentException::class.java) {
            PigeonNative.connectionOpen("localhost", "4433", "peer", 0,
                "secret", false, null, null, 100, null, null)
        }
        assertTrue(error.message!!.contains("token"))
    }

    @Test fun badConfigurationAndNullArgumentsFailBeforeDial() {
        assertThrows(IllegalArgumentException::class.java) {
            PigeonNative.connectionOpen("localhost", "4433", "peer", 3,
                null, false, null, null, 100, null, null)
        }
        assertThrows(IllegalArgumentException::class.java) {
            PigeonNative.connectionOpen("localhost", "4433", "peer", 1,
                null, false, null, null, 100, ByteArray(31), null)
        }
        assertThrows(IllegalArgumentException::class.java) { PigeonNative.streamRecv(0) }
        assertThrows(IllegalArgumentException::class.java) { PigeonNative.tokenRoute(0) }
        PigeonNative.connectionClose(0)
    }

    @Test fun malformedTokensAndRecordsFailInTheCore() {
        for (bad in listOf(ByteArray(0), "!!!!".toByteArray(), ByteArray(600) { 'A'.code.toByte() })) {
            val e = assertThrows(PigeonException::class.java) { PigeonNative.tokenDecode(bad) }
            assertEquals(PigeonException.MALFORMED, e.code)
        }
        val e = assertThrows(PigeonException::class.java) { PigeonNative.recordInspect(ByteArray(124)) }
        assertEquals(PigeonException.MALFORMED, e.code)
    }
}
