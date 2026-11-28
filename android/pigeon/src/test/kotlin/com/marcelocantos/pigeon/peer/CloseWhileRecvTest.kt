// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package com.marcelocantos.pigeon.peer

import com.marcelocantos.pigeon.PigeonException
import java.util.concurrent.CountDownLatch
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit
import kotlin.test.Test
import kotlin.test.assertContentEquals
import kotlin.test.assertFailsWith
import kotlin.test.assertNotNull
import kotlin.test.assertTrue

/**
 * Audit M8: close() on a Stream or its Session while another thread is
 * blocked in recv on that stream must not free native memory under the
 * running call.
 *
 * The sessions run over [MemoryJvmTransport], whose recvOnStream really
 * blocks, so the receiving thread is parked inside the C core's
 * pigeon_stream_recv (holding the stream's receive lock and pointer)
 * when close() runs. The close resets the stream (waking the parked
 * transport read) and the native stream is freed by whichever thread
 * drops the last reference. Half the iterations close after the
 * receiver is parked in the transport; the rest race close against the
 * receiver's entry. The Gradle test JVM runs with -Xcheck:jni and, on
 * macOS, MallocScribble, so a use-after-free reads poisoned memory.
 */
class CloseWhileRecvTest {

    @Test
    fun closeWhileRecvIsBlockedNeverFreesUnderTheCall() {
        val pool = Executors.newSingleThreadExecutor()
        try {
            repeat(ITERATIONS) { i ->
                val (tA, tB) = MemoryJvmTransport.pair()
                val (a, b) = Session.handshakePair(tA, tB)
                try {
                    val aChat = a.openStreamBlocking("chat")
                    val bChat = assertNotNull(b.acceptStreamBlocking())
                    // The stream works before the close.
                    aChat.sendBlocking(byteArrayOf(i.toByte()))
                    assertContentEquals(byteArrayOf(i.toByte()), bChat.recvBlocking())

                    val parked = CountDownLatch(1)
                    tB.onRecvBlocking = { parked.countDown() }
                    val recv = pool.submit<Throwable?> {
                        try { bChat.recvBlocking(); null } catch (t: Throwable) { t }
                    }
                    val waitForPark = i % 4 < 2
                    if (waitForPark) check(parked.await(5, TimeUnit.SECONDS)) { "iteration $i: recv never parked" }
                    // Even iterations close the stream; odd ones close the
                    // session, which must close the stream first.
                    if (i % 2 == 0) bChat.close() else b.close()

                    val err = recv.get(5, TimeUnit.SECONDS)
                    assertTrue(
                        (err is PigeonException && err.code == PigeonException.RESET) ||
                            (!waitForPark && err is IllegalStateException),
                        "iteration $i: recv ended with $err",
                    )
                    // Closed means closed: no call reaches native code again.
                    assertFailsWith<IllegalStateException> { bChat.recvBlocking() }
                    if (i % 2 == 1) assertFailsWith<IllegalStateException> { b.openStreamBlocking("late") }
                    aChat.close()
                } finally {
                    a.close()
                    b.close()
                    tA.close()
                    tB.close()
                }
            }
        } finally {
            pool.shutdownNow()
        }
    }

    @Test
    fun sessionCloseClosesItsChildren() {
        val (tA, tB) = MemoryJvmTransport.pair()
        val (a, b) = Session.handshakePair(tA, tB)
        try {
            val s1 = b.openStreamBlocking("one")
            val s2 = b.openStreamBlocking("two")
            b.close()
            assertFailsWith<IllegalStateException> { s1.sendBlocking(byteArrayOf(1)) }
            assertFailsWith<IllegalStateException> { s2.recvBlocking() }
            s1.close() // idempotent after the session closed it
        } finally {
            a.close()
            b.close()
            tA.close()
            tB.close()
        }
    }

    private companion object {
        const val ITERATIONS = 1000
    }
}
