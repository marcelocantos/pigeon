// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Idiomatic Swift façade over the libpigeon v2 session API
// (pigeon_session / pigeon_stream / pigeon_datagram in pigeon.h;
// docs/protocol-v2.md sections 11-12). This is the Swift counterpart
// to cwire/session.go in Go.
//
// A session exists only after a completed handshake: there is no
// initialiser that takes key material and no plaintext mode (🎯T73
// decision 7). A client builds one from a stored pairing record with
// `PigeonSession.connect` (pigeon_session_connect); a backend accepts
// them from a `PigeonListener` (pigeon_session_accept). Tests build
// sessions with `handshakePair`, which runs a real in-memory Noise
// handshake. Pairing (Pairing.swift) is a separate type with no record
// layer.

import CPigeon
import Foundation
import PigeonCore

// MARK: - Errors

public enum PigeonSessionError: LocalizedError {
    case sessionInit(Int32)
    case openStream(Int32)
    case acceptStream(Int32)
    case unknownDatagramChannel(String)
    case streamSend(Int32)
    case streamRecv(Int32)
    case streamClose(Int32)
    case datagramSend(Int32)
    case datagramRecv(Int32)
    case nameTooLong(String)
    case channelInit
    case bufferTooSmall(Int)
    case connectFailed(Int32)
    case noPrimary
    /// The peer closed its direction with a verified close record.
    case endOfStream
    /// The stream ended without a close record (docs/protocol-v2.md 11.7).
    case truncated
    /// Session handshake (backend): no pairing record for the client.
    case unknownPeer
    /// The session's close failed, or the peer's close record never came.
    case close(Int32)
    /// The session, the stream or the listener was closed locally; a call
    /// that was waiting on it ends with this.
    case closed

    public var errorDescription: String? {
        switch self {
        case .sessionInit(let rc):
            return "session handshake failed (rc=\(rc))"
        case .openStream(let rc):
            return "pigeon_session_open_stream failed (rc=\(rc))"
        case .acceptStream(let rc):
            return "pigeon_session_accept_incoming_stream failed (rc=\(rc))"
        case .unknownDatagramChannel(let name):
            return "no datagram channel named '\(name)'"
        case .streamSend(let rc):
            return "pigeon_stream_send failed (rc=\(rc))"
        case .streamRecv(let rc):
            return "pigeon_stream_recv failed (rc=\(rc))"
        case .streamClose(let rc):
            return "pigeon_stream_close failed (rc=\(rc))"
        case .datagramSend(let rc):
            return "pigeon_datagram_send failed (rc=\(rc))"
        case .datagramRecv(let rc):
            return "pigeon_datagram_recv failed (rc=\(rc))"
        case .nameTooLong(let s):
            return "name too long for libpigeon: '\(s)'"
        case .channelInit:
            return "channel initialisation failed"
        case .bufferTooSmall(let needed):
            return "receive buffer too small (need \(needed) bytes)"
        case .connectFailed(let rc):
            return "session handshake failed (rc=\(rc))"
        case .noPrimary:
            return "session has no primary stream bound"
        case .endOfStream:
            return "end of stream (peer closed)"
        case .truncated:
            return "stream truncated (ended without a close record)"
        case .unknownPeer:
            return "no pairing record for the connecting peer"
        case .close(let rc):
            return "session close failed (rc=\(rc))"
        case .closed:
            return "closed locally"
        }
    }
}

// MARK: - DatagramChannelDef

/// A pre-declared datagram channel name → id mapping. Both peers
/// must declare an identical list at session-init time.
public struct DatagramChannelDef: Sendable, Hashable {
    public var name: String
    public var channelID: UInt64

    public init(name: String, channelID: UInt64) {
        self.name = name
        self.channelID = channelID
    }
}

// MARK: - PigeonSession

/// How long a graceful close waits for the peer's close record before it
/// closes the transport (the Go SDK's closeLinger).
private let closeLinger = 1.0

