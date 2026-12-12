// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// tamper-client-swift is the Swift SDK in the tamper harness
// (c/test/csdke2e, 🎯T97.4). Two modes:
//
//   tamper-client-swift <dir> init     make the identity, write <dir>/pub
//   tamper-client-swift <dir> run <i>  run tampered session i
//
// The harness mints the pairing records (the ceremony is run against the
// Go and C initiators): it writes <dir>/record, sets the tamper relay's
// plan, then starts one process per session. The workload is the one of
// tamper_workload_test.go (two streams and two datagram channels each way,
// a barrier stream, a close); the log (<dir>/log.<i>, tab-separated kind,
// channel, payload) is appended as it goes, so a process the harness has to
// kill still leaves what happened.
//
// The Swift SDK has no receive deadline, and every call of a session runs
// on one worker thread: a receive that never completes wedges the session.
// So a wait that times out ends the run (the harness reads the log as
// far as it got), and datagrams are received a fixed number of times
// (<dir>/dgrecv.<i>, a count the harness knows for the tamper) instead of
// until quiet.

import CPigeon
import Foundation
import Pigeon

let msgs = 8
let dgs = 48
let streams = ["s1", "s2"]
let channels = ["d1", "d2"]
let barrier = "sync"

func fail(_ message: String) -> Never {
    FileHandle.standardError.write(Data("ERROR \(message)\n".utf8))
    exit(1)
}

guard CommandLine.arguments.count >= 3 else { fail("usage: tamper-client-swift <dir> init | run <i>") }
let dir = URL(fileURLWithPath: CommandLine.arguments[1], isDirectory: true)

// The client ends when the harness that started it is gone or its run
// directory has been removed (🎯T100). The harness kills its clients when
// it ends, and its watchdog does when the harness itself is killed; this
// is what is left when neither ran. internal/proctree sets
// PIGEON_HARNESS_PID.
let harnessGoneExit: Int32 = 3
let harnessPID = pid_t(ProcessInfo.processInfo.environment["PIGEON_HARNESS_PID"] ?? "") ?? 0
Thread.detachNewThread {
    while true {
        var why = ""
        if harnessPID > 1 && kill(harnessPID, 0) != 0 && errno == ESRCH {
            why = "the harness (pid \(harnessPID)) is gone"
        } else if !FileManager.default.fileExists(atPath: dir.path) {
            why = "the run directory \(dir.path) is gone"
        }
        if !why.isEmpty {
            FileHandle.standardError.write(Data("ERROR \(why)\n".utf8))
            exit(harnessGoneExit)
        }
        Thread.sleep(forTimeInterval: 1)
    }
}
let mode = CommandLine.arguments[2]

func filler(_ n: Int, _ seed: Int) -> String {
    String((0..<n).map { Character(UnicodeScalar(UInt8(97 + ($0 * 7 + seed) % 26))) })
}
func streamPayload(_ sender: String, _ stream: String, _ j: Int) -> String {
    "\(sender)|\(stream)|\(j)|\(filler(20 + (j * 53) % 600, j))"
}
func dgPayload(_ sender: String, _ ch: String, _ j: Int) -> String {
    "\(sender)|\(ch)|\(j)|\(filler(20 + (j % 30) * 8, j))"
}

// The log: appended and flushed per line.
var logHandle: FileHandle? = nil
func log(_ kind: String, _ ch: String, _ payload: String) {
    guard let h = logHandle else { return }
    h.write(Data("\(kind)\t\(ch)\t\(payload)\n".utf8))
    try? h.synchronize()
}

func writeFile(_ name: String, _ text: String) {
    let url = dir.appendingPathComponent(name)
    let tmp = dir.appendingPathComponent(name + ".tmp")
    FileManager.default.createFile(atPath: tmp.path, contents: Data(text.utf8), attributes: [.posixPermissions: 0o600])
    _ = try? FileManager.default.replaceItemAt(url, withItemAt: tmp)
}

// rcKind names a libpigeon status in the words of the Go harness.
func rcKind(_ rc: Int32) -> String {
    switch rc {
    case PIGEON_ERR_TRUNCATED: return "truncated"
    case PIGEON_ERR_RESET: return "reset"
    case PIGEON_ERR_AUTH: return "auth"
    case PIGEON_ERR_PROTOCOL: return "protocol"
    case PIGEON_ERR_ABORTED: return "aborted"
    case PIGEON_ERR_SESSION_LOST: return "lost"
    case PIGEON_ERR_HANDSHAKE: return "handshake"
    case PIGEON_ERR_TIMEOUT: return "timeout"
    case PIGEON_ERR_UNKNOWN_PEER: return "unknown-peer"
    case PIGEON_ERR_EOF: return "eof"
    default: return "other:rc\(rc)"
    }
}

