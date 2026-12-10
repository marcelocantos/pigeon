// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Standalone E2E test for Swift QUIC relay connectivity. The relay-wire
// checks use raw NWConnection; the protocol v2 check pairs two Swift
// peers through the relay and reconnects them with the session
// handshake (both in the C core, over Ngtcp2Transport).
//
// Usage:
//   swift build && .build/debug/pigeon-e2e-swift                                # local (auto-starts relay)
//   PIGEON_RELAY_HOST=carrier-pigeon.fly.dev PIGEON_RELAY_PORT=4433 PIGEON_TOKEN=<t> \
//     .build/debug/pigeon-e2e-swift                                              # live relay

#if canImport(Network)

import Foundation
import Network
import Pigeon

// MARK: - Config

let relayHost = ProcessInfo.processInfo.environment["PIGEON_RELAY_HOST"] ?? "127.0.0.1"
guard let relayPort = UInt16(ProcessInfo.processInfo.environment["PIGEON_RELAY_PORT"] ?? "4433") else {
    print("[FATAL] PIGEON_RELAY_PORT must be a UDP port number")
    exit(2)
}
let relayToken = ProcessInfo.processInfo.environment["PIGEON_TOKEN"]
let isLocal = relayHost == "127.0.0.1" || relayHost == "localhost"
// The SDK verifies the relay's certificate (🎯T72.2): a live relay's
// against the system roots, the local relay's against the certificate
// it writes (--cert-out), or PIGEON_RELAY_CA's PEM file when set.
var relayTLS = RelayTLS(caCertFile: ProcessInfo.processInfo.environment["PIGEON_RELAY_CA"])

// MARK: - QUIC helpers

func quicConnect(_ host: String, _ port: UInt16) async throws -> NWConnection {
    let opts = NWProtocolQUIC.Options(alpn: ["pigeon"])
    sec_protocol_options_set_verify_block(opts.securityProtocolOptions, { _, _, c in c(true) }, .main)
    let params = NWParameters(quic: opts)
    guard let nwPort = NWEndpoint.Port(rawValue: port) else {
        throw NSError(domain: "", code: 0, userInfo: [NSLocalizedDescriptionKey: "invalid port \(port)"])
    }
    let ep = NWEndpoint.hostPort(host: .init(host), port: nwPort)
    let q = DispatchQueue(label: "pigeon.\(arc4random())")
    let conn = NWConnection(to: ep, using: params)

    try await withThrowingTaskGroup(of: Void.self) { group in
        group.addTask {
            try await withCheckedThrowingContinuation { (c: CheckedContinuation<Void, Error>) in
                final class G: @unchecked Sendable { var done = false }
                let g = G()
                conn.stateUpdateHandler = { s in
                    guard !g.done else { return }
                    if case .ready = s { g.done = true; c.resume() }
                    else if case .failed(let e) = s { g.done = true; c.resume(throwing: e) }
                }
                conn.start(queue: q)
            }
        }
        group.addTask {
            try await Task.sleep(nanoseconds: 10_000_000_000)
            throw NSError(domain: "Timeout", code: 0, userInfo: [NSLocalizedDescriptionKey: "QUIC connect timeout"])
        }
        try await group.next()!
        group.cancelAll()
    }
    return conn
}

func writeMsg(_ c: NWConnection, _ payload: Data) async throws {
    var h = Data(count: 4)
    let len = UInt32(payload.count)
    h[0] = UInt8((len >> 24) & 0xFF); h[1] = UInt8((len >> 16) & 0xFF)
    h[2] = UInt8((len >> 8) & 0xFF); h[3] = UInt8(len & 0xFF)
    try await withCheckedThrowingContinuation { (cont: CheckedContinuation<Void, Error>) in
        c.send(content: h + payload, completion: .contentProcessed { err in
            if let err = err { cont.resume(throwing: err) } else { cont.resume() }
        })
    }
}

func readMsg(_ c: NWConnection) async throws -> Data {
    let hdr = try await readExact(c, 4)
    let b0 = UInt32(hdr[0]) << 24
    let b1 = UInt32(hdr[1]) << 16
    let b2 = UInt32(hdr[2]) << 8
    let b3 = UInt32(hdr[3])
    let len = Int(b0 | b1 | b2 | b3)
    if len == 0 { return Data() }
    return try await readExact(c, len)
}

