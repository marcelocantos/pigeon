// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package com.marcelocantos.pigeon

/**
 * A failure reported by the C core. [code] is the core's `PIGEON_ERR_*`
 * value (pigeon.h); the constants below name the ones callers act on.
 * Thrown by the JNI layer.
 */
class PigeonException(message: String, val code: Int) : RuntimeException(message) {
    companion object {
        const val ERR = -1
        const val WRONG_CHANNEL = -2
        /** The peer closed its direction with a verified close record. */
        const val EOF = -3
        /** The stream ended without a close record. */
        const val TRUNCATED = -4
        /** The stream was reset (including by a local close while a call was in flight). */
        const val RESET = -5
        const val AUTH = -6
        const val PROTOCOL = -7
        const val EXHAUSTED = -8
        const val ABORTED = -9
        const val NAME = -10
        const val TOO_LARGE = -11
        const val HANDSHAKE = -12
        const val SESSION_LOST = -13
        /** Pairing: a verdict was reject; nothing is stored. */
        const val REJECTED = -14
        const val TOKEN_EXPIRED = -15
        const val TOKEN_USED = -16
        const val MALFORMED = -17
        const val STATE = -18
        /** Session handshake: the responder has no pairing record for this device. */
        const val UNKNOWN_PEER = -19
        /** The handshake deadline (10 s, docs/protocol-v2.md section 14) passed; the connection was aborted. */
        const val TIMEOUT = -20
    }
}