func kind(_ e: Error) -> String {
    if let e = e as? PigeonSessionError {
        switch e {
        case .endOfStream: return "eof"
        case .truncated: return "truncated"
        case .streamRecv(let rc), .streamSend(let rc), .streamClose(let rc), .datagramSend(let rc),
             .datagramRecv(let rc), .openStream(let rc), .acceptStream(let rc), .connectFailed(let rc),
             .sessionInit(let rc):
            return rcKind(rc)
        case .close(let rc):
            // PIGEON_ERR from closing a connection the peer already ended.
            return rc == PIGEON_ERR ? "lost" : rcKind(rc)
        case .unknownPeer: return "unknown-peer"
        default: return "other:\(e)"
        }
    }
    return "other:\(e)".replacingOccurrences(of: "\t", with: " ").replacingOccurrences(of: "\n", with: " ")
}

// within runs op and gives up after seconds. The call it abandons keeps
// the session's worker thread busy: the caller stops the run when this
// returns nil.
func within<T: Sendable>(_ seconds: Double, _ op: @escaping @Sendable () async throws -> T) async -> Result<T, Error>? {
    await withCheckedContinuation { (cont: CheckedContinuation<Result<T, Error>?, Never>) in
        let lock = NSLock()
        var done = false
        func finish(_ r: Result<T, Error>?) {
            lock.lock()
            let first = !done
            done = true
            lock.unlock()
            if first { cont.resume(returning: r) }
        }
        Task { finish(await Result { try await op() }) }
        Task {
            try? await Task.sleep(nanoseconds: UInt64(seconds * 1e9))
            finish(nil)
        }
    }
}

/// The session of the scenario being run, for stuck to close.
nonisolated(unsafe) var liveSession: PigeonSession?

/// The client gave up waiting (a receive has no deadline of its own here, so
/// every wait is bounded by `within`). It logs that it did, so the verdict
/// sees a client that was left waiting, and then closes its session for the
/// peer's sake: a responder that is still waiting for streams that never
/// came (a reset can discard a stream's first frame, and the responder then
/// waits out its accept budget, longer than any wait here) would otherwise
/// never see this side end, and report a session that never closed.
/// How long this client waits for something the peer produces. The responder
/// spends up to its own budgets before it does (the harness's workloadBudget:
/// 12 s to accept a stream that may never come, 12 s to read the streams),
/// so a wait for the peer must outlast that and a margin for a loaded
/// machine: it was 8 s, shorter than the responder's accept, and a client
/// that gave up first made the run fail for that alone.
let peerWaitSeconds = 20.0

func stuck(_ what: String) -> Never {
    log("END", what, "timeout")
    log("SESSION", "", "still-open")
    if let s = liveSession {
        let closed = DispatchSemaphore(value: 0)
        Task { _ = try? await s.close(); closed.signal() }
        _ = closed.wait(timeout: .now() + 3)
    }
    exit(0)
}

func runInit() throws {
    let store = FileCredentialStore(url: dir.appendingPathComponent("pairing.json"))
    let identity = try PigeonIdentity.loadOrCreate(in: store)
    writeFile("pub", identity.publicKey.map { String(format: "%02x", $0) }.joined() + "\n")
}