func readExact(_ c: NWConnection, _ count: Int) async throws -> Data {
    try await withCheckedThrowingContinuation { cont in
        c.receive(minimumIncompleteLength: count, maximumLength: count) { d, _, _, e in
            if let e = e { cont.resume(throwing: e) }
            else if let d = d, d.count >= count { cont.resume(returning: d) }
            else { cont.resume(throwing: NSError(domain: "EOF", code: 0,
                userInfo: [NSLocalizedDescriptionKey: "expected \(count) bytes, got \(d?.count ?? 0)"])) }
        }
    }
}

// MARK: - Local relay

class LocalRelay {
    let process: Process
    let quicPort: UInt16

    static func start() throws -> LocalRelay {
        let repoRoot = URL(fileURLWithPath: #filePath)
            .deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()

        let build = Process()
        build.executableURL = URL(fileURLWithPath: "/usr/bin/env")
        // Built inside this checkout: a fixed /tmp path was shared by every
        // checkout on the machine, so one tree's tests could run another's relay.
        let relayBin = repoRoot.appendingPathComponent(".build/pigeon-e2e-server").path
        build.arguments = ["go", "build", "-o", relayBin, "./cmd/pigeon"]
        build.currentDirectoryURL = repoRoot
        // The repo is its own module; ignore any go.work above it.
        build.environment = ProcessInfo.processInfo.environment.merging(["GOWORK": "off"]) { _, new in new }
        build.standardOutput = FileHandle.nullDevice
        build.standardError = FileHandle.nullDevice
        try build.run()
        build.waitUntilExit()
        guard build.terminationStatus == 0 else {
            throw NSError(domain: "Build", code: 1, userInfo: [NSLocalizedDescriptionKey: "go build failed"])
        }

        let certFile = FileManager.default.temporaryDirectory
            .appendingPathComponent("pigeon-e2e-relay-\(getpid()).pem").path
        let proc = Process()
        proc.executableURL = URL(fileURLWithPath: relayBin)
        proc.arguments = ["--udp-host", "127.0.0.1", "--port", "0", "--quic-port", "0", "--cert-out", certFile]
        proc.standardOutput = FileHandle.nullDevice
        let pipe = Pipe()
        proc.standardError = pipe
        try proc.run()

        // Wait for server ready. The relay picks its UDP port (0 above) and
        // names it on the "pigeon starting" line: a port probed beforehand
        // could be taken before the relay binds it.
        let deadline = Date().addingTimeInterval(10)
        let lock = NSLock()
        var seen = ""
        var boundPort: UInt16?
        pipe.fileHandleForReading.readabilityHandler = { h in
            let chunk = String(decoding: h.availableData, as: UTF8.self)
            lock.lock(); defer { lock.unlock() }
            seen += chunk
            if boundPort == nil,
               let re = try? NSRegularExpression(pattern: #"pigeon starting" wt-addr=\S*:(\d+) quic-addr=\S*:(\d+)"#),
               let m = re.firstMatch(in: seen, range: NSRange(seen.startIndex..., in: seen)),
               let r = Range(m.range(at: 2), in: seen) {
                boundPort = UInt16(seen[r])
            }
        }
        func bound() -> UInt16? { lock.lock(); defer { lock.unlock() }; return boundPort }
        while bound() == nil && Date() < deadline { Thread.sleep(forTimeInterval: 0.1) }
        pipe.fileHandleForReading.readabilityHandler = nil
        guard let port = bound() else { proc.terminate(); throw NSError(domain: "Server", code: 2, userInfo: [NSLocalizedDescriptionKey: "timeout"]) }

        return LocalRelay(process: proc, quicPort: port, certFile: certFile)
    }

    let certFile: String
    private init(process: Process, quicPort: UInt16, certFile: String) {
        self.process = process; self.quicPort = quicPort; self.certFile = certFile
    }
    func stop() { process.terminate(); process.waitUntilExit() }
}

// MARK: - Test runner

var passed = 0
var failed = 0

func test(_ name: String, _ body: @escaping () async throws -> Void) async {
    do {
        try await body()
        passed += 1
        print("[PASS] \(name)")
    } catch {
        failed += 1
        print("[FAIL] \(name): \(error.localizedDescription)")
    }
}

// T45 remote-Listen L1 wire (docs/DESIGN.md §3 L1): the backend opens a
// `register` control connection (kept open for the instance lifetime; it
// carries only admit requests and verdicts) plus a pool of `listen`
// connections; the relay matches each
// client to a parked listen and bridges the two connections end-to-end.
// Greetings go through the generated PigeonWire encoders.

// 🎯T73.10: a relay-assigned register ack carries the instance ID followed
// by a 32-byte listen capability; listens on that ID answer the relay's
// challenge with it.
let listenCapabilitySize = 32
var listenCapabilities: [String: Data] = [:]

func register(_ host: String, _ port: UInt16) async throws -> (NWConnection, String) {
    let c = try await quicConnect(host, port)
    try await writeMsg(c, PigeonWire.encodeRelayGreetingRegister(token: relayToken ?? "", instanceId: ""))
    let ack = try await readMsg(c)
    guard ack.count > listenCapabilitySize else {
        throw NSError(domain: "", code: 0, userInfo: [NSLocalizedDescriptionKey: "register ack lacks a listen capability"])
    }
    let id = String(decoding: ack.prefix(ack.count - listenCapabilitySize), as: UTF8.self)
    listenCapabilities[id] = Data(ack.suffix(listenCapabilitySize))
    return (c, id)
}

func listen(_ host: String, _ port: UInt16, _ id: String) async throws -> NWConnection {
    let c = try await quicConnect(host, port)
    try await writeMsg(c, PigeonWire.encodeRelayGreetingListen(token: relayToken ?? "", instanceId: id))
    _ = try await readMsg(c)  // relay's ownership challenge
    try await writeMsg(c, listenCapabilities[id] ?? Data())
    _ = try await readMsg(c)  // relay acks with the instance ID
    return c
}

// Connect through admission (docs/protocol-v2.md section 5.5): the relay
// answers with a 32-byte challenge R; the client sends a message 1 (a
// pairing-length stand-in: the instance is relay-assigned); the relay
// asks on the control connection with seq || R || message 1; this test
// backend accepts, and the listen's first frame is message 1.
func connect(_ host: String, _ port: UInt16, _ id: String,
             control: NWConnection, backend: NWConnection) async throws -> NWConnection {
    let c = try await quicConnect(host, port)
    try await writeMsg(c, PigeonWire.encodeRelayGreetingConnect(instanceId: id))
    let challenge = try await readMsg(c)
    guard challenge.count == 32 else {
        throw NSError(domain: "", code: 0, userInfo: [NSLocalizedDescriptionKey: "connect: expected a 32-byte challenge, got \(challenge.count) bytes"])
    }
    let message1 = Data(repeating: 0x5a, count: 128)
    try await writeMsg(c, message1)
    let request = try await readMsg(control)
    guard request.count == 8 + 32 + message1.count, request.subdata(in: 8..<40) == challenge else {
        throw NSError(domain: "", code: 0, userInfo: [NSLocalizedDescriptionKey: "admit request is not seq || R || message 1"])
    }
    try await writeMsg(control, request.prefix(8) + Data([0x01]))
    guard try await readMsg(backend) == message1 else {
        throw NSError(domain: "", code: 0, userInfo: [NSLocalizedDescriptionKey: "the listen's first frame is not message 1"])
    }
    return c
}

// MARK: - Tests

func runTests(_ host: String, _ port: UInt16) async {
    await test("register") {
        let (c, id) = try await register(host, port)
        guard !id.isEmpty else { throw NSError(domain: "", code: 0, userInfo: [NSLocalizedDescriptionKey: "empty ID"]) }
        c.cancel()
    }

    await test("stream round-trip") {
        let (control, id) = try await register(host, port)
        defer { control.cancel() }
        let backend = try await listen(host, port, id)
        let client = try await connect(host, port, id, control: control, backend: backend)

        try await client.send("hello from swift", writeMsg)
        let msg = try await readMsg(backend)
        guard String(decoding: msg, as: UTF8.self) == "hello from swift" else {
            throw NSError(domain: "", code: 0, userInfo: [NSLocalizedDescriptionKey: "got '\(String(decoding: msg, as: UTF8.self))'"])
        }

        try await backend.send("reply from swift", writeMsg)
        let reply = try await readMsg(client)
        guard String(decoding: reply, as: UTF8.self) == "reply from swift" else {
            throw NSError(domain: "", code: 0, userInfo: [NSLocalizedDescriptionKey: "got '\(String(decoding: reply, as: UTF8.self))'"])
        }

        backend.cancel(); client.cancel()
    }

    await test("10 messages in order") {
        let (control, id) = try await register(host, port)
        defer { control.cancel() }
        let backend = try await listen(host, port, id)
        let client = try await connect(host, port, id, control: control, backend: backend)

        for i in 0..<10 { try await writeMsg(client, Data("msg-\(i)".utf8)) }
        for i in 0..<10 {
            let d = try await readMsg(backend)
            let t = String(decoding: d, as: UTF8.self)
            guard t == "msg-\(i)" else { throw NSError(domain: "", code: 0, userInfo: [NSLocalizedDescriptionKey: "msg \(i): got '\(t)'"]) }
        }
        backend.cancel(); client.cancel()
    }

    await test("v2 pair then reconnect (Swift responder, Swift initiator)") {
        let relayURL = "https://\(host):\(port)"
        let backendID = try PigeonIdentity.generate()
        let clientID = try PigeonIdentity.generate()

        let responder = try await PigeonPairingResponder.register(
            relayURL: relayURL, identity: backendID, relayToken: relayToken, tls: relayTLS)
        defer { responder.close() }
        async let accepted = responder.accept()
        let clientPairing = try await PigeonPairing.initiate(token: responder.tokenText, identity: clientID, tls: relayTLS)
        let backendPairing = try await accepted
        guard try clientPairing.code() == backendPairing.code() else {
            throw NSError(domain: "", code: 0, userInfo: [NSLocalizedDescriptionKey: "confirmation codes differ"])
        }
        async let backendConfirm = backendPairing.confirm()
        let clientRecord = try await clientPairing.confirm()
        let backendRecord = try await backendConfirm

        let listener = try await PigeonListener.register(
            relayURL: relayURL, identity: backendID, relayToken: relayToken, tls: relayTLS
        ) { peerID in peerID == clientID.instanceID ? backendRecord : nil }
        defer { listener.close() }
        async let serverSession = listener.accept()
        let client = try await PigeonSession.connect(record: clientRecord, identity: clientID, tls: relayTLS)
        let server = try await serverSession

        let up = try await client.openStream(name: "chat")
        try await up.send(Data("hello from swift".utf8))
        let down = try await server.acceptStream(name: "chat")
        let got = String(decoding: try await down.recv(), as: UTF8.self)
        guard got == "hello from swift" else {
            throw NSError(domain: "", code: 0, userInfo: [NSLocalizedDescriptionKey: "got '\(got)'"])
        }
        try await down.send(Data("reply from swift".utf8))
        let reply = String(decoding: try await up.recv(), as: UTF8.self)
        guard reply == "reply from swift" else {
            throw NSError(domain: "", code: 0, userInfo: [NSLocalizedDescriptionKey: "got '\(reply)'"])
        }
        try await client.close()
    }
}

// MARK: - Convenience

extension NWConnection {
    func send(_ text: String, _ writer: (NWConnection, Data) async throws -> Void) async throws {
        try await writer(self, Data(text.utf8))
    }
}

// MARK: - Entry point (RunLoop-based for Network.framework)

func main() {
    Task {
        let host: String
        let port: UInt16
        var relay: LocalRelay? = nil

        if isLocal {
            print("Starting local relay...")
            do {
                let local = try LocalRelay.start()
                relay = local
                relayTLS = RelayTLS(caCertFile: local.certFile)
                host = "127.0.0.1"
                port = local.quicPort
                print("Relay on port \(port)")
            } catch {
                print("[FATAL] \(error)")
                exit(1)
            }
        } else {
            host = relayHost
            port = relayPort
            print("Using \(host):\(port)")
        }

        await runTests(host, port)

        relay?.stop()
        print("\n=== \(passed) passed, \(failed) failed ===")
        exit(failed > 0 ? 1 : 0)
    }
    dispatchMain()
}

main()

#else

func main() {
    print("Network.framework not available — skipping")
    exit(0)
}
main()

#endif
