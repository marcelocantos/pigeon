// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package com.marcelocantos.pigeon.peer

import kotlin.test.Test
import kotlin.test.assertContentEquals
import kotlin.test.assertEquals
import kotlin.test.assertNotNull
import kotlin.test.assertNull

/**
 * Exercise the JVM-callback transport (T36) end-to-end through the
 * JNI bridge. Two Kotlin transports are paired in-memory; libpigeon
 * drives both sessions through them, applying all AEAD / wire framing
 * on the C side while the byte pipes themselves live entirely in
 * Kotlin code.
 *
 * Symmetric with [SessionLoopbackTest] (C-side loopback) — same
 * round-trips, same wire bytes, exercised through the opposite
 * direction of the C ↔ JVM boundary.
 */
class JniTransportLoopbackTest {

    @Test
    fun streamRoundTripChat() {
        val (tA, tB) = MemoryJvmTransport.pair()
        val (a, b) = Session.handshakePair(tA, tB)
        try {
            // A opens "chat"; B accepts the new inbound stream. The C
            // side wrote the unencrypted name-binding header through
            // tA.sendOnStream, the peer reads it via tB.recvOnStream
            // — both calls thunk through the JNI bridge under the
            // hood of openStream / acceptStreamBlocking.
            val aChat = a.openStreamBlocking("chat")
            val bChat = b.acceptStreamBlocking()
            assertNotNull(bChat, "B should accept the new stream")
            assertEquals("chat", bChat.name)

            // A → B
            aChat.sendBlocking("hello".toByteArray())
            assertContentEquals("hello".toByteArray(), bChat.recvBlocking())

            // B → A
            bChat.sendBlocking("world".toByteArray())
            assertContentEquals("world".toByteArray(), aChat.recvBlocking())

            aChat.close()
            bChat.close()
        } finally {
            a.close()
            b.close()
            tA.close()
            tB.close()
        }
    }

    @Test
    fun emptyAcceptReturnsNull() {
        val (tA, tB) = MemoryJvmTransport.pair()
        val (a, b) = Session.handshakePair(tA, tB)
        try {
            // Nothing opened — acceptStreamBlocking sees the empty
            // accept-queue and returns 0 from acceptStream(), which
            // the Kotlin wrapper translates to null.
            assertNull(b.acceptStreamBlocking())
        } finally {
            a.close()
            b.close()
            tA.close()
            tB.close()
        }
    }

    @Test
    fun datagramRoundTripPing() {
        val chans = listOf(
            DatagramChannelDef("ping", 1L),
            DatagramChannelDef("metric", 2L),
        )
        val (tA, tB) = MemoryJvmTransport.pair()
        // Post-T45 sessions are symmetric — each rides its own end-to-end
        // connection, so there is no backend / client tag to set.
        val (a, b) = Session.handshakePair(tA, tB, datagramChannels = chans)
        try {
            val aPing = a.getDatagram("ping")
            val bPing = b.getDatagram("ping")
            try {
                aPing.sendBlocking("p1".toByteArray())
                assertContentEquals("p1".toByteArray(), bPing.recvBlocking())

                bPing.sendBlocking("p2".toByteArray())
                assertContentEquals("p2".toByteArray(), aPing.recvBlocking())
            } finally {
                aPing.close()
                bPing.close()
            }
        } finally {
            a.close()
            b.close()
            tA.close()
            tB.close()
        }
    }

    @Test
    fun multipleStreamsRoundTrip() {
        val (tA, tB) = MemoryJvmTransport.pair()
        val (a, b) = Session.handshakePair(tA, tB)
        try {
            // Open three independent streams, accept each, and round-
            // trip a tagged payload through each. Exercises the
            // open / accept / send / recv vtable slots multiple times
            // and confirms libpigeon dispatches per-stream correctly.
            val outs = listOf("control", "data", "diagnostics").map { name ->
                val ao = a.openStreamBlocking(name)
                val bi = b.acceptStreamBlocking()
                assertNotNull(bi, "B should accept $name")
                assertEquals(name, bi.name)
                ao to bi
            }

            for ((ao, bi) in outs) {
                val payload = "from-${bi.name}".toByteArray()
                ao.sendBlocking(payload)
                assertContentEquals(payload, bi.recvBlocking())
            }
            for ((ao, bi) in outs) {
                ao.close()
                bi.close()
            }
        } finally {
            a.close()
            b.close()
            tA.close()
            tB.close()
        }
    }
}
