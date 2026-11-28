// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
package com.marcelocantos.pigeon.jni

import org.junit.jupiter.api.Assertions.assertEquals
import org.junit.jupiter.api.Assertions.assertThrows
import org.junit.jupiter.api.Assertions.assertTrue
import org.junit.jupiter.api.Test

/** JNI boundary checks that fail before any network dial. */
class NativeConnectionContractTest {
    @Test fun pairingPipeNeedsALiveConnectConnection() {
        // There is no key-less session: pairing uses a pairing pipe,
        // which only a CONNECT connection can provide.
        assertThrows(IllegalArgumentException::class.java) {
            PigeonNative.connectionPairingPipe(0)
        }
        PigeonNative.pairingPipeFree(0)
    }

    @Test fun connectTokenIsRejectedRatherThanIgnored() {
        val error = assertThrows(IllegalArgumentException::class.java) {
            PigeonNative.connectionOpen("localhost", "4433", "peer", 0,
                "secret", true, null, 100, null, null)
        }
        assertTrue(error.message!!.contains("token"))
    }

    @Test fun badConfigurationAndNullHandlesFailBeforeDial() {
        assertThrows(IllegalArgumentException::class.java) {
            PigeonNative.connectionOpen("localhost", "4433", "peer", 3,
                null, true, null, 100, null, null)
        }
        assertThrows(IllegalArgumentException::class.java) {
            PigeonNative.pairingPipeSend(0, ByteArray(1))
        }
        assertThrows(IllegalArgumentException::class.java) {
            PigeonNative.pairingPipeRecv(0)
        }
        PigeonNative.connectionClose(0)
    }
}
