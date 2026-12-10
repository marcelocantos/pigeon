// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// PigeonSession.close and PigeonStream.recv / PigeonDatagram.recv all go
// through one BigStackWorker. A job that blocks inside that worker keeps
// every later job, including close, queued. This is that scheduling, with
// a semaphore standing in for a post-handshake recv (the C loopback never
// blocks, so the package tests cannot show it).
//
//   swift test --package-path docs/audit/regression-2026-12/close-behind-recv
//
// Fails while close cannot start until the blocked job returns.

import PigeonCore
import XCTest

private final class Flag: @unchecked Sendable {
    private let lock = NSLock()
    private var value = false
    func set() {
        lock.lock()
        value = true
        lock.unlock()
    }
    func get() -> Bool {
        lock.lock()
        defer { lock.unlock() }
        return value
    }
}

final class CloseBehindRecvTests: XCTestCase {
    func testCloseStartsWhileAJobIsBlocked() async {
        let worker = BigStackWorker()
        let entered = DispatchSemaphore(value: 0)
        let release = DispatchSemaphore(value: 0)
        let started = Flag()

        let blocked = Task {
            await worker.run {
                entered.signal()
                release.wait()
            }
        }
        await Task.detached { entered.wait() }.value
        let close = Task {
            await worker.run {
                started.set()
            }
        }
        try? await Task.sleep(nanoseconds: 300_000_000)
        let closeStarted = started.get()
        release.signal()
        _ = await blocked.value
        _ = await close.value
        XCTAssertTrue(closeStarted,
                      "close stayed queued behind the blocked worker job")
    }
}