/// The C session, its end and the transport it runs on. The watcher
/// thread holds this, not the `PigeonSession`, so the session object can
/// go away (ending the watcher) while the thread is still inside the C
/// core; the C session is freed after the last holder.
private final class SessionCore: @unchecked Sendable {
    let ptr: OpaquePointer
    // Closes the transport after the session is freed (an Ngtcp2Transport
    // the session owns); a no-op for borrowed transports. Closing a
    // transport wakes every call parked in it, so it is also how a
    // session ends a receive in progress.
    let closeTransport: () -> Void
    // The transport's and the identity's owners: the watcher thread can be
    // inside the transport until it has been closed, so they must outlive
    // it, whatever happens to the `PigeonSession`.
    private let anchors: [AnyObject]

    private let lock = NSLock()
    private let watcherDone = DispatchGroup()
    private var ended: Int32?                // the watcher's result, once it has one
    private var waiters: [CheckedContinuation<Int32, Never>] = []
    private(set) var watching = false

    init(ptr: OpaquePointer, anchors: [AnyObject], closeTransport: @escaping () -> Void) {
        self.ptr = ptr
        self.anchors = anchors
        self.closeTransport = closeTransport
    }

    deinit {
        // Wipes every key and frees the session, then closes a transport
        // the session owns. Streams and datagrams hold a strong reference
        // to their session, so none outlive it.
        pigeon_session_free(ptr)
        closeTransport()
    }

    /// Reads the primary stream from now on, on a thread of its own (the
    /// read parks in the transport until the peer's close record, the
    /// connection's end or a record the primary stream may not carry,
    /// docs/protocol-v2.md section 11.4, which aborts the session when it
    /// arrives, not at close). The peer's close record is answered with
    /// this side's, so a peer that waits for it can close knowing nothing
    /// it sent was lost.
    func startWatcher() {
        lock.lock()
        watching = true
        lock.unlock()
        watcherDone.enter()
        let t = Thread { [self] in
            let rc = pigeon_session_await_close(ptr)
            if rc == PIGEON_OK { _ = pigeon_session_close(ptr) }
            finish(rc)
        }
        t.stackSize = 4 * 1024 * 1024
        t.name = "com.pigeon.SessionWatcher"
        t.start()
    }

    private func finish(_ rc: Int32) {
        lock.lock()
        ended = rc
        let ws = waiters
        waiters = []
        lock.unlock()
        watcherDone.leave()
        for w in ws { w.resume(returning: rc) }
    }

    /// Waits up to `seconds` for the watcher to end (the peer's close
    /// record, or the connection's end). A graceful close does this before
    /// it closes the transport, so the peer's answering close record is
    /// read, not cut off.
    func waitForEnd(seconds: Double) {
        _ = watcherDone.wait(timeout: .now() + seconds)
    }

    /// The watcher's result: PIGEON_OK for the peer's close record, an
    /// error code for any other end. Waits for it.
    func awaitEnd() async -> Int32 {
        await withCheckedContinuation { (cont: CheckedContinuation<Int32, Never>) in
            lock.lock()
            if let rc = ended {
                lock.unlock()
                cont.resume(returning: rc)
            } else {
                waiters.append(cont)
                lock.unlock()
            }
        }
    }
}

/// One end-to-end association between two peers, built from a finished
/// handshake. Owns the C session; streams and datagrams refer back to
/// it.
///
/// The receives of a session's streams and datagram channels, `accept`
/// and `close` each run on a thread of their own, so a receive parked in
/// the transport never holds up a `close` or a send. The sends and stream
/// opens share one worker thread.
public final class PigeonSession: @unchecked Sendable {
    private let core: SessionCore
    // The opaque C session (pigeon_session *).
    fileprivate var sessionPtr: OpaquePointer { core.ptr }

    // Sends and stream opens run on this worker thread so blocking
    // transport calls stay off Swift's cooperative pool.
    private let worker: BigStackWorker

    // Strong references that keep the transports' userdata alive for
    // as long as the session.
    private let transportAnchors: [AnyObject]

    private let closeLock = NSLock()
    private var closingFlag = false

    init(adopting ptr: OpaquePointer, transportAnchors: [AnyObject],
         worker: BigStackWorker = BigStackWorker(),
         closeTransport: @escaping () -> Void = {},
         watchPrimary: Bool = false) {
        self.core = SessionCore(ptr: ptr, anchors: transportAnchors, closeTransport: closeTransport)
        self.worker = worker
        self.transportAnchors = transportAnchors
        if watchPrimary { core.startWatcher() }
    }

