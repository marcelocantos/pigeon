// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// E2E relay tests that start a local Go relay subprocess, run
// register/connect/stream round-trips on the raw relay wire, and run
// protocol v2 pairing and reconnect (the C core's handshakes) between
// Swift and a Go peer, and between two Swift peers.

#if canImport(Network)

import XCTest
@testable import Pigeon
import Foundation
import Network

final class RelayE2ETests: XCTestCase {

    private var relayProcess: Process!
    private var relayPort: UInt16!
    /// The relay's self-signed certificate (--cert-out), which the
    /// clients trust explicitly: verification stays on (🎯T72.2).
    private var relayCertFile: String!
    private var relayTLS: RelayTLS { RelayTLS(caCertFile: relayCertFile) }

    override func setUpWithError() throws {
        try super.setUpWithError()

        // Build the relay binary.
        let repoRoot = URL(fileURLWithPath: #filePath)
            .deletingLastPathComponent()  // PigeonRelayE2ETests/
            .deletingLastPathComponent()  // Tests/
            .deletingLastPathComponent()  // repo root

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
            throw NSError(domain: "Build", code: 1,
                          userInfo: [NSLocalizedDescriptionKey: "go build failed (\(build.terminationStatus))"])
        }

        // Find a free UDP port.
        relayPort = Self.findFreePort()

        // Start the relay. Keep its stderr streaming to the test process's
        // stderr so CI logs capture relay-side events — useful for
        // diagnosing failures that only reproduce in CI.
        relayCertFile = FileManager.default.temporaryDirectory
            .appendingPathComponent("pigeon-e2e-relay-\(UUID().uuidString).pem").path
        let proc = Process()
        proc.executableURL = URL(fileURLWithPath: relayBin)
        proc.arguments = ["--udp-host", "127.0.0.1", "--port", "0", "--quic-port", String(relayPort), "--cert-out", relayCertFile]
        proc.standardOutput = FileHandle.nullDevice
        let pipe = Pipe()
        proc.standardError = pipe
        try proc.run()

        // Wait for "pigeon starting" on stderr, then keep draining stderr
        // forward to the test process's stderr so the pipe never fills up
        // and slog lines show up in CI output.
        let ready = DispatchSemaphore(value: 0)
        let readyFlag = NSLock()
        var didSignal = false
        pipe.fileHandleForReading.readabilityHandler = { h in
            let data = h.availableData
            guard !data.isEmpty else { return }
            FileHandle.standardError.write(data)
            readyFlag.lock()
            let already = didSignal
            if !already, let s = String(data: data, encoding: .utf8),
               s.contains("pigeon starting") {
                didSignal = true
            }
            let shouldSignal = !already && didSignal
            readyFlag.unlock()
            if shouldSignal { ready.signal() }
        }

        guard ready.wait(timeout: .now() + 15) == .success else {
            proc.terminate()
            throw NSError(domain: "Server", code: 2,
                          userInfo: [NSLocalizedDescriptionKey: "relay did not start within 15s"])
        }

        relayProcess = proc
    }

    override func tearDown() {
        relayProcess?.terminate()
        relayProcess?.waitUntilExit()
        relayProcess = nil
        if let f = relayCertFile { try? FileManager.default.removeItem(atPath: f) }
        super.tearDown()
    }

    // MARK: - Tests

    func testRegister() async throws {
        let (conn, id) = try await register()
        XCTAssertFalse(id.isEmpty, "instance ID should not be empty")
        conn.cancel()
    }

    // T45: the backend keeps the `register` control connection open and
    // parks a `listen` slot; the relay bridges the client onto that listen
    // end-to-end, so backend-side traffic flows on `backend` (the listen
    // connection), not the control connection.
    func testStreamRoundTrip() async throws {
        let (control, id) = try await register()
        defer { control.cancel() }
        let backend = try await listen(id)
        let client = try await connect(id, control: control, backend: backend)

        try await writeMsg(client, Data("hello from swift".utf8))
        let msg = try await readMsg(backend)
        XCTAssertEqual(String(decoding: msg, as: UTF8.self), "hello from swift")

        try await writeMsg(backend, Data("reply from swift".utf8))
        let reply = try await readMsg(client)
        XCTAssertEqual(String(decoding: reply, as: UTF8.self), "reply from swift")

        backend.cancel(); client.cancel()
    }

