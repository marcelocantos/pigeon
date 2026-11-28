// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package com.marcelocantos.pigeon.peer

/**
 * The lifetime guard of one native handle (audit M8).
 *
 * A reference count: the owner's reference (dropped by [close]), one per
 * native call in flight ([use]) and one per live child (a stream or
 * datagram of a session, the session of a connection). [free] runs
 * exactly once, on whichever thread drops the last reference, so native
 * memory is never freed while a call is inside it or while a child still
 * points into it. A freed child drops its reference on the parent.
 *
 * [close] refuses every later call and child at once. It does not wait:
 * a call that is parked in a transport keeps the handle alive until it
 * returns, and the owner unblocks it first (a stream reset, or a
 * connection shutdown) — see [Stream.close] and [Session.close].
 */
internal class NativeRef(
    private val what: String,
    private val parent: NativeRef?,
    private val free: () -> Unit,
) {
    private val lock = Any()
    private var refs = 1
    private var closed = false

    init {
        parent?.acquire()
    }

    /** True once [close] has run. */
    val isClosed: Boolean get() = synchronized(lock) { closed }

    /** True while a call is in flight or a child is alive (the owner's reference aside). */
    val busy: Boolean get() = synchronized(lock) { refs > (if (closed) 0 else 1) }

    private fun acquire() = synchronized(lock) {
        check(!closed) { "$what closed" }
        refs++
    }

    private fun release() {
        val last = synchronized(lock) {
            check(refs > 0) { "$what over-released" }
            --refs == 0
        }
        if (last) {
            try { free() } finally { parent?.release() }
        }
    }

    /** Run a native call that holds a reference for its whole duration. */
    fun <T> use(block: () -> T): T {
        acquire()
        try { return block() } finally { release() }
    }

    /**
     * Refuse new calls and children, run [beforeRelease] (with whether
     * anything still holds the handle), then drop the owner's reference.
     * Returns false if already closed. [beforeRelease] runs while the
     * owner's reference is still held, so it may call into the handle.
     */
    fun close(beforeRelease: (busy: Boolean) -> Unit = {}): Boolean {
        val busy = synchronized(lock) {
            if (closed) return false
            closed = true
            refs > 1
        }
        try { beforeRelease(busy) } finally { release() }
        return true
    }
}
