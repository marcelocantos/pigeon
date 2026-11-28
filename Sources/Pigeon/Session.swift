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
// decision 7). Tests build sessions with `handshakePair`, which runs a
// real in-memory Noise handshake. Pairing runs on a `PigeonPairingPipe`,
// a separate type with no record layer.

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
    case pairingPipe(Int32)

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
            return "pigeon_connect_on_transport failed (rc=\(rc))"
        case .noPrimary:
            return "session has no primary stream bound"
        case .endOfStream:
            return "end of stream (peer closed)"
        case .truncated:
            return "stream truncated (ended without a close record)"
        case .pairingPipe(let rc):
            return "pairing pipe call failed (rc=\(rc))"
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

/// One end-to-end association between two peers, built from a finished
/// handshake. Owns the C session; streams and datagrams refer back to
/// it.
public final class PigeonSession: @unchecked Sendable {
    // The opaque C session (pigeon_session *).
    fileprivate let sessionPtr: OpaquePointer

    // Calls into libpigeon run on this worker thread so blocking
    // transport calls stay off Swift's cooperative pool.
    private let worker: BigStackWorker

    // Strong references that keep the transports' userdata alive for
    // as long as the session.
    private let transportAnchors: [AnyObject]

    private init(adopting ptr: OpaquePointer, transportAnchors: [AnyObject]) {
        self.sessionPtr = ptr
        self.worker = BigStackWorker()
        self.transportAnchors = transportAnchors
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
    private static func datagramDefs(_ chans: [DatagramChannelDef]) throws -> [pigeon_dgchannel_def] {
        var dgArray = [pigeon_dgchannel_def](repeating: pigeon_dgchannel_def(),
                                             count: max(1, chans.count))
        for (i, d) in chans.enumerated() {
            let bytes = Array(d.name.utf8)
            if bytes.count >= 64 {
                throw PigeonSessionError.nameTooLong(d.name)
            }
            withUnsafeMutableBytes(of: &dgArray[i].name) { rawDest in
                let dest = rawDest.bindMemory(to: UInt8.self).baseAddress!
                bytes.withUnsafeBufferPointer { src in
                    if let s = src.baseAddress { memcpy(dest, s, bytes.count) }
                }
            }
            dgArray[i].channel_id = d.channelID
        }
        return dgArray
    }

    deinit {
        // Wipes every key and frees the session. Streams and datagrams
        // hold a strong reference to their session, so none outlive it.
        pigeon_session_free(sessionPtr)
    }

    /// True once the session aborted (a forged or malformed record).
    public var isAborted: Bool { pigeon_session_aborted(sessionPtr) }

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
        let (rc, ptr): (Int32, OpaquePointer?) = await worker.run {
            var out: OpaquePointer? = nil
            let rc = name.withCString {
                pigeon_session_accept_incoming_stream(self.sessionPtr, $0, &out)
            }
            return (rc, out)
        }
        guard rc == 0, let ptr else { throw PigeonSessionError.acceptStream(rc) }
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

/// A bidirectional stream of sealed application messages.
public final class PigeonStream: @unchecked Sendable {
    private let parent: PigeonSession
    private let ptr: OpaquePointer
    private let worker: BigStackWorker

    fileprivate init(parent: PigeonSession, ptr: OpaquePointer, worker: BigStackWorker) {
        self.parent = parent
        self.ptr = ptr
        self.worker = worker
    }

    deinit {
        pigeon_stream_free(ptr)
    }

    /// The stream's name.
    public var name: String { String(cString: pigeon_stream_name(ptr)) }

    public func send(_ data: Data) async throws {
        let rc: Int32 = await worker.run {
            data.withUnsafeBytes { rb -> Int32 in
                let base = rb.bindMemory(to: UInt8.self).baseAddress
                return pigeon_stream_send(self.ptr, base, data.count)
            }
        }
        if rc != 0 {
            throw PigeonSessionError.streamSend(rc)
        }
    }

    /// Receive the next message. Throws `.endOfStream` after the peer's
    /// verified close record and `.truncated` if the stream ended
    /// without one.
    public func recv() async throws -> Data {
        let result: Result<Data, PigeonSessionError> = await worker.run {
            let cap = Int(PIGEON_MAX_MSG)
            let buf = UnsafeMutablePointer<UInt8>.allocate(capacity: cap)
            defer { buf.deallocate() }
            let n = pigeon_stream_recv(self.ptr, buf, cap)
            if n == PIGEON_ERR_EOF { return .failure(.endOfStream) }
            if n == PIGEON_ERR_TRUNCATED { return .failure(.truncated) }
            if n < 0 { return .failure(.streamRecv(n)) }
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

    /// End this side's direction: a close record, then FIN.
    public func close() throws {
        let rc = pigeon_stream_close_write(ptr)
        if rc != 0 { throw PigeonSessionError.streamClose(rc) }
    }

    /// Abort the stream (RESET_STREAM).
    public func reset() throws {
        let rc = pigeon_stream_reset(ptr)
        if rc != 0 { throw PigeonSessionError.streamClose(rc) }
    }
}

// MARK: - PigeonPairingPipe

/// The primary stream of a pairing connection before any session
/// exists (`pigeon_pairing_pipe`). It is not a session and has no
/// record layer: it carries the pairing ceremony, which does its own
/// cryptography (the v1 ceremony today, the v2 pairing handshake from
/// 🎯T73.5).
public final class PigeonPairingPipe: @unchecked Sendable {
    private var pipe = pigeon_pairing_pipe()
    private let worker = BigStackWorker()
    private let transportAnchor: PigeonTransport

    /// Bind to a bridged primary stream and send the v1 arrival marker.
    public init(transport: PigeonTransport, primaryHandle: OpaquePointer) throws {
        self.transportAnchor = transport
        let rc: Int32 = transport.withCTransport { t in
            pigeon_pairing_pipe_connect(&pipe, t, primaryHandle)
        }
        if rc != 0 { throw PigeonSessionError.pairingPipe(rc) }
    }

    public func send(_ data: Data) async throws {
        let rc: Int32 = await worker.run {
            data.withUnsafeBytes { rb -> Int32 in
                let base = rb.bindMemory(to: UInt8.self).baseAddress
                return pigeon_pairing_pipe_send(&self.pipe, base, data.count)
            }
        }
        if rc != 0 { throw PigeonSessionError.pairingPipe(rc) }
    }

    public func recv() async throws -> Data {
        let result: Result<Data, PigeonSessionError> = await worker.run {
            let cap = Int(PIGEON_MAX_MSG)
            let buf = UnsafeMutablePointer<UInt8>.allocate(capacity: cap)
            defer { buf.deallocate() }
            let n = pigeon_pairing_pipe_recv(&self.pipe, buf, cap)
            if n < 0 { return .failure(.pairingPipe(n)) }
            return .success(Data(bytes: buf, count: Int(n)))
        }
        return try result.get()
    }

    /// FIN the primary stream.
    public func close() {
        if let closeFn = pipe.transport.close_stream {
            _ = closeFn(pipe.transport.userdata, pipe.primary)
        }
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
    /// datagram arrives (no library reassembly). If the next inbound
    /// datagram is for a different channel, returns nil so the caller
    /// can re-dispatch (`pigeon_datagram_recv` returns -2 for wrong channel).
    public func recv() async throws -> Part? {
        enum Outcome { case ok(Part), notForMe, fail(Int32) }
        let outcome: Outcome = await worker.run {
            let buf = UnsafeMutablePointer<UInt8>.allocate(capacity: Int(PIGEON_MAX_MSG))
            defer { buf.deallocate() }
            var part = pigeon_datagram_part()
            let n = pigeon_datagram_recv(self.ptr, buf, Int(PIGEON_MAX_MSG), &part)
            if n == PIGEON_ERR_WRONG_CHANNEL { return .notForMe }
            if n < 0 { return .fail(n) }
            return .ok(Part(
                msgID: part.msg_id,
                index: part.index,
                total: part.total,
                payload: Data(bytes: buf, count: Int(n))))
        }
        switch outcome {
        case .ok(let p): return p
        case .notForMe: return nil
        case .fail(let rc): throw PigeonSessionError.datagramRecv(rc)
        }
    }
}
