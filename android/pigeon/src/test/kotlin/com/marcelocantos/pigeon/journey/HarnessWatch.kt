// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package com.marcelocantos.pigeon.journey

import java.nio.file.Files
import java.nio.file.Path
import java.util.Optional
import kotlin.concurrent.thread

/**
 * Ends this JVM (the Gradle test worker) when the harness that started
 * the run is gone or its run directory has been removed (🎯T100). The
 * Gradle build then fails and ends too. The harness kills its clients
 * when it ends, and its watchdog does when the harness itself is killed;
 * this is what is left when neither ran. internal/proctree sets
 * PIGEON_HARNESS_PID.
 */
internal object HarnessWatch {
    private const val POLL_MS = 1000L

    /** The exit status of a client that ended because its harness was gone. */
    private const val HARNESS_GONE_EXIT = 3

    // By reflection: the unit tests compile against android.jar, which
    // has no ProcessHandle; the JVM that runs them does.
    private fun alive(pid: Long): Boolean {
        val handle = Class.forName("java.lang.ProcessHandle")
        val found = handle.getMethod("of", Long::class.javaPrimitiveType).invoke(null, pid) as Optional<*>
        return found.isPresent && handle.getMethod("isAlive").invoke(found.get()) as Boolean
    }

    fun start(dir: Path) {
        val pid = System.getenv("PIGEON_HARNESS_PID")?.toLongOrNull() ?: 0L
        thread(isDaemon = true, name = "harness-watch") {
            while (true) {
                val why = when {
                    pid > 1 && !alive(pid) ->
                        "the harness (pid $pid) is gone"
                    !Files.exists(dir) -> "the run directory $dir is gone"
                    else -> null
                }
                if (why != null) {
                    System.err.println("ERROR $why")
                    // halt: a shutdown hook or a blocked native call must
                    // not keep the worker alive.
                    Runtime.getRuntime().halt(HARNESS_GONE_EXIT)
                }
                Thread.sleep(POLL_MS)
            }
        }
    }
}
