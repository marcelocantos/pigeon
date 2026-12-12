// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// journey-client-swift is the Swift SDK's journey client
// (cmd/pigeon-journey, 🎯T73.13). Usage: journey-client-swift <dir>.
// <dir>/token holds the pairing token; the client writes <dir>/code,
// waits for <dir>/ready, and writes <dir>/result (the contract in
// cmd/pigeon-journey/main.go). Every handshake and record runs in the C
// core through CPigeon.

import Foundation
import Pigeon

let sdk = "swift"

func fail(_ message: String) -> Never {
    FileHandle.standardError.write(Data("ERROR \(message)\n".utf8))
    exit(1)
}

guard CommandLine.arguments.count == 2 else { fail("usage: journey-client-swift <dir>") }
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

func writeSecret(_ name: String, _ text: String) throws {
    let url = dir.appendingPathComponent(name)
    let tmp = dir.appendingPathComponent(name + ".tmp")
    FileManager.default.createFile(atPath: tmp.path, contents: Data(text.utf8),
                                   attributes: [.posixPermissions: 0o600])
    _ = try FileManager.default.replaceItemAt(url, withItemAt: tmp)
}

func waitFile(_ name: String, seconds: Double) async throws {
    let path = dir.appendingPathComponent(name).path
    let end = Date().addingTimeInterval(seconds)
    while !FileManager.default.fileExists(atPath: path) {
        if Date() > end { fail("no \(name) within \(seconds) s") }
        try await Task.sleep(nanoseconds: 100_000_000)
    }
}

func run() async throws {
    let store = FileCredentialStore(url: dir.appendingPathComponent("pairing.json"))
    let channels = [DatagramChannelDef(name: "dg", channelID: 1)]
    let token = try String(contentsOf: dir.appendingPathComponent("token"), encoding: .utf8)
        .trimmingCharacters(in: .whitespacesAndNewlines)
    // The journey's relay CA, trusted explicitly: verification stays on.
    let tls = RelayTLS(caCertFile: dir.appendingPathComponent("relay-ca.pem").path)

    // Pair, store, and drop everything.
    let code: String
    do {
        let identity = try PigeonIdentity.loadOrCreate(in: store)
        let pairing = try await PigeonPairing.initiate(token: token, identity: identity, tls: tls)
        code = try pairing.code()
        try writeSecret("code", code)
        let record = try await pairing.confirm()
        try store.save(PairingArtifact(record: record))
    }

    try await waitFile("ready", seconds: 180)

    // Reconnect from what the store holds.
    let identity = try PigeonIdentity(stored: try store.loadIdentity())
    let session = try await PigeonSession.connect(
        record: try store.load().record, identity: identity, datagramChannels: channels, tls: tls)

    let stream = try await session.openStream(name: "echo")
    try await stream.send(Data("up from \(sdk)".utf8))
    let reply = String(decoding: try await stream.recv(), as: UTF8.self)
    guard reply == "down to \(sdk)" else { fail("stream reply \(reply)") }
    do {
        _ = try await stream.recv()
        fail("stream: expected the backend's close record")
    } catch PigeonSessionError.endOfStream {
    }

    // Datagrams are unreliable: resend until the reply arrives.
    let dg = try session.datagram(named: "dg")
    var got: Data? = nil
    for _ in 0..<5 where got == nil {
        try await dg.send(Data("dg up from \(sdk)".utf8))
        got = (try? await dg.recv())??.payload
    }
    guard let got, String(decoding: got, as: UTF8.self) == "dg down to \(sdk)" else {
        fail("no datagram reply")
    }

    try stream.close()
    try await session.close()
    // The Go backend answers a close record with its own.
    try await session.awaitClose()
    let line = "JOURNEY-RESULT sdk=\(sdk) code=\(code) peer=\(session.peerInstanceID) stream=ok datagram=ok close=ok"
    print(line)
    try writeSecret("result", line + "\n")
}

let done = DispatchSemaphore(value: 0)
Task {
    do {
        try await run()
    } catch {
        fail("\(error)")
    }
    done.signal()
}
done.wait()
