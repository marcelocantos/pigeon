// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#if canImport(Network)

import Foundation
import Network

/// Errors specific to PigeonRelay operations.
public enum PigeonRelayError: LocalizedError {
    case invalidPort
    case connectionFailed(String)
    case streamFailed(String)
    case handshakeFailed(String)
    case sendFailed(String)
    case recvFailed(String)
    case datagramFailed(String)
    case unexpectedEOF
    case messageTooLarge(UInt32)

    public var errorDescription: String? {
        switch self {
        case .invalidPort: "Invalid port number"
        case .connectionFailed(let msg): "Connection failed: \(msg)"
        case .streamFailed(let msg): "Stream failed: \(msg)"
        case .handshakeFailed(let msg): "Handshake failed: \(msg)"
        case .sendFailed(let msg): "Send failed: \(msg)"
        case .recvFailed(let msg): "Receive failed: \(msg)"
        case .datagramFailed(let msg): "Datagram failed: \(msg)"
        case .unexpectedEOF: "Unexpected end of stream"
        case .messageTooLarge(let size): "Message too large: \(size) bytes"
        }
    }
}

/// Maximum message size for length-prefixed framing (1 MiB, matching Go server).
private let maxMessageSize: UInt32 = 1_048_576

/// Length of the relay's listen-ownership challenge (an X25519 public key)
/// and of the listen capability a relay-assigned register returns (🎯T73.10).
private let relayChallengeSize = 32
private let listenCapabilitySize = 32

/// Connection to a pigeon relay over raw QUIC (ALPN "pigeon").
///
/// Use the static `register` and `connect` methods to establish a connection.
/// Messages are exchanged via length-prefixed framing on a bidirectional QUIC
/// stream. Datagrams use the QUIC connection's unreliable datagram channel.
///
/// Available on Apple platforms only (requires Network.framework).
///
/// **Legacy, and not end-to-end encrypted.** This is the v0.16-era
/// single-channel client built on Network.framework's QUIC stack. It
/// speaks only the relay greeting and moves raw framed bytes: it has no
/// handshake, no record layer and no key material. Protocol v2 (🎯T73.7)
/// removed its crypto-bearing API (`connect(artifact:)`, the session-salt
/// handshake, the `listen` key proof) instead of keeping a second Swift
/// crypto stack; a v2 session needs the C core, which runs over
/// `Ngtcp2Transport` (`PigeonSession.connect` / `PigeonListener`).
/// Application data must not travel on a `PigeonConn`.
@available(*, deprecated, message: "Not end-to-end encrypted. Use PigeonSession.connect / PigeonListener (Pigeon target), which run the protocol v2 handshake in the C core.")
public final class PigeonConn: @unchecked Sendable {
    /// The relay-assigned instance ID (set after register, or the target ID for connect).
    public let instanceID: String

    /// For a `register` (relay-assigned ID): the capability that `listen`
    /// on `instanceID` must present (🎯T73.10). nil otherwise.
    public let listenCapability: Data?

    /// For a `connect`: the relay's 32-byte admission challenge R
    /// (docs/protocol-v2.md section 5.5). The relay bridges this
    /// connection only once the backend admits a handshake message 1
    /// that carries R, which this unencrypted pipe cannot produce; the
    /// first frame sent must be such a message 1. nil otherwise.
    public let admitChallenge: Data?

    private let connection: NWConnection
    private let queue: DispatchQueue
    private let datagramQueue: DispatchQueue

    /// Buffer for received datagrams, consumed by `recvDatagram`.
    private let datagramContinuations = DatagramChannel()

    private init(connection: NWConnection, queue: DispatchQueue, instanceID: String,
                 listenCapability: Data? = nil, admitChallenge: Data? = nil) {
        self.connection = connection
        self.queue = queue
        self.datagramQueue = DispatchQueue(label: "com.pigeon.datagram", target: queue)
        self.instanceID = instanceID
        self.listenCapability = listenCapability
        self.admitChallenge = admitChallenge
    }

    // MARK: - Public API