func runScenario(_ i: Int) async throws {
    FileManager.default.createFile(atPath: dir.appendingPathComponent("log.\(i)").path, contents: nil)
    logHandle = try FileHandle(forWritingTo: dir.appendingPathComponent("log.\(i)"))
    defer { writeFile("done.\(i)", "done\n") }
    let dgRecv = Int((try? String(contentsOf: dir.appendingPathComponent("dgrecv.\(i)"), encoding: .utf8))?
        .trimmingCharacters(in: .whitespacesAndNewlines) ?? "0") ?? 0

    let store = FileCredentialStore(url: dir.appendingPathComponent("pairing.json"))
    let identity = try PigeonIdentity.loadOrCreate(in: store)
    let record = PairingRecord(encoded: try Data(contentsOf: dir.appendingPathComponent("record")))
    let tls = RelayTLS(caCertFile: dir.appendingPathComponent("relay-ca.pem").path)
    let defs = [DatagramChannelDef(name: "d1", channelID: 1), DatagramChannelDef(name: "d2", channelID: 2)]

    let session: PigeonSession
    do {
        session = try await PigeonSession.connect(record: record, identity: identity, datagramChannels: defs,
                                                  tls: tls, timeoutMs: 15_000)
    } catch {
        log("CONNECT", "", kind(error))
        return
    }
    log("CONNECT", "", "ok")
    liveSession = session
    let me = "c"

    // A: the streams and the barrier.
    var open: [String: PigeonStream] = [:]
    for name in streams + [barrier] {
        guard let r = await within(5, { try await session.openStream(name: name) }) else { stuck(name) }
        switch r {
        case .success(let st): open[name] = st
        case .failure(let e): log("END", name, "open:\(kind(e))")
        }
    }

    // B: the messages, interleaved, then each stream's close.
    var sendOK = Set(streams.filter { open[$0] != nil })
    for j in 0..<msgs {
        for name in streams {
            guard let st = open[name], sendOK.contains(name) else { continue }
            let pl = streamPayload(me, name, j)
            log("SEND", name, pl)
            guard let r = await within(5, { try await st.send(Data(pl.utf8)) }) else { stuck(name) }
            if case .failure(let e) = r {
                log("SENDERR", name, kind(e))
                sendOK.remove(name)
            }
        }
    }
    for name in streams {
        guard let st = open[name], sendOK.contains(name) else { continue }
        do {
            try st.closeWrite()
            log("SENDCLOSE", name, "")
        } catch {
            log("SENDERR", name, "close:\(kind(error))")
        }
    }

    // C: the datagrams, paced. When the harness says the peer's datagrams
    // all arrive (<dir>/dgrecv.<i> is not 0), each round receives two
    // parts as it sends two: a receive has no deadline and the transport
    // queues 16, so it must drain as they arrive and cannot wait for
    // more than the peer sends. A C-core receive returns a part, or nil
    // for a datagram of the other channel, which it consumes.
    var dgChan: [String: PigeonDatagram] = [:]
    for ch in channels { dgChan[ch] = try session.datagram(named: ch) }
    var receiving = dgRecv > 0
    for j in 0..<dgs {
        for ch in channels {
            let pl = dgPayload(me, ch, j)
            log("DGSEND", ch, pl)
            guard let r = await within(5, { try await dgChan[ch]!.send(Data(pl.utf8)) }) else { stuck(ch) }
            if case .failure(let e) = r { log("SENDERR", ch, "dg:\(kind(e))") }
        }
        // Only the first rounds are received: a receive that never returns
        // (the peer's queue lost a datagram) would end the run.
        for ch in channels where receiving && j < 12 {
            guard let r = await within(peerWaitSeconds, { try await dgChan[ch]!.recv() }) else { stuck(ch) }
            switch r {
            case .success(let p):
                if let p { log("DGRECV", ch, String(decoding: p.payload, as: UTF8.self)) }
            case .failure: receiving = false
            }
        }
        try? await Task.sleep(nanoseconds: 6_000_000)
    }

    // D: every stream to its end.
    for name in streams {
        guard let st = open[name] else { continue }
        reading: while true {
            guard let r = await within(peerWaitSeconds, { try await st.recv() }) else { stuck(name) }
            switch r {
            case .success(let b): log("RECV", name, String(decoding: b, as: UTF8.self))
            case .failure(let e):
                log("END", name, kind(e))
                if case PigeonSessionError.endOfStream = e {
                    // Bytes after the close record abort the session, but only a read looks.
                    if let r2 = await within(3, { try await st.recv() }) {
                        switch r2 {
                        case .success(let b): log("RECV", name, String(decoding: b, as: UTF8.self))
                        case .failure(let e2): log("AFTER", name, kind(e2))
                        }
                    } else { stuck(name) }
                }
                break reading
            }
        }
    }

    // The barrier: the responder says "done" once it has read everything.
    if let st = open[barrier] {
        guard let r = await within(peerWaitSeconds, { try await st.recv() }) else { stuck(barrier) }
        switch r {
        case .success(let b): log("RECV", barrier, String(decoding: b, as: UTF8.self))
        case .failure(let e): log("END", barrier, kind(e))
        }
    }

    // F: the session's end. close() sends the close record; the Swift SDK
    // cannot wait for the peer's with a deadline, so the end is this side's.
    if let r = await within(5, { try await session.close() }) {
        switch r {
        case .success: log("SESSION", "", "local-closed")
        case .failure(let e): log("SESSION", "", kind(e))
        }
    } else {
        log("SESSION", "", "still-open")
    }
}

let done = DispatchSemaphore(value: 0)
Task {
    do {
        switch mode {
        case "init": try runInit()
        case "run":
            guard CommandLine.arguments.count == 4, let i = Int(CommandLine.arguments[3]) else { fail("usage: run <i>") }
            try await runScenario(i)
        default: fail("unknown mode \(mode)")
        }
    } catch {
        fail("\(error)")
    }
    done.signal()
}
done.wait()
exit(0)
