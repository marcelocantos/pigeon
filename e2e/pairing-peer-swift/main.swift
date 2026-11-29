// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// pairing-peer-swift is the Swift client of the Go cross-language test
// (pairing/cross_swift_test.go). Against a Go backend on a local relay it
//
//   1. pairs as the initiator (protocol v2, the C core's Noise_IKpsk2
//      "pair" handshake) with the token the Go responder minted,
//      auto-confirming the code;
//   2. stores its identity and the record in a FileCredentialStore and
//      disconnects;
//   3. waits for "READY" on stdin (the Go backend has registered);
//   4. reloads both from the store, reconnects with the session
//      handshake, sends a stream message and reads the reply, then sends a
//      datagram and reads one back; and closes the session.
//
// Progress lines go to stdout, one per step, for the Go side to check:
//
//   IDENTITY <own instance ID>
//   CODE <6-digit code>
//   PAIRED <peer instance ID>
//   STREAM <reply>
//   DGRAM <payload>
//   DONE
//
// Errors go to stderr as "ERROR <description>" with exit status 1.
//
// Usage:
//   pairing-peer-swift --token=<token text> --store=<directory>

import Foundation
import Pigeon

func emit(_ line: String) {
    FileHandle.standardOutput.write(Data((line + "\n").utf8))
}

func fail(_ message: String) -> Never {
    FileHandle.standardError.write(Data("ERROR \(message)\n".utf8))
    exit(1)
}

func cliArg(_ name: String) -> String {
    let prefix = "--\(name)="
    guard let a = CommandLine.arguments.first(where: { $0.hasPrefix(prefix) }) else {
        FileHandle.standardError.write(Data("missing \(prefix)<value>\n".utf8))
        exit(2)
    }
    return String(a.dropFirst(prefix.count))
}

let tokenText = cliArg("token")
let storeDir = URL(fileURLWithPath: cliArg("store"), isDirectory: true)
// --ca=<PEM file>: the relay's certificate, trusted explicitly (🎯T72.2);
// without it the system's roots apply.
let relayTLS = RelayTLS(caCertFile: CommandLine.arguments
    .first(where: { $0.hasPrefix("--ca=") }).map { String($0.dropFirst("--ca=".count)) })
let datagramChannels = [DatagramChannelDef(name: "dg", channelID: 1)]

func run() async throws {
    let store = FileCredentialStore(url: storeDir.appendingPathComponent("pairing.json"))

    // 1-2. Pair, store, disconnect.
    do {
        let identity = try PigeonIdentity.loadOrCreate(in: store)
        emit("IDENTITY \(identity.instanceID)")
        let pairing = try await PigeonPairing.initiate(token: tokenText, identity: identity, tls: relayTLS)
        emit("CODE \(try pairing.code())")
        let record = try await pairing.confirm()
        try store.save(PairingArtifact(record: record))
        emit("PAIRED \(try identity.peer(of: record).peerInstanceID)")
    }

    // 3. Wait for the Go backend.
    guard let line = readLine(), line == "READY" else { fail("expected READY on stdin") }

    // 4. Reconnect from what the store holds.
    let identity = try PigeonIdentity(stored: try store.loadIdentity())
    let artifact = try store.load()
    let session = try await PigeonSession.connect(
        record: artifact.record, identity: identity, datagramChannels: datagramChannels, tls: relayTLS)

    let stream = try await session.openStream(name: "echo")
    try await stream.send(Data("hello from swift".utf8))
    let reply = try await stream.recv()
    emit("STREAM \(String(decoding: reply, as: UTF8.self))")

    // Datagrams are unreliable: resend until the peer's reply arrives.
    // Each recv waits up to the transport's 5 s datagram budget.
    let dg = try session.datagram(named: "dg")
    var got: Data? = nil
    for _ in 0..<5 where got == nil {
        try await dg.send(Data("dgram from swift".utf8))
        got = (try? await dg.recv())??.payload
    }
    guard let got else { fail("no datagram from the Go backend") }
    emit("DGRAM \(String(decoding: got, as: UTF8.self))")

    try await session.close()
    emit("DONE")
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