    func testTenMessagesInOrder() async throws {
        let (control, id) = try await register()
        defer { control.cancel() }
        let backend = try await listen(id)
        let client = try await connect(id, control: control, backend: backend)

        for i in 0..<10 {
            try await writeMsg(client, Data("msg-\(i)".utf8))
        }
        for i in 0..<10 {
            let d = try await readMsg(backend)
            XCTAssertEqual(String(decoding: d, as: UTF8.self), "msg-\(i)")
        }

        backend.cancel(); client.cancel()
    }

    // MARK: - Protocol v2 pairing and reconnect

    private var relayURL: String { "https://127.0.0.1:\(relayPort!)" }

    /// 🎯T73.7: Swift pairs with a Go responder (pairing.Pairer) through
    /// the relay. Both sides run the C core's Noise_IKpsk2 "pair"
    /// handshake; the codes they show must match, and each record names
    /// the other side by its key-derived instance ID.
    func testCrossLanguageConfirmationCode() async throws {
        let peer = try GoPeer(relayURL: relayURL, caFile: relayCertFile, mode: "pair")
        defer { peer.stop() }
        let token = try peer.expect("TOKEN")

        let identity = try PigeonIdentity.generate()
        let pairing = try await PigeonPairing.initiate(token: token, identity: identity, tls: relayTLS)
        let swiftCode = try pairing.code()
        let record = try await pairing.confirm()

        let goCode = try peer.expect("CODE")
        XCTAssertEqual(swiftCode, goCode, "Swift and Go confirmation codes must match")
        XCTAssertEqual(swiftCode.count, 6)
        XCTAssertEqual(try peer.expect("PAIRED"), identity.instanceID)
        let paired = try identity.peer(of: record)
        XCTAssertTrue(paired.isInitiator)
        XCTAssertEqual(paired.relayURL, relayURL)
        XCTAssertEqual(paired.peerStaticPublic, try PigeonPairingToken(text: token).responderStaticPublic)
    }

    /// 🎯T73.7: a Swift client pairs with a Go backend through the relay,
    /// disconnects, then reconnects with the stored identity and record
    /// (session handshake in the C core) and exchanges a stream message
    /// each way and a datagram each way.
    func testPairThenReconnectToGoBackend() async throws {
        let peer = try GoPeer(relayURL: relayURL, caFile: relayCertFile, mode: "")
        defer { peer.stop() }
        let token = try peer.expect("TOKEN")

        let dir = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        defer { try? FileManager.default.removeItem(at: dir) }
        let store = FileCredentialStore(url: dir.appendingPathComponent("pairing.json"))
        do {
            let identity = try PigeonIdentity.loadOrCreate(in: store)
            let pairing = try await PigeonPairing.initiate(token: token, identity: identity, tls: relayTLS)
            try store.save(PairingArtifact(record: try await pairing.confirm()))
            XCTAssertEqual(try peer.expect("PAIRED"), identity.instanceID)
        }
        _ = try peer.expect("READY")

        let identity = try PigeonIdentity(stored: try store.loadIdentity())
        let session = try await PigeonSession.connect(
            record: try store.load().record, identity: identity,
            datagramChannels: [DatagramChannelDef(name: "dg", channelID: 1)], tls: relayTLS)
        XCTAssertEqual(session.peerInstanceID,
                       try identity.peer(of: try store.load().record).peerInstanceID)

        let stream = try await session.openStream(name: "echo")
        try await stream.send(Data("hello from swift".utf8))
        let streamReply = try await stream.recv()
        XCTAssertEqual(String(decoding: streamReply, as: UTF8.self), "hello from go")

        let dg = try session.datagram(named: "dg")
        let reply = try await sendDatagramUntilReply(dg, Data("dgram from swift".utf8))
        XCTAssertEqual(reply.map { String(decoding: $0, as: UTF8.self) }, "dgram from go")
        XCTAssertEqual(try peer.expect("SERVED"), "hello from swift|dgram from swift")
        try await session.close()
    }