    private func markClosing() {
        closeLock.lock()
        closingFlag = true
        closeLock.unlock()
    }

    /// True once `close()` has begun: every call parked on this session
    /// then ends with `PigeonSessionError.closed`.
    fileprivate var isClosing: Bool {
        closeLock.lock()
        defer { closeLock.unlock() }
        return closingFlag
    }

    /// Client: dial connect:<peer instance ID> on the record's relay (or
    /// `relayURL`) and run the protocol v2 session handshake as the
    /// initiator (docs/protocol-v2.md section 10), with `record`'s
    /// pairing secret as the psk and `identity` as the static key. Returns
    /// once message 2 has decrypted and the confirm record is sent.
    ///
    /// `route` (0...128 bytes of UTF-8, no NUL) selects a service under a
    /// multi-service backend; it travels only inside the encrypted
    /// handshake. Both peers must declare the same `datagramChannels`.
    public static func connect(
        record: PairingRecord,
        identity: PigeonIdentity,
        route: String = "",
        relayURL: String? = nil,
        datagramChannels: [DatagramChannelDef] = [],
        tls: RelayTLS = RelayTLS(),
        timeoutMs: Int32 = 0
    ) async throws -> PigeonSession {
        let peer = try identity.peer(of: record)
        guard peer.isInitiator else { throw PigeonPairingError.malformedRecord }
        let (host, port) = try relayEndpoint(relayURL ?? peer.relayURL)
        let dgArray = try datagramDefs(datagramChannels)
        let worker = BigStackWorker()
        let result: Result<PigeonSession, Error> = await worker.run {
            Result {
                let transport = try Ngtcp2Transport(
                    host: host, port: port, role: .connect(peerInstanceID: peer.peerInstanceID),
                    tls: tls, timeoutMs: timeoutMs)
                let primary: OpaquePointer
                do {
                    primary = try transport.primaryHandle()
                } catch {
                    transport.close()
                    throw error
                }
                var rec = pigeon_pairing_record()
                defer { pigeon_pairing_record_wipe(&rec) }
                guard identity.decode(record, into: &rec) == PIGEON_OK else {
                    transport.close()
                    throw PigeonPairingError.malformedRecord
                }
                guard let challenge = transport.admitChallenge else {
                    transport.close()
                    throw PigeonSessionError.connectFailed(PIGEON_ERR)
                }
                var out: OpaquePointer? = nil
                let rc: Int32 = identity.withStaticKey { key in
                    transport.withCTransport { t in
                        route.withCString { routeC in
                            withUnsafePointer(to: &rec) { recPtr in
                                dgArray.withUnsafeBufferPointer { dg in
                                  challenge.withUnsafeBytes { ch in
                                    var args = pigeon_session_handshake_args()
                                    args.identity = key
                                    args.record = recPtr
                                    args.route = routeC
                                    // The relay's admission challenge (section 5.5).
                                    args.challenge = ch.bindMemory(to: UInt8.self).baseAddress
                                    args.transport = t
                                    args.primary = primary
                                    args.datagrams = datagramChannels.isEmpty ? nil : dg.baseAddress
                                    args.datagram_count = datagramChannels.count
                                    return pigeon_session_connect(&args, &out)
                                  }
                                }
                            }
                        }
                    }
                }
                guard rc == PIGEON_OK, let out else {
                    transport.close()
                    throw PigeonSessionError.connectFailed(rc)
                }
                return PigeonSession(adopting: out, transportAnchors: [transport, identity],
                                     worker: worker, closeTransport: { transport.close() },
                                     watchPrimary: true)
            }
        }
        return try result.get()
    }