    /// Register as a backend with the relay.
    ///
    /// Opens a raw QUIC connection (ALPN "pigeon") and sends the register
    /// handshake. Returns a `PigeonConn` with the relay-assigned instance ID.
    ///
    /// - Parameters:
    ///   - host: Relay server hostname or IP.
    ///   - port: Relay server QUIC port (typically 4433).
    ///   - token: Optional bearer token for authentication.
    ///   - quicOptions: Optional pre-configured QUIC options. If nil, defaults
    ///     are created with ALPN "pigeon".
    public static func register(
        host: String, port: UInt16,
        token: String? = nil,
        quicOptions: NWProtocolQUIC.Options? = nil
    ) async throws -> PigeonConn {
        // Wake the relay if it's auto-stopped (best-effort).
        await wakeRelay(host: host, port: port)

        // T45: greetings go through the generated encoder. `register` opens
        // the backend control connection; the relay assigns / echoes the
        // instance ID and holds the connection open for the instance's
        // lifetime (see docs/DESIGN.md §3 L1). PigeonConn is a single-
        // connection legacy client, so it registers and reuses this one
        // connection for traffic rather than parking a separate `listen`
        // pool — the relay still bridges it to the next matching client.
        let handshake = PigeonWire.encodeRelayGreetingRegister(
            token: token ?? "", instanceId: ""
        )

        let (conn, queue) = try await openConnection(host: host, port: port, quicOptions: quicOptions)

        // Send handshake.
        try await writeMessage(conn, handshake)

        // Read the relay-assigned instance ID, followed by the listen
        // capability that binds listens on it to this registrant (🎯T73.10).
        let ack = try await readMessage(conn)
        guard ack.count > listenCapabilitySize else {
            throw PigeonRelayError.handshakeFailed("register ack lacks a listen capability")
        }
        let split = ack.count - listenCapabilitySize
        let instanceID = String(decoding: ack.prefix(split), as: UTF8.self)
        let capability = Data(ack.suffix(listenCapabilitySize))

        let pigeonConn = PigeonConn(connection: conn, queue: queue, instanceID: instanceID,
                                    listenCapability: capability)
        pigeonConn.startDatagramReceiver()
        return pigeonConn
    }

    /// Open a backend listen slot with the relay.
    ///
    /// Under the T45 remote-Listen L1 model the backend parks a pool of
    /// `listen` connections at the relay; the relay matches the next
    /// arriving client to a parked listen and bridges the two QUIC
    /// connections end-to-end. This single-connection legacy client opens
    /// one such slot: `register` (above) already runs the control
    /// connection, so `listen` is offered for callers that want to park
    /// an explicit slot for `instanceID` before a client connects.
    ///
    /// The relay first challenges the listen (🎯T73.10); this client
    /// answers with `listenCapability` (from `register`), which binds the
    /// listen to a relay-assigned ID. A listen on a key-derived ID needs a
    /// key proof, which only the C core computes (`Ngtcp2Transport`).
    /// The relay then acks the greeting (echoing the instance ID) and
    /// parks the connection until a client matches.
    public static func listen(
        host: String, port: UInt16,
        instanceID: String,
        token: String? = nil,
        listenCapability: Data,
        quicOptions: NWProtocolQUIC.Options? = nil
    ) async throws -> PigeonConn {
        guard listenCapability.count == listenCapabilitySize else {
            throw PigeonRelayError.handshakeFailed("listen needs a \(listenCapabilitySize)-byte listen capability")
        }
        await wakeRelay(host: host, port: port)

        let handshake = PigeonWire.encodeRelayGreetingListen(
            token: token ?? "", instanceId: instanceID
        )

        let (conn, queue) = try await openConnection(host: host, port: port, quicOptions: quicOptions)

        try await writeMessage(conn, handshake)

        let challenge = try await readMessage(conn)
        guard challenge.count == relayChallengeSize else {
            throw PigeonRelayError.handshakeFailed("relay challenge has the wrong length")
        }
        try await writeMessage(conn, listenCapability)

        // The relay acks the listen greeting (echoing the instance ID)
        // once the slot is parked.
        _ = try await readMessage(conn)

        let pigeonConn = PigeonConn(connection: conn, queue: queue, instanceID: instanceID)
        pigeonConn.startDatagramReceiver()
        return pigeonConn
    }