    /// Swift on both sides: a Swift responder (PigeonPairingResponder)
    /// pairs with a Swift initiator through the relay, then a Swift
    /// backend (PigeonListener) accepts the client's reconnect on a route.
    func testSwiftPairsAndReconnectsWithSwiftBackend() async throws {
        let backendID = try PigeonIdentity.generate()
        let clientID = try PigeonIdentity.generate()

        let responder = try await PigeonPairingResponder.register(relayURL: relayURL, identity: backendID, tls: relayTLS)
        defer { responder.close() }
        async let accepted = responder.accept()
        let clientPairing = try await PigeonPairing.initiate(token: responder.tokenText, identity: clientID, tls: relayTLS)
        let backendPairing = try await accepted
        XCTAssertEqual(try clientPairing.code(), try backendPairing.code())
        XCTAssertEqual(try clientPairing.peerStaticPublic(), backendID.publicKey)
        async let backendConfirm = backendPairing.confirm()
        let clientRecord = try await clientPairing.confirm()
        let backendRecord = try await backendConfirm
        XCTAssertEqual(try backendID.peer(of: backendRecord).peerInstanceID, clientID.instanceID)

        // A token pairs at most once: the responder will not listen for
        // another initiator with it.
        do {
            _ = try await responder.accept()
            XCTFail("a used token must not pair again")
        } catch PigeonPairingError.tokenUsed {
        }

        let channels = [DatagramChannelDef(name: "dg", channelID: 7)]
        let listener = try await PigeonListener.register(
            relayURL: relayURL, identity: backendID, datagramChannels: channels, tls: relayTLS
        ) { peerID in peerID == clientID.instanceID ? backendRecord : nil }
        defer { listener.close() }
        XCTAssertEqual(listener.instanceID, backendID.instanceID)

        async let serverSession = listener.accept()
        let client = try await PigeonSession.connect(
            record: clientRecord, identity: clientID, route: "svc", datagramChannels: channels, tls: relayTLS)
        let server = try await serverSession
        XCTAssertEqual(server.route, "svc")
        XCTAssertEqual(server.peerInstanceID, clientID.instanceID)
        XCTAssertEqual(client.peerInstanceID, backendID.instanceID)

        let up = try await client.openStream(name: "chat")
        try await up.send(Data("ping".utf8))
        let down = try await server.acceptStream(name: "chat")
        let ping = try await down.recv()
        XCTAssertEqual(String(decoding: ping, as: UTF8.self), "ping")
        try await down.send(Data("pong".utf8))
        let pong = try await up.recv()
        XCTAssertEqual(String(decoding: pong, as: UTF8.self), "pong")

        try await client.datagram(named: "dg").send(Data("d-up".utf8))
        let gotUp = try await server.datagram(named: "dg").recv()
        XCTAssertEqual(gotUp.map { String(decoding: $0.payload, as: UTF8.self) }, "d-up")
        try await server.datagram(named: "dg").send(Data("d-down".utf8))
        let gotDown = try await client.datagram(named: "dg").recv()
        XCTAssertEqual(gotDown.map { String(decoding: $0.payload, as: UTF8.self) }, "d-down")

        // A graceful close reaches the server: the relay drains the
        // primary stream (the close record, then the FIN) before it
        // tears the bridge down, so the server reads a verified close,
        // not a lost session.
        try await client.close()
        try await server.awaitClose()
    }