    /// TEST ONLY. Runs a complete Noise_IKpsk2 session handshake (fresh
    /// static keys and psk; `pigeon_test_session_pair`) between two
    /// connected transports and returns the initiator's and the
    /// responder's sessions. Both transports stay retained by the
    /// sessions.
    public static func handshakePair(
        initiator: PigeonTransport,
        responder: PigeonTransport,
        datagramChannels: [DatagramChannelDef] = []
    ) throws -> (initiator: PigeonSession, responder: PigeonSession) {
        let dgArray = try datagramDefs(datagramChannels)
        var ini: OpaquePointer? = nil
        var res: OpaquePointer? = nil
        let rc: Int32 = initiator.withCTransport { ti in
            responder.withCTransport { tr in
                dgArray.withUnsafeBufferPointer { dgBuf -> Int32 in
                    var args = pigeon_test_session_pair_args()
                    args.initiator = ti
                    args.responder = tr
                    args.datagrams = datagramChannels.isEmpty ? nil : dgBuf.baseAddress
                    args.datagram_count = datagramChannels.count
                    return pigeon_test_session_pair(&args, &ini, &res)
                }
            }
        }
        guard rc == 0, let ini, let res else {
            throw PigeonSessionError.sessionInit(rc)
        }
        return (PigeonSession(adopting: ini, transportAnchors: [initiator]),
                PigeonSession(adopting: res, transportAnchors: [responder]))
    }

    // Translate the Swift datagram channel list into a contiguous array
    // of pigeon_dgchannel_def. Names are zero-padded into the fixed
    // 64-byte buffer (PIGEON_MAX_NAME_LEN, including the NUL).
    static func datagramDefs(_ chans: [DatagramChannelDef]) throws -> [pigeon_dgchannel_def] {
        var dgArray = [pigeon_dgchannel_def](repeating: pigeon_dgchannel_def(),
                                             count: max(1, chans.count))
        for (i, d) in chans.enumerated() {
            let bytes = Array(d.name.utf8)
            if bytes.count >= Int(PIGEON_MAX_NAME_LEN) {
                throw PigeonSessionError.nameTooLong(d.name)
            }
            withUnsafeMutableBytes(of: &dgArray[i].name) { dest in
                dest.copyBytes(from: bytes)
            }
            dgArray[i].channel_id = d.channelID
        }
        return dgArray
    }

    deinit {
        // A watcher still reading the primary stream ends with its
        // transport; the C session is freed when it has.
        if core.watching { core.closeTransport() }
    }

    /// True once the session aborted (a forged or malformed record).
    public var isAborted: Bool { pigeon_session_aborted(sessionPtr) }

    /// InstanceID of the peer, computed from its authenticated static
    /// key (never read from the wire).
    public var peerInstanceID: String {
        pigeon_session_peer_instance_id(sessionPtr).map { String(cString: $0) } ?? ""
    }

    /// The peer's authenticated static public key (32 bytes).
    public var peerStaticPublic: Data {
        var out = [UInt8](repeating: 0, count: Int(PIGEON_NOISE_KEY_LEN))
        _ = pigeon_session_peer_static(sessionPtr, &out)
        return Data(out)
    }

    /// The route the client selected in its handshake; "" for the default
    /// service.
    public var route: String {
        pigeon_session_route(sessionPtr).map { String(cString: $0) } ?? ""
    }

    /// Close gracefully (docs/protocol-v2.md section 13): send the close
    /// record on the primary stream, then FIN it, and close the transport
    /// (which waits up to a second for the peer's end first). Idempotent.
    ///
    /// It does not wait behind a receive parked in the transport: that
    /// receive, and every other call in progress, ends with
    /// `PigeonSessionError.closed`.
    public func close() async throws {
        markClosing()
        let core = self.core
        let rc: Int32 = await BigStackWorker().run {
            let rc = pigeon_session_close(core.ptr)
            if core.watching {
                // The peer answers a close record with its own; the watcher
                // reads it. Closing the transport first would cut it off.
                core.waitForEnd(seconds: closeLinger)
                // Wakes the watcher, if the peer never answered, and every
                // call parked in the transport. A session without a watcher
                // (the test pairs) has no blocking transport.
                core.closeTransport()
            }
            return rc
        }
        if rc != PIGEON_OK { throw PigeonSessionError.close(rc) }
    }

    /// Wait for the peer's close record on the primary stream. Throws
    /// `.close` with the core's status if the connection ended without
    /// one, or if a record the primary stream may not carry aborted the
    /// session.
    public func awaitClose() async throws {
        let rc: Int32
        if core.watching {
            rc = await core.awaitEnd()
        } else {
            let core = self.core
            rc = await BigStackWorker().run { pigeon_session_await_close(core.ptr) }
        }
        if rc != PIGEON_OK { throw PigeonSessionError.close(rc) }
    }