    /// Connect as a client to a specific backend instance.
    ///
    /// Opens a raw QUIC connection (ALPN "pigeon"), sends the connect
    /// greeting and reads the relay's admission challenge
    /// (`admitChallenge`). The bridge to the backend exists only once the
    /// backend admits the first frame sent, a message 1 carrying it.
    ///
    /// - Parameters:
    ///   - host: Relay server hostname or IP.
    ///   - port: Relay server QUIC port (typically 4433).
    ///   - instanceID: The backend's instance ID to connect to.
    ///   - quicOptions: Optional pre-configured QUIC options.
    public static func connect(
        host: String, port: UInt16,
        instanceID: String,
        quicOptions: NWProtocolQUIC.Options? = nil
    ) async throws -> PigeonConn {
        // Wake the relay if it's auto-stopped (best-effort).
        await wakeRelay(host: host, port: port)

        let handshake = PigeonWire.encodeRelayGreetingConnect(instanceId: instanceID)

        let (conn, queue) = try await openConnection(host: host, port: port, quicOptions: quicOptions)

        // Send handshake.
        try await writeMessage(conn, handshake)

        // The relay answers with its admission challenge R
        // (docs/protocol-v2.md section 5.5); it bridges only once the
        // backend admits a message 1 carrying R.
        let challenge = try await readMessage(conn)
        guard challenge.count == 32 else {
            conn.cancel()
            throw PigeonRelayError.handshakeFailed(
                "connect: admission challenge is \(challenge.count) bytes, want 32")
        }

        let pigeonConn = PigeonConn(connection: conn, queue: queue, instanceID: instanceID,
                                    admitChallenge: challenge)
        pigeonConn.startDatagramReceiver()
        return pigeonConn
    }

    /// Send a message on the primary stream (length-prefixed).
    ///
    /// Format: [4-byte big-endian length][payload]
    public func send(_ data: Data) async throws {
        try await Self.writeMessage(connection, data)
    }

    /// Receive a message from the primary stream (length-prefixed).
    ///
    /// Reads the 4-byte big-endian length header, then reads exactly that
    /// many bytes of payload.
    public func recv() async throws -> Data {
        try await Self.readMessage(connection)
    }

    /// Send an unreliable datagram on the QUIC connection.
    ///
    /// Uses NWConnection's send with the `.datagram` content context,
    /// which Network.framework maps to a QUIC DATAGRAM frame.
    public func sendDatagram(_ data: Data) async throws {
        try await withCheckedThrowingContinuation { (cont: CheckedContinuation<Void, Error>) in
            connection.send(
                content: data,
                contentContext: .defaultMessage,
                isComplete: true,
                completion: .contentProcessed { error in
                    if let error = error {
                        cont.resume(throwing: PigeonRelayError.datagramFailed(error.localizedDescription))
                    } else {
                        cont.resume()
                    }
                }
            )
        }
    }

    /// Receive the next datagram from the QUIC connection.
    public func recvDatagram() async throws -> Data {
        try await datagramContinuations.receive()
    }

    /// Close the connection.
    public func close() {
        datagramContinuations.cancel()
        connection.cancel()
    }

    /// Wake a Fly.io relay that may be auto-stopped.
    ///
    /// Sends an HTTPS request to /health, which triggers Fly's proxy to
    /// start the machine. No-op if the relay is already running.
    /// Best-effort — errors are silently ignored.
    ///
    /// - Parameters:
    ///   - host: Relay server hostname (e.g., "carrier-pigeon.fly.dev").
    ///   - port: HTTPS port (typically 443).
    public static func wakeRelay(host: String, port: UInt16 = 443) async {
        guard let url = URL(string: "https://\(host):\(port)/health") else { return }
        _ = try? await URLSession.shared.data(from: url)
    }