    /// 🎯T72.2: with the default `RelayTLS` the client verifies the relay's
    /// certificate against the system's roots, so a relay with a
    /// self-signed certificate is refused, before the greeting: a backend
    /// listener's and a pairing responder's register, and an initiator's
    /// connect.
    func testDefaultTLSRefusesUntrustedRelay() async throws {
        let verifyFailed = "relay certificate verification failed"
        do {
            let l = try await PigeonListener.register(
                relayURL: relayURL, identity: try PigeonIdentity.generate(), relayToken: "secret"
            ) { _ in nil }
            l.close()
            XCTFail("default TLS registered a listener with an untrusted relay")
        } catch Ngtcp2TransportError.initFailed(let message) {
            XCTAssertTrue(message.contains(verifyFailed), message)
        }
        do {
            let r = try await PigeonPairingResponder.register(
                relayURL: relayURL, identity: try PigeonIdentity.generate())
            r.close()
            XCTFail("default TLS registered a pairing responder with an untrusted relay")
        } catch Ngtcp2TransportError.initFailed(let message) {
            XCTAssertTrue(message.contains(verifyFailed), message)
        }
        // A token from a responder that trusts the relay; the initiator
        // with the default TLS must still refuse the relay.
        let responder = try await PigeonPairingResponder.register(
            relayURL: relayURL, identity: try PigeonIdentity.generate(), tls: relayTLS)
        defer { responder.close() }
        do {
            _ = try await PigeonPairing.initiate(token: responder.tokenText,
                                                 identity: try PigeonIdentity.generate())
            XCTFail("default TLS connected to an untrusted relay")
        } catch Ngtcp2TransportError.initFailed(let message) {
            XCTAssertTrue(message.contains(verifyFailed), message)
        }
        // The explicit opt-out still connects.
        let insecure = try await PigeonPairingResponder.register(
            relayURL: relayURL, identity: try PigeonIdentity.generate(),
            tls: RelayTLS(insecureSkipVerify: true))
        insecure.close()
    }

    /// Datagrams are unreliable: send, and resend while no reply arrives.
    /// Each recv waits up to the transport's 5 s datagram budget.
    private func sendDatagramUntilReply(_ dg: PigeonDatagram, _ payload: Data) async throws -> Data? {
        for _ in 0..<5 {
            try await dg.send(payload)
            if let part = try? await dg.recv() {
                return part.payload
            }
        }
        return nil
    }

    // MARK: - QUIC helpers