    // MARK: Streams

    /// Open a new named stream toward the peer. The name (1...64 bytes
    /// of UTF-8) travels only inside the stream's first sealed record.
    public func openStream(name: String) async throws -> PigeonStream {
        if name.utf8.count > 64 {
            throw PigeonSessionError.nameTooLong(name)
        }
        let (rc, ptr): (Int32, OpaquePointer?) = await worker.run {
            var out: OpaquePointer? = nil
            let rc = name.withCString { pigeon_session_open_stream(self.sessionPtr, $0, &out) }
            return (rc, out)
        }
        guard rc == 0, let ptr else { throw PigeonSessionError.openStream(rc) }
        return PigeonStream(parent: self, ptr: ptr, worker: worker)
    }

    /// Accept the next peer-opened stream with this name. Streams with
    /// other names are buffered for later calls.
    public func acceptStream(name: String) async throws -> PigeonStream {
        // A wait for the peer's stream has a thread of its own: it would
        // hold every send behind it on the shared worker.
        let (rc, ptr): (Int32, OpaquePointer?) = await BigStackWorker().run {
            var out: OpaquePointer? = nil
            let rc = name.withCString {
                pigeon_session_accept_incoming_stream(self.sessionPtr, $0, &out)
            }
            return (rc, out)
        }
        guard rc == 0, let ptr else {
            throw isClosing ? PigeonSessionError.closed : PigeonSessionError.acceptStream(rc)
        }
        return PigeonStream(parent: self, ptr: ptr, worker: worker)
    }

    // MARK: Datagrams

    /// Look up a pre-declared datagram channel by name. Returns a
    /// `PigeonDatagram` that seals and frames each send.
    public func datagram(named name: String) throws -> PigeonDatagram {
        let dgPtr = UnsafeMutablePointer<pigeon_datagram>.allocate(capacity: 1)
        dgPtr.initialize(to: pigeon_datagram())
        let rc = name.withCString { cstr -> Int32 in
            pigeon_session_get_datagram(sessionPtr, cstr, dgPtr)
        }
        if rc != 0 {
            dgPtr.deinitialize(count: 1)
            dgPtr.deallocate()
            throw PigeonSessionError.unknownDatagramChannel(name)
        }
        return PigeonDatagram(parent: self, ptr: dgPtr, worker: worker)
    }
}

// MARK: - PigeonStream

/// The lifetime of one C stream: it is freed (keys wiped, transport handle
/// and QUIC stream slot returned) once the application has closed it or
/// dropped it and no call is inside it.
private final class StreamRef: @unchecked Sendable {
    private let lock = NSLock()
    private var ptr: OpaquePointer?
    private var calls = 0
    private var closing = false

    init(_ ptr: OpaquePointer) { self.ptr = ptr }

    deinit { if let p = ptr { pigeon_stream_free(p) } }

    /// The stream for one call, which must `leave()`; nil once the stream
    /// is closed.
    func enter() -> OpaquePointer? {
        lock.lock()
        defer { lock.unlock() }
        guard !closing, let p = ptr else { return nil }
        calls += 1
        return p
    }

    func leave() {
        lock.lock()
        calls -= 1
        let free = closing && calls == 0 ? ptr : nil
        if free != nil { ptr = nil }
        lock.unlock()
        if let p = free { pigeon_stream_free(p) }
    }

    var isClosing: Bool {
        lock.lock()
        defer { lock.unlock() }
        return closing
    }

    /// Starts the close: later calls are refused. Returns the stream and
    /// whether a call is inside it, or nil if it was already closing. The
    /// stream stays valid until `finishClose`.
    func beginClose() -> (ptr: OpaquePointer, busy: Bool)? {
        lock.lock()
        defer { lock.unlock() }
        guard !closing, let p = ptr else { return nil }
        closing = true
        return (p, calls > 0)
    }