    // MARK: - Internal helpers

    /// Open a QUIC connection and wait for it to become ready.
    private static func openConnection(
        host: String, port: UInt16,
        quicOptions: NWProtocolQUIC.Options?
    ) async throws -> (NWConnection, DispatchQueue) {
        guard let nwPort = NWEndpoint.Port(rawValue: port) else {
            throw PigeonRelayError.invalidPort
        }

        let options = quicOptions ?? {
            // Network.framework's default: the relay's certificate is
            // evaluated against the system's trust store for `host`.
            // Pass quicOptions with a verify block to trust a private relay.
            return NWProtocolQUIC.Options(alpn: ["pigeon"])
        }()

        // Ensure ALPN includes "pigeon" if using caller-provided options.
        // The caller is responsible for setting ALPN correctly.
        let params = NWParameters(quic: options)
        let endpoint = NWEndpoint.hostPort(host: .init(host), port: nwPort)
        let queue = DispatchQueue(label: "com.pigeon.relay.\(host):\(port)")
        let conn = NWConnection(to: endpoint, using: params)

        try await withThrowingTaskGroup(of: Void.self) { group in
            group.addTask {
                try await withCheckedThrowingContinuation { (cont: CheckedContinuation<Void, Error>) in
                    final class ResumeGuard: @unchecked Sendable {
                        var resumed = false
                    }
                    let guard_ = ResumeGuard()
                    conn.stateUpdateHandler = { state in
                        guard !guard_.resumed else { return }
                        switch state {
                        case .ready:
                            guard_.resumed = true
                            cont.resume()
                        case .failed(let error):
                            guard_.resumed = true
                            cont.resume(throwing: PigeonRelayError.connectionFailed(error.localizedDescription))
                        case .cancelled:
                            guard_.resumed = true
                            cont.resume(throwing: PigeonRelayError.connectionFailed("cancelled"))
                        default:
                            break
                        }
                    }
                    conn.start(queue: queue)
                }
            }
            group.addTask {
                try await Task.sleep(nanoseconds: 10_000_000_000) // 10 second timeout
                throw PigeonRelayError.connectionFailed("timeout after 10 seconds")
            }
            // First to complete wins; cancel the other.
            try await group.next()!
            group.cancelAll()
        }

        return (conn, queue)
    }

    /// Write a length-prefixed message: [4-byte BE length][payload].
    private static func writeMessage(_ conn: NWConnection, _ data: Data) async throws {
        let length = UInt32(data.count)
        guard length <= maxMessageSize else {
            throw PigeonRelayError.messageTooLarge(length)
        }

        var header = Data(count: 4)
        header[0] = UInt8((length >> 24) & 0xFF)
        header[1] = UInt8((length >> 16) & 0xFF)
        header[2] = UInt8((length >> 8) & 0xFF)
        header[3] = UInt8(length & 0xFF)

        let frame = header + data

        try await withCheckedThrowingContinuation { (cont: CheckedContinuation<Void, Error>) in
            conn.send(content: frame, completion: .contentProcessed { error in
                if let error = error {
                    cont.resume(throwing: PigeonRelayError.sendFailed(error.localizedDescription))
                } else {
                    cont.resume()
                }
            })
        }
    }

    /// Read a length-prefixed message from the connection.
    private static func readMessage(_ conn: NWConnection) async throws -> Data {
        // Read 4-byte length header.
        let header = try await readExactly(conn, count: 4)
        let length = UInt32(header[0]) << 24
            | UInt32(header[1]) << 16
            | UInt32(header[2]) << 8
            | UInt32(header[3])

        guard length <= maxMessageSize else {
            throw PigeonRelayError.messageTooLarge(length)
        }

        if length == 0 {
            return Data()
        }

        // Read payload.
        return try await readExactly(conn, count: Int(length))
    }

