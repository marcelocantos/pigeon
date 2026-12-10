// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Backend side of protocol v2 reconnect (docs/protocol-v2.md section 10):
// a register control connection for the backend's key-derived instance
// ID, and one bridged `listen` connection per accepted client, on which
// the C core runs the session handshake as the responder
// (pigeon_session_accept). The Swift counterpart of pigeon.Register /
// Listener.Accept in Go, which bind the same C entry point.

import CPigeon
import Foundation
import PigeonCore

/// A backend's acceptor for paired clients.
public final class PigeonListener: @unchecked Sendable {
    /// The instance ID this backend serves: InstanceID(identity).
    public let instanceID: String

    private let identity: PigeonIdentity
    private let control: Ngtcp2Transport
    private let lookup: LookupBox
    private let datagramChannels: [DatagramChannelDef]
    private let host: String
    private let port: String
    private let relayToken: String?
    private let tls: RelayTLS
    private let timeoutMs: Int32

    // The listen transports whose `accept` is parked waiting for a client,
    // so `close()` can end them.
    private let acceptLock = NSLock()
    private var isClosed = false
    private var parked: [ObjectIdentifier: Ngtcp2Transport] = [:]

    private init(identity: PigeonIdentity, control: Ngtcp2Transport, lookup: LookupBox,
                 datagramChannels: [DatagramChannelDef], host: String, port: String,
                 relayToken: String?, tls: RelayTLS, timeoutMs: Int32) {
        self.instanceID = control.instanceID
        self.identity = identity
        self.control = control
        self.lookup = lookup
        self.datagramChannels = datagramChannels
        self.host = host
        self.port = port
        self.relayToken = relayToken
        self.tls = tls
        self.timeoutMs = timeoutMs
        // Answer the relay's admit requests (docs/protocol-v2.md section
        // 5.5) until the control connection closes: a client reaches a
        // parked listen only once its message 1 carries the relay's
        // challenge and comes from a key with a pairing record.
        startAdmission(control: control, anchors: [identity, lookup]) { serve in
            identity.withStaticKey { key in
                var args = pigeon_session_admit_args()
                args.identity = key
                args.lookup = lookupTrampoline
                args.lookup_userdata = Unmanaged.passUnretained(lookup).toOpaque()
                return withUnsafeMutablePointer(to: &args) { a in
                    serve(pigeon_session_admit_check, UnsafeMutableRawPointer(a))
                }
            }
        }
    }

    /// Register `identity`'s instance on `relayURL` (proving ownership of
    /// its key to the relay). `pairing` returns the stored responder
    /// record for a connecting client, given InstanceID of the client's
    /// authenticated static key, or nil to refuse it.
    public static func register(
        relayURL: String,
        identity: PigeonIdentity,
        relayToken: String? = nil,
        datagramChannels: [DatagramChannelDef] = [],
        tls: RelayTLS = RelayTLS(),
        timeoutMs: Int32 = 0,
        pairing: @escaping @Sendable (_ peerInstanceID: String) -> PairingRecord?
    ) async throws -> PigeonListener {
        let (host, port) = try relayEndpoint(relayURL)
        _ = try PigeonSession.datagramDefs(datagramChannels)
        let worker = BigStackWorker()
        let result: Result<PigeonListener, Error> = await worker.run {
            Result {
                let control = try Ngtcp2Transport(
                    host: host, port: port,
                    role: .register(selfInstanceID: identity.instanceID, token: relayToken),
                    identity: identity, tls: tls,
                    timeoutMs: timeoutMs)
                return PigeonListener(
                    identity: identity, control: control,
                    lookup: LookupBox(identity: identity, pairing: pairing),
                    datagramChannels: datagramChannels, host: host, port: port,
                    relayToken: relayToken, tls: tls,
                    timeoutMs: timeoutMs)
            }
        }
        return try result.get()
    }