    /// Gives the stream up: freed now, or by the last call to leave.
    func finishClose() {
        lock.lock()
        let free = calls == 0 ? ptr : nil
        if free != nil { ptr = nil }
        lock.unlock()
        if let p = free { pigeon_stream_free(p) }
    }
}

/// A bidirectional stream of sealed application messages.
///
/// Finish with a stream by calling `close()`: it returns the stream's QUIC
/// slot to the peer even if the peer's direction was never read to its
/// end. A QUIC peer may have only 100 incoming streams open, and a slot
/// returns only once the stream has been read to its end or closed.
public final class PigeonStream: @unchecked Sendable {
    private let parent: PigeonSession
    private let ref: StreamRef
    private let worker: BigStackWorker
    private let recvLock = NSLock()
    private var recvWorkerStore: BigStackWorker?

    fileprivate init(parent: PigeonSession, ptr: OpaquePointer, worker: BigStackWorker) {
        self.parent = parent
        self.ref = StreamRef(ptr)
        self.worker = worker
    }

    // A receive parks in the transport until the peer sends, so it has a
    // thread of its own: on the session's worker it would hold every send
    // behind it, and `close` could not wake it.
    private var recvWorker: BigStackWorker {
        recvLock.lock()
        defer { recvLock.unlock() }
        if let w = recvWorkerStore { return w }
        let w = BigStackWorker()
        recvWorkerStore = w
        return w
    }

    deinit {
        // Freed before the session it belongs to.
        _ = ref.beginClose()
        ref.finishClose()
    }

    /// The stream's name.
    public var name: String {
        guard let p = ref.enter() else { return "" }
        defer { ref.leave() }
        return String(cString: pigeon_stream_name(p))
    }

    public func send(_ data: Data) async throws {
        let rc: Int32 = await worker.run {
            guard let p = self.ref.enter() else { return Int32.min }
            defer { self.ref.leave() }
            return data.withUnsafeBytes { rb -> Int32 in
                let base = rb.bindMemory(to: UInt8.self).baseAddress
                return pigeon_stream_send(p, base, data.count)
            }
        }
        if rc == Int32.min { throw PigeonSessionError.closed }
        if rc != 0 {
            throw PigeonSessionError.streamSend(rc)
        }
    }

    /// Receive the next message. Throws `.endOfStream` after the peer's
    /// verified close record and `.truncated` if the stream ended
    /// without one. A receive in progress when the stream or its session
    /// is closed locally throws `.closed`.
    public func recv() async throws -> Data {
        let result: Result<Data, PigeonSessionError> = await recvWorker.run {
            guard let p = self.ref.enter() else { return .failure(.closed) }
            defer { self.ref.leave() }
            let cap = Int(PIGEON_MAX_MSG)
            let buf = UnsafeMutablePointer<UInt8>.allocate(capacity: cap)
            defer { buf.deallocate() }
            let n = pigeon_stream_recv(p, buf, cap)
            if n == PIGEON_ERR_EOF { return .failure(.endOfStream) }
            if n == PIGEON_ERR_TRUNCATED { return .failure(.truncated) }
            if n < 0 {
                // A local close ends the receive by resetting the stream or
                // closing the transport: say that, not a reset.
                if self.ref.isClosing || self.parent.isClosing { return .failure(.closed) }
                return .failure(.streamRecv(n))
            }
            return .success(Data(bytes: buf, count: Int(n)))
        }
        return try result.get()
    }

    /// Async sequence of incoming messages. Yields each message as
    /// `Data`; finishes cleanly at the peer's close record and throws on
    /// any other error.
    public var messages: AsyncThrowingStream<Data, Error> {
        AsyncThrowingStream { cont in
            let task = Task { [self] in
                while !Task.isCancelled {
                    do {
                        let m = try await self.recv()
                        cont.yield(m)
                    } catch PigeonSessionError.endOfStream {
                        cont.finish()
                        return
                    } catch {
                        cont.finish(throwing: error)
                        return
                    }
                }
                cont.finish()
            }
            cont.onTermination = { _ in task.cancel() }
        }
    }