    /// Read exactly `count` bytes from the connection, accumulating chunks
    /// until the full amount is received.
    private static func readExactly(_ conn: NWConnection, count: Int) async throws -> Data {
        var buffer = Data()
        while buffer.count < count {
            let remaining = count - buffer.count
            let chunk: Data = try await withCheckedThrowingContinuation { cont in
                conn.receive(minimumIncompleteLength: 1, maximumLength: remaining) { content, _, isComplete, error in
                    if let error = error {
                        cont.resume(throwing: PigeonRelayError.recvFailed(error.localizedDescription))
                    } else if let data = content, !data.isEmpty {
                        cont.resume(returning: data)
                    } else if isComplete {
                        cont.resume(throwing: PigeonRelayError.unexpectedEOF)
                    } else {
                        cont.resume(throwing: PigeonRelayError.unexpectedEOF)
                    }
                }
            }
            buffer.append(chunk)
        }
        return buffer
    }

    /// Start a background receiver for QUIC datagrams.
    private func startDatagramReceiver() {
        receiveNextDatagram()
    }

    private func receiveNextDatagram() {
        connection.receiveMessage { [weak self] content, context, _, error in
            guard let self = self else { return }

            if let error = error {
                self.datagramContinuations.fail(PigeonRelayError.datagramFailed(error.localizedDescription))
                return
            }

            // Deliver the datagram content if present. The QUIC metadata
            // on the context identifies this as a datagram frame.
            if let data = content, !data.isEmpty {
                self.datagramContinuations.deliver(data)
            }

            // Continue receiving.
            self.receiveNextDatagram()
        }
    }
}

// MARK: - Datagram channel

/// An async channel for delivering QUIC datagrams from the callback-based
/// Network.framework receiver to async `recvDatagram` callers.
private final class DatagramChannel: @unchecked Sendable {
    private var buffer: [Data] = []
    private var waiters: [CheckedContinuation<Data, Error>] = []
    private var cancelled = false
    private let lock = NSLock()

    func deliver(_ data: Data) {
        lock.lock()
        if let waiter = waiters.first {
            waiters.removeFirst()
            lock.unlock()
            waiter.resume(returning: data)
        } else {
            buffer.append(data)
            lock.unlock()
        }
    }

    func receive() async throws -> Data {
        try await withCheckedThrowingContinuation { cont in
            lock.lock()
            if cancelled {
                lock.unlock()
                cont.resume(throwing: PigeonRelayError.connectionFailed("cancelled"))
                return
            }
            if !buffer.isEmpty {
                let data = buffer.removeFirst()
                lock.unlock()
                cont.resume(returning: data)
            } else {
                waiters.append(cont)
                lock.unlock()
            }
        }
    }

    func fail(_ error: Error) {
        lock.lock()
        let pending = waiters
        waiters.removeAll()
        cancelled = true
        lock.unlock()
        for waiter in pending {
            waiter.resume(throwing: error)
        }
    }

    func cancel() {
        fail(PigeonRelayError.connectionFailed("cancelled"))
    }
}

// MARK: - Length-prefix utilities (exposed for testing)

/// Encode a length-prefix header (4-byte big-endian).
internal func encodeLengthPrefix(_ length: UInt32) -> Data {
    var header = Data(count: 4)
    header[0] = UInt8((length >> 24) & 0xFF)
    header[1] = UInt8((length >> 16) & 0xFF)
    header[2] = UInt8((length >> 8) & 0xFF)
    header[3] = UInt8(length & 0xFF)
    return header
}

/// Decode a 4-byte big-endian length prefix.
internal func decodeLengthPrefix(_ data: Data) -> UInt32 {
    precondition(data.count >= 4, "Need at least 4 bytes for length prefix")
    return UInt32(data[data.startIndex]) << 24
        | UInt32(data[data.startIndex + 1]) << 16
        | UInt32(data[data.startIndex + 2]) << 8
        | UInt32(data[data.startIndex + 3])
}

// The relay greeting (register / listen / connect) is built by the
// protogen-generated PigeonWire.encodeRelayGreeting* encoders in
// WireGen.swift — there is no hand-rolled handshake builder. See the
// register / listen / connect static methods above.

#endif