    private func quicConnect() async throws -> NWConnection {
        let opts = NWProtocolQUIC.Options(alpn: ["pigeon"])
        sec_protocol_options_set_verify_block(
            opts.securityProtocolOptions, { _, _, c in c(true) }, .main
        )
        let params = NWParameters(quic: opts)
        let ep = NWEndpoint.hostPort(
            host: .init("127.0.0.1"),
            port: NWEndpoint.Port(rawValue: relayPort)!
        )
        let q = DispatchQueue(label: "e2e.\(arc4random())")
        let conn = NWConnection(to: ep, using: params)

        try await withThrowingTaskGroup(of: Void.self) { group in
            group.addTask {
                try await withCheckedThrowingContinuation { (c: CheckedContinuation<Void, Error>) in
                    final class Guard: @unchecked Sendable { var done = false }
                    let g = Guard()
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
                throw NSError(domain: "Timeout", code: 0,
                              userInfo: [NSLocalizedDescriptionKey: "QUIC connect timeout"])
            }
            try await group.next()!
            group.cancelAll()
        }
        return conn
    }

    /// Open the backend control connection (T45 `register`). The relay
    /// assigns / echoes the instance ID and holds the connection open for
    /// the instance's lifetime; it carries admit requests (section 5.5),
    /// never client traffic. Returns the
    /// control connection (kept alive for the duration of the test) and the
    /// assigned ID.
    private func register() async throws -> (NWConnection, String) {
        let c = try await quicConnect()
        try await writeMsg(c, PigeonWire.encodeRelayGreetingRegister(token: "", instanceId: ""))
        // 🎯T73.10: a relay-assigned ID is followed by the listen
        // capability that listens on it must present.
        let ack = try await readMsg(c)
        let split = ack.count - listenCapabilitySize
        XCTAssertGreaterThan(split, 0, "register ack lacks a listen capability")
        let id = String(decoding: ack.prefix(max(split, 0)), as: UTF8.self)
        listenCapabilities[id] = Data(ack.suffix(listenCapabilitySize))
        return (c, id)
    }

    private let listenCapabilitySize = 32
    private var listenCapabilities: [String: Data] = [:]

    /// Park a backend `listen` slot for `id` (T45). The relay acks with the
    /// instance ID and then bridges the next matching client onto this
    /// connection end-to-end, so backend-side traffic flows here — not on
    /// the `register` control connection.
    private func listen(_ id: String) async throws -> NWConnection {
        let c = try await quicConnect()
        try await writeMsg(c, PigeonWire.encodeRelayGreetingListen(token: "", instanceId: id))
        // 🎯T73.10: answer the relay's challenge with the capability.
        _ = try await readMsg(c)
        try await writeMsg(c, listenCapabilities[id] ?? Data())
        _ = try await readMsg(c)  // relay acks with the instance ID
        return c
    }

    /// Connect a client to `id` (T45 `connect`) through admission
    /// (docs/protocol-v2.md section 5.5): the relay answers with a
    /// 32-byte challenge R; the client sends a message 1 (here a
    /// pairing-length stand-in, since the instance is relay-assigned);
    /// the relay asks the backend on its control connection with
    /// seq || R || message 1; this test backend accepts; and the relay
    /// hands message 1 to the parked listen as its first frame. After
    /// that the connection is a clean end-to-end pipe.
    private func connect(_ id: String, control: NWConnection, backend: NWConnection) async throws -> NWConnection {
        let c = try await quicConnect()
        try await writeMsg(c, PigeonWire.encodeRelayGreetingConnect(instanceId: id))
        let challenge = try await readMsg(c)
        guard challenge.count == 32 else {
            throw NSError(domain: "Connect", code: 0,
                          userInfo: [NSLocalizedDescriptionKey: "expected a 32-byte challenge, got \(challenge.count) bytes"])
        }
        let message1 = Data(repeating: 0x5a, count: 128)
        try await writeMsg(c, message1)
        let request = try await readMsg(control)
        XCTAssertEqual(request.count, 8 + 32 + message1.count, "admit request is seq || R || message 1")
        XCTAssertEqual(request.subdata(in: 8..<40), challenge, "admit request carries the client's R")
        try await writeMsg(control, request.prefix(8) + Data([0x01]))
        let first = try await readMsg(backend)
        XCTAssertEqual(first, message1, "the listen's first frame is the admitted message 1")
        return c
    }

    private func writeMsg(_ c: NWConnection, _ payload: Data) async throws {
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

    private func readMsg(_ c: NWConnection) async throws -> Data {
        let hdr = try await readExact(c, 4)
        let b0 = UInt32(hdr[0]) << 24
        let b1 = UInt32(hdr[1]) << 16
        let b2 = UInt32(hdr[2]) << 8
        let b3 = UInt32(hdr[3])
        let len = Int(b0 | b1 | b2 | b3)
        if len == 0 { return Data() }
        return try await readExact(c, len)
    }

    private func readExact(_ c: NWConnection, _ count: Int) async throws -> Data {
        try await withCheckedThrowingContinuation { cont in
            c.receive(minimumIncompleteLength: count, maximumLength: count) { d, _, _, e in
                if let e = e { cont.resume(throwing: e) }
                else if let d = d, d.count >= count { cont.resume(returning: d) }
                else {
                    cont.resume(throwing: NSError(
                        domain: "EOF", code: 0,
                        userInfo: [NSLocalizedDescriptionKey: "expected \(count) bytes, got \(d?.count ?? 0)"]
                    ))
                }
            }
        }
    }

    // MARK: - Port helper

    private static func findFreePort() -> UInt16 {
        let sock = socket(AF_INET, SOCK_DGRAM, 0)
        defer { close(sock) }
        var addr = sockaddr_in()
        addr.sin_family = sa_family_t(AF_INET)
        addr.sin_port = 0
        addr.sin_addr.s_addr = INADDR_ANY.bigEndian
        var len = socklen_t(MemoryLayout<sockaddr_in>.size)
        withUnsafePointer(to: &addr) {
            $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { _ = Darwin.bind(sock, $0, len) }
        }
        withUnsafeMutablePointer(to: &addr) {
            $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { _ = getsockname(sock, $0, &len) }
        }
        return UInt16(bigEndian: addr.sin_port)
    }
}

/// The Go side of the cross-language tests: the pairing package's test
/// binary in helper mode (pairing/cross_swift_test.go runGoPeerForSwift),
/// which prints one line per step on stdout.
final class GoPeer {
    private let process: Process
    private let lock = NSLock()
    private var lines: [String] = []
    private var partial = Data()
    private let arrived = DispatchSemaphore(value: 0)

    private static let binary: Result<URL, Error> = {
        let repoRoot = URL(fileURLWithPath: #filePath)
            .deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
        let out = FileManager.default.temporaryDirectory
            .appendingPathComponent("pigeon-go-pairing-peer-\(getpid())")
        let build = Process()
        build.executableURL = URL(fileURLWithPath: "/usr/bin/env")
        build.arguments = ["go", "test", "-c", "-o", out.path, "./pairing"]
        build.currentDirectoryURL = repoRoot
        // The repo is its own module; ignore any go.work above it.
        build.environment = ProcessInfo.processInfo.environment.merging(["GOWORK": "off"]) { _, new in new }
        build.standardOutput = FileHandle.nullDevice
        build.standardError = FileHandle.nullDevice
        return Result {
            try build.run()
            build.waitUntilExit()
            guard build.terminationStatus == 0 else {
                throw NSError(domain: "Build", code: 1, userInfo: [
                    NSLocalizedDescriptionKey: "go test -c ./pairing failed (\(build.terminationStatus))"])
            }
            return out
        }
    }()

    init(relayURL: String, caFile: String, mode: String) throws {
        process = Process()
        process.executableURL = try Self.binary.get()
        process.environment = ProcessInfo.processInfo.environment.merging(
            ["PIGEON_GO_PEER_RELAY": relayURL, "PIGEON_GO_PEER_RELAY_CA": caFile,
             "PIGEON_GO_PEER_MODE": mode]) { _, new in new }
        let stdout = Pipe()
        process.standardOutput = stdout
        let stderr = Pipe()
        process.standardError = stderr
        stderr.fileHandleForReading.readabilityHandler = { h in
            let data = h.availableData
            if !data.isEmpty { FileHandle.standardError.write(data) }
        }
        stdout.fileHandleForReading.readabilityHandler = { [weak self] h in
            self?.received(h.availableData)
        }
        try process.run()
    }

    private func received(_ data: Data) {
        guard !data.isEmpty else { return }
        lock.lock()
        partial.append(data)
        var complete: [String] = []
        while let nl = partial.firstIndex(of: UInt8(ascii: "\n")) {
            complete.append(String(decoding: partial[partial.startIndex..<nl], as: UTF8.self))
            partial.removeSubrange(partial.startIndex...nl)
        }
        lines.append(contentsOf: complete)
        lock.unlock()
        for _ in complete { arrived.signal() }
    }

    /// The rest of the next line that starts with `prefix` (lines before
    /// it are skipped). Throws after `timeout` seconds.
    func expect(_ prefix: String, timeout: TimeInterval = 30) throws -> String {
        let deadline = Date().addingTimeInterval(timeout)
        while true {
            lock.lock()
            while !lines.isEmpty {
                let line = lines.removeFirst()
                if line == prefix { lock.unlock(); return "" }
                if line.hasPrefix(prefix + " ") {
                    lock.unlock()
                    return String(line.dropFirst(prefix.count + 1))
                }
            }
            lock.unlock()
            if arrived.wait(timeout: .now() + max(0, deadline.timeIntervalSinceNow)) == .timedOut {
                throw NSError(domain: "GoPeer", code: 1, userInfo: [
                    NSLocalizedDescriptionKey: "no \(prefix) line from the Go peer within \(timeout)s"])
            }
        }
    }

    func stop() {
        if process.isRunning { process.terminate() }
        process.waitUntilExit()
    }
}

#endif