    /// End this side's direction: a close record, then FIN. The stream
    /// stays readable. Its QUIC slot returns to the peer only once it has
    /// been read to its end (or closed with `close()`).
    public func closeWrite() throws {
        guard let p = ref.enter() else { return }
        defer { ref.leave() }
        let rc = pigeon_stream_close_write(p)
        // A close record the peer's stop (STOP_SENDING) kept from being sent is
        // not a failure: the direction is over either way.
        if rc != 0 && rc != PIGEON_ERR { throw PigeonSessionError.streamClose(rc) }
    }

    /// Finish the stream in both directions: this side's close record and
    /// FIN go out if they have not, the stream stops reading (a peer still
    /// sending is told to stop, and its QUIC slot for the stream returns
    /// even if its direction was never read to its end), and the stream's
    /// keys and transport handle are released now. A receive in progress
    /// throws `.closed`; later calls throw `.closed`. A close record the
    /// peer's stop kept from being sent is not an error. Idempotent.
    public func close() throws {
        guard let (p, busy) = ref.beginClose() else { return }
        // With a call inside the stream the close resets it, which ends
        // that call; otherwise the close record and FIN go out first.
        let rc = busy ? pigeon_stream_reset(p) : pigeon_stream_close_write(p)
        ref.finishClose()
        if rc != 0 && rc != PIGEON_ERR { throw PigeonSessionError.streamClose(rc) }
    }

    /// Abort the stream (RESET_STREAM).
    public func reset() throws {
        guard let p = ref.enter() else { return }
        defer { ref.leave() }
        let rc = pigeon_stream_reset(p)
        if rc != 0 { throw PigeonSessionError.streamClose(rc) }
    }
}

// MARK: - PigeonDatagram

/// One named datagram channel within a session. Each `send` seals the
/// payload with the channel ID and fragment header inside the
/// ciphertext; the relay forwards it opaquely.
public final class PigeonDatagram: @unchecked Sendable {
    private let parent: PigeonSession
    private let ptr: UnsafeMutablePointer<pigeon_datagram>
    private let worker: BigStackWorker
    // A receive parks in the transport until a datagram arrives: it has a
    // thread of its own, so a send and `close` never wait behind it.
    private let recvWorker = BigStackWorker()

    fileprivate init(parent: PigeonSession,
                     ptr: UnsafeMutablePointer<pigeon_datagram>,
                     worker: BigStackWorker) {
        self.parent = parent
        self.ptr = ptr
        self.worker = worker
    }

    deinit {
        ptr.deinitialize(count: 1)
        ptr.deallocate()
    }

    public func send(_ payload: Data) async throws {
        let rc: Int32 = await worker.run {
            payload.withUnsafeBytes { rb -> Int32 in
                let base = rb.bindMemory(to: UInt8.self).baseAddress
                return pigeon_datagram_send(self.ptr, base, payload.count)
            }
        }
        if rc != 0 {
            throw PigeonSessionError.datagramSend(rc)
        }
    }

    /// One delivered piece of a logical datagram message (🎯T59). Whole
    /// messages arrive as a single part with `index == 0` and `total == 1`.
    public struct Part: Sendable {
        public let msgID: UInt32
        public let index: UInt16
        public let total: UInt16
        public let payload: Data
    }

    /// Receive the next part on this named channel as soon as its QUIC
    /// datagram arrives (no library reassembly). A datagram of a different
    /// channel is held by the core for that channel's receive, so this
    /// never returns nil: the optional is kept for source compatibility.
    public func recv() async throws -> Part? {
        enum Outcome { case ok(Part), fail(Int32) }
        let outcome: Outcome = await recvWorker.run {
            let buf = UnsafeMutablePointer<UInt8>.allocate(capacity: Int(PIGEON_MAX_MSG))
            defer { buf.deallocate() }
            var part = pigeon_datagram_part()
            let n = pigeon_datagram_recv(self.ptr, buf, Int(PIGEON_MAX_MSG), &part)
            if n < 0 { return .fail(n) }
            return .ok(Part(
                msgID: part.msg_id,
                index: part.index,
                total: part.total,
                payload: Data(bytes: buf, count: Int(n))))
        }
        switch outcome {
        case .ok(let p): return p
        case .fail(let rc):
            // A local close ends the receive by closing the transport.
            throw parent.isClosing ? PigeonSessionError.closed : PigeonSessionError.datagramRecv(rc)
        }
    }
}