    /// Park one listen and wait for a client. Returns the session only
    /// after the client's confirm record verified. A client whose
    /// handshake fails is reported as an error (`.unknownPeer` when there
    /// is no record for it); call `accept` again for the next client.
    public func accept() async throws -> PigeonSession {
        let dgArray = try PigeonSession.datagramDefs(datagramChannels)
        let worker = BigStackWorker()
        let result: Result<PigeonSession, Error> = await worker.run {
            Result {
                guard !self.closedNow else { throw PigeonSessionError.closed }
                let transport = try Ngtcp2Transport(
                    host: self.host, port: self.port,
                    role: .listen(instanceID: self.instanceID, token: self.relayToken),
                    identity: self.identity, tls: self.tls, timeoutMs: self.timeoutMs)
                // Parked from here: close() ends the wait for a client.
                guard self.park(transport) else {
                    transport.close()
                    throw PigeonSessionError.closed
                }
                defer { self.unpark(transport) }
                let primary: OpaquePointer
                do {
                    primary = try transport.primaryHandle()
                } catch {
                    transport.close()
                    throw error
                }
                var out: OpaquePointer? = nil
                let rc: Int32 = self.identity.withStaticKey { key in
                    transport.withCTransport { t in
                        dgArray.withUnsafeBufferPointer { dg in
                            var args = pigeon_session_handshake_args()
                            args.identity = key
                            args.lookup = lookupTrampoline
                            args.lookup_userdata = Unmanaged.passUnretained(self.lookup).toOpaque()
                            args.transport = t
                            args.primary = primary
                            args.datagrams = self.datagramChannels.isEmpty ? nil : dg.baseAddress
                            args.datagram_count = self.datagramChannels.count
                            return pigeon_session_accept(&args, &out)
                        }
                    }
                }
                guard rc == PIGEON_OK, let out else {
                    transport.close()
                    if self.closedNow { throw PigeonSessionError.closed }
                    if rc == PIGEON_ERR_UNKNOWN_PEER { throw PigeonSessionError.unknownPeer }
                    throw PigeonSessionError.connectFailed(rc)
                }
                return PigeonSession(adopting: out, transportAnchors: [transport, self.identity],
                                     worker: worker, closeTransport: { transport.close() },
                                     watchPrimary: true)
            }
        }
        return try result.get()
    }

    /// Deregister: close the control connection, and end every `accept`
    /// that is waiting for a client (each throws
    /// `PigeonSessionError.closed`); later `accept` calls throw it too.
    /// Sessions already accepted are unaffected.
    public func close() {
        acceptLock.lock()
        isClosed = true
        let waiting = Array(parked.values)
        parked.removeAll()
        acceptLock.unlock()
        for t in waiting { t.close() }
        control.close()
    }

    private var closedNow: Bool {
        acceptLock.lock()
        defer { acceptLock.unlock() }
        return isClosed
    }

    /// Records a listen transport as waiting for a client; false if the
    /// listener has been closed.
    private func park(_ t: Ngtcp2Transport) -> Bool {
        acceptLock.lock()
        defer { acceptLock.unlock() }
        if isClosed { return false }
        parked[ObjectIdentifier(t)] = t
        return true
    }

    private func unpark(_ t: Ngtcp2Transport) {
        acceptLock.lock()
        parked[ObjectIdentifier(t)] = nil
        acceptLock.unlock()
    }
}

/// The record lookup the C core calls (on the accept worker) with the
/// initiator's authenticated static key.
private final class LookupBox {
    let identity: PigeonIdentity
    let pairing: @Sendable (String) -> PairingRecord?

    init(identity: PigeonIdentity, pairing: @escaping @Sendable (String) -> PairingRecord?) {
        self.identity = identity
        self.pairing = pairing
    }
}

private let lookupTrampoline: pigeon_pairing_lookup_fn = { userdata, peerStatic, out in
    guard let userdata, let peerStatic, let out else { return 1 }
    let box = Unmanaged<LookupBox>.fromOpaque(userdata).takeUnretainedValue()
    var id = [CChar](repeating: 0, count: Int(PIGEON_INSTANCE_ID_LEN) + 1)
    guard pigeon_instance_id_from_public_key(peerStatic, &id, id.count) == 0 else { return 1 }
    let peerID = String(decoding: id.prefix(while: { $0 != 0 }).map { UInt8(bitPattern: $0) }, as: UTF8.self)
    guard let record = box.pairing(peerID) else { return 1 }
    // The core re-checks the role, the peer key and the local key.
    return box.identity.decode(record, into: &out.pointee) == PIGEON_OK ? 0 : 1
}

/// Runs `body` on a thread of its own until `control` closes: `body` is
/// handed `serve`, which answers the relay's admit requests on the
/// control connection's primary stream with the given C check
/// (pigeon_admission_serve, docs/protocol-v2.md section 5.5). `anchors`
/// stay alive while it runs.
func startAdmission(control: Ngtcp2Transport, anchors: [AnyObject],
                    _ body: @escaping (_ serve: (pigeon_admit_fn, UnsafeMutableRawPointer) -> Int32) -> Int32) {
    guard let primary = try? control.primaryHandle() else { return }
    let thread = Thread {
        withExtendedLifetime(anchors) {
            _ = body { check, userdata in
                control.withCTransport { t in pigeon_admission_serve(t, primary, check, userdata) }
            }
        }
    }
    thread.name = "pigeon admission"
    thread.start()
}
