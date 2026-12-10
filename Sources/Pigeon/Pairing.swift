// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Protocol v2 pairing (docs/protocol-v2.md section 8) over the C core
// (pigeon/pairing.h). Swift does no handshake or AEAD work: the token
// (with its one-time psk), the Noise_IKpsk2 "pair" handshake, the
// confirmation code, the verdicts and the stored record all live in C.
// This is the Swift counterpart of cwire/pairing.go and pairing/pairing.go.
//
// Initiator (the device that scans the QR code):
//
//     let pairing = try await PigeonPairing.initiate(token: qrText, identity: id)
//     show(try pairing.code())                // the users compare codes
//     let record = try await pairing.confirm() // or: try await pairing.reject()
//     try store.save(PairingArtifact(record: record))
//
// Responder (the device that shows the QR code):
//
//     let responder = try await PigeonPairingResponder.register(relayURL: url, identity: id)
//     display(responder.tokenText)
//     let pairing = try await responder.accept()
//     ...same code / confirm / reject as above...

import CPigeon
import Foundation
import PigeonCore

// MARK: - PigeonPairingToken

/// A pairing token (section 8.2): the responder's static public key, a
/// one-time psk, an expiry, the relay instance ID P and the relay URL.
/// Opaque: the psk never leaves the C core. It is a bearer secret; it
/// pairs at most once.
public final class PigeonPairingToken: @unchecked Sendable {
    let ptr: OpaquePointer

    private init(adopting ptr: OpaquePointer) {
        self.ptr = ptr
    }

    deinit {
        pigeon_pairing_token_free(ptr)
    }

    /// Decode the base64url-nopad text a QR code carries. Rejects
    /// anything malformed; does not check the expiry.
    public convenience init(text: String) throws {
        var out: OpaquePointer? = nil
        let rc = text.withCString { pigeon_pairing_token_decode_text($0, strlen($0), &out) }
        guard rc == PIGEON_OK, let out else { throw PigeonPairingError.malformedToken }
        self.init(adopting: out)
    }

    /// Responder: mint a token with a fresh psk from the OS CSPRNG.
    static func mint(responder: PigeonIdentity, relayInstanceID: String,
                     relayURL: String, expiry: Date) throws -> PigeonPairingToken {
        var out: OpaquePointer? = nil
        let rc: Int32 = responder.publicKey.withUnsafeBytes { pub in
            relayInstanceID.withCString { idC in
                relayURL.withCString { urlC in
                    var args = pigeon_pairing_token_args()
                    args.responder_static_public = pub.bindMemory(to: UInt8.self).baseAddress
                    args.relay_instance_id = idC
                    args.relay_url = urlC
                    args.expiry = UInt64(max(0, expiry.timeIntervalSince1970))
                    return pigeon_pairing_token_new(&args, &out)
                }
            }
        }
        guard rc == PIGEON_OK, let out else { throw PigeonPairingError(status: rc) }
        return PigeonPairingToken(adopting: out)
    }

    /// The text to put in the QR code. Fails once the psk is consumed.
    public func text() throws -> String {
        var buf = [CChar](repeating: 0, count: Int(PIGEON_PAIRING_TOKEN_TEXT_CAP))
        let rc = pigeon_pairing_token_encode_text(ptr, &buf, buf.count)
        guard rc == PIGEON_OK else { throw PigeonPairingError(status: rc) }
        return String(decoding: buf.prefix(while: { $0 != 0 }).map { UInt8(bitPattern: $0) }, as: UTF8.self)
    }

    public var expiry: Date {
        Date(timeIntervalSince1970: TimeInterval(pigeon_pairing_token_expiry(ptr)))
    }

    public func isExpired(now: Date = Date()) -> Bool {
        pigeon_pairing_token_expired(ptr, UInt64(max(0, now.timeIntervalSince1970)))
    }

    public var isUsed: Bool { pigeon_pairing_token_used(ptr) }

    /// The relay-assigned instance ID P the responder parks listens on.
    public var relayInstanceID: String {
        pigeon_pairing_token_relay_instance_id(ptr).map { String(cString: $0) } ?? ""
    }

    public var relayURL: String {
        pigeon_pairing_token_relay_url(ptr).map { String(cString: $0) } ?? ""
    }

    /// The responder's static public key (32 bytes).
    public var responderStaticPublic: Data {
        var out = [UInt8](repeating: 0, count: Int(PIGEON_NOISE_KEY_LEN))
        _ = pigeon_pairing_token_responder_static(ptr, &out)
        return Data(out)
    }
}

// MARK: - PigeonPairing

/// One pairing ceremony on one bridged primary stream (`pigeon_pairing`).
///
/// After `handshake()` the 6-digit code exists; show it, and on the
/// user's "the codes match" call `confirm()`, which returns the record to
/// store only if the peer confirmed too. `reject()` (or `close()` before
/// a verdict) stores nothing on either side.
public final class PigeonPairing: @unchecked Sendable {
    private let ptr: OpaquePointer
    // Kept alive for the ceremony: the C side borrows the token, the
    // identity's key pair and the transport's userdata.
    private let token: PigeonPairingToken
    private let identity: PigeonIdentity
    private let transport: PigeonTransport
    private let closeTransport: () -> Void
    private let worker: BigStackWorker

    /// Bind a ceremony to `primary` on `transport`. `isInitiator` picks
    /// the side; fails with `.tokenExpired` / `.tokenUsed` before any I/O.
    /// The initiator passes the relay's admission `challenge`
    /// (docs/protocol-v2.md section 5.5), which message 1 carries.
    init(isInitiator: Bool, token: PigeonPairingToken, identity: PigeonIdentity,
         transport: PigeonTransport, primary: OpaquePointer, challenge: Data? = nil,
         worker: BigStackWorker = BigStackWorker(),
         closeTransport: @escaping () -> Void = {}) throws {
        var out: OpaquePointer? = nil
        let rc: Int32 = identity.withStaticKey { key in
            transport.withCTransport { t in
                (challenge ?? Data()).withUnsafeBytes { ch in
                    var args = pigeon_pairing_args()
                    args.token = token.ptr
                    args.identity = key
                    args.transport = t
                    args.primary = primary
                    args.challenge = challenge == nil ? nil : ch.bindMemory(to: UInt8.self).baseAddress
                    return isInitiator
                        ? pigeon_pairing_initiator_new(&args, &out)
                        : pigeon_pairing_responder_new(&args, &out)
                }
            }
        }
        guard rc == PIGEON_OK, let out else { throw PigeonPairingError(status: rc) }
        self.ptr = out
        self.token = token
        self.identity = identity
        self.transport = transport
        self.worker = worker
        self.closeTransport = closeTransport
    }

    deinit {
        pigeon_pairing_free(ptr)
        closeTransport()
    }

    /// Initiator: decode the scanned token, refuse it if it has expired
    /// (before any network I/O), dial connect:P on the token's relay and
    /// run the handshake. Returns once the confirmation code exists.
    public static func initiate(token text: String, identity: PigeonIdentity,
                                tls: RelayTLS = RelayTLS(),
                                timeoutMs: Int32 = 0) async throws -> PigeonPairing {
        let token = try PigeonPairingToken(text: text)
        if token.isExpired() { throw PigeonPairingError.tokenExpired }
        if token.isUsed { throw PigeonPairingError.tokenUsed }
        let (host, port) = try relayEndpoint(token.relayURL)
        let peerID = token.relayInstanceID
        let worker = BigStackWorker()
        let result: Result<PigeonPairing, Error> = await worker.run {
            Result {
                let transport = try Ngtcp2Transport(
                    host: host, port: port, role: .connect(peerInstanceID: peerID),
                    tls: tls, timeoutMs: timeoutMs)
                let pairing = try PigeonPairing(
                    isInitiator: true, token: token, identity: identity,
                    transport: transport, primary: try transport.primaryHandle(),
                    challenge: transport.admitChallenge,
                    worker: worker, closeTransport: { transport.close() })
                try pairing.handshakeOnWorker()
                return pairing
            }
        }
        return try result.get()
    }

    private func check(_ rc: Int32) throws {
        if rc != PIGEON_OK { throw PigeonPairingError(status: rc) }
    }

    /// pigeon_pairing_handshake on the calling thread, which must be a
    /// big-stack worker.
    fileprivate func handshakeOnWorker() throws {
        try check(pigeon_pairing_handshake(ptr))
    }

    /// Run this side's two handshake steps (blocking transport reads on
    /// the worker thread).
    public func handshake() async throws {
        let rc = await worker.run { pigeon_pairing_handshake(self.ptr) }
        try check(rc)
    }

    /// The 6-digit confirmation code; `.outOfOrder` before the handshake
    /// has completed.
    public func code() throws -> String {
        var buf = [CChar](repeating: 0, count: Int(PIGEON_PAIRING_CODE_LEN) + 1)
        try check(pigeon_pairing_code(ptr, &buf))
        return String(decoding: buf.prefix(while: { $0 != 0 }).map { UInt8(bitPattern: $0) }, as: UTF8.self)
    }

    /// The peer's authenticated static public key (after the handshake).
    public func peerStaticPublic() throws -> Data {
        var out = [UInt8](repeating: 0, count: Int(PIGEON_NOISE_KEY_LEN))
        try check(pigeon_pairing_peer_static(ptr, &out))
        return Data(out)
    }

    /// Send the accept verdict and wait for the peer's. Returns the record
    /// to store when the peer accepted too; throws `.rejected` when it did
    /// not. The connection is closed afterwards either way.
    public func confirm() async throws -> PairingRecord {
        let result: Result<PairingRecord, PigeonPairingError> = await worker.run {
            var rec = pigeon_pairing_record()
            defer { pigeon_pairing_record_wipe(&rec) }
            let rc = pigeon_pairing_finish(self.ptr, true, &rec)
            guard rc == PIGEON_OK else { return .failure(PigeonPairingError(status: rc)) }
            var buf = [UInt8](repeating: 0, count: Int(PIGEON_PAIRING_RECORD_MAX_LEN))
            var len = 0
            let erc = pigeon_pairing_record_encode(&rec, &buf, buf.count, &len)
            defer { pigeon_secure_zero(&buf, buf.count) }
            guard erc == PIGEON_OK else { return .failure(PigeonPairingError(status: erc)) }
            return .success(PairingRecord(encoded: Data(buf.prefix(len))))
        }
        closeTransport()
        return try result.get()
    }

    /// Send the reject verdict and end the ceremony. Nothing is stored on
    /// either side.
    public func reject() async throws {
        let rc = await worker.run { pigeon_pairing_finish(self.ptr, false, nil) }
        closeTransport()
        if rc != PIGEON_OK && rc != PIGEON_ERR_REJECTED { throw PigeonPairingError(status: rc) }
    }

    /// Abort: close the connection. Before a verdict the peer stores
    /// nothing. Idempotent.
    public func close() {
        closeTransport()
    }

    // MARK: Step calls (single-threaded tests on the loopback)

    func writeMessage1() -> Int32 { pigeon_pairing_write_message1(ptr) }
    func readMessage1() -> Int32 { pigeon_pairing_read_message1(ptr) }
    func readMessage2() -> Int32 { pigeon_pairing_read_message2(ptr) }
    func readConfirm() -> Int32 { pigeon_pairing_read_confirm(ptr) }
    func sendVerdict(_ accept: Bool) -> Int32 { pigeon_pairing_send_verdict(ptr, accept) }
    func readVerdict() -> Int32 { pigeon_pairing_read_verdict(ptr) }
    func sendClose() -> Int32 { pigeon_pairing_close(ptr) }
    func awaitClose() -> Int32 { pigeon_pairing_await_close(ptr) }

    /// The record once both sides accepted, encoded.
    func record() throws -> PairingRecord {
        var rec = pigeon_pairing_record()
        defer { pigeon_pairing_record_wipe(&rec) }
        try check(pigeon_pairing_get_record(ptr, &rec))
        var buf = [UInt8](repeating: 0, count: Int(PIGEON_PAIRING_RECORD_MAX_LEN))
        defer { pigeon_secure_zero(&buf, buf.count) }
        var len = 0
        try check(pigeon_pairing_record_encode(&rec, &buf, buf.count, &len))
        return PairingRecord(encoded: Data(buf.prefix(len)))
    }
}

// MARK: - PigeonPairingResponder

/// The responder side of pairing: a relay-assigned instance P held by
/// one register control connection, and the token that names it.
public final class PigeonPairingResponder: @unchecked Sendable {
    /// The token text to display (QR code).
    public let tokenText: String
    /// The relay-assigned instance ID P.
    public let instanceID: String

    private let token: PigeonPairingToken
    private let identity: PigeonIdentity
    private let control: Ngtcp2Transport
    private let listenCapability: Data
    private let host: String
    private let port: String
    private let relayToken: String?
    private let tls: RelayTLS
    private let timeoutMs: Int32

    private init(token: PigeonPairingToken, tokenText: String, identity: PigeonIdentity,
                 control: Ngtcp2Transport, listenCapability: Data,
                 host: String, port: String, relayToken: String?,
                 tls: RelayTLS, timeoutMs: Int32) throws {
        self.token = token
        self.tokenText = tokenText
        self.instanceID = control.instanceID
        self.identity = identity
        self.control = control
        self.listenCapability = listenCapability
        self.host = host
        self.port = port
        self.relayToken = relayToken
        self.tls = tls
        self.timeoutMs = timeoutMs
        // Answer the relay's admit requests (section 5.5) until the
        // control connection closes: the ceremony must be open and
        // message 1 must carry the relay's challenge under this token.
        startAdmission(control: control, anchors: [token, identity]) { serve in
            identity.withStaticKey { key in
                var args = pigeon_pairing_admit_args()
                args.token = token.ptr
                args.identity = key
                return withUnsafeMutablePointer(to: &args) { a in
                    serve(pigeon_pairing_admit_check, UnsafeMutableRawPointer(a))
                }
            }
        }
    }

    /// Register a relay-assigned instance on `relayURL` and mint a token
    /// for it that expires after `ttl`.
    public static func register(relayURL: String, identity: PigeonIdentity,
                                ttl: TimeInterval = 5 * 60, relayToken: String? = nil,
                                tls: RelayTLS = RelayTLS(),
                                timeoutMs: Int32 = 0) async throws -> PigeonPairingResponder {
        let (host, port) = try relayEndpoint(relayURL)
        let worker = BigStackWorker()
        let result: Result<PigeonPairingResponder, Error> = await worker.run {
            Result {
                let control = try Ngtcp2Transport(
                    host: host, port: port,
                    role: .register(selfInstanceID: nil, token: relayToken),
                    tls: tls, timeoutMs: timeoutMs)
                guard let capability = control.listenCapability else {
                    control.close()
                    throw Ngtcp2TransportError.initFailed(message: "relay register returned no listen capability")
                }
                let token = try PigeonPairingToken.mint(
                    responder: identity, relayInstanceID: control.instanceID,
                    relayURL: relayURL, expiry: Date().addingTimeInterval(ttl))
                return try PigeonPairingResponder(
                    token: token, tokenText: try token.text(), identity: identity,
                    control: control, listenCapability: capability,
                    host: host, port: port, relayToken: relayToken,
                    tls: tls, timeoutMs: timeoutMs)
            }
        }
        return try result.get()
    }

    /// Park one listen on P and run the responder's handshake with the
    /// initiator the relay bridges onto it. Returns once the code exists.
    /// A failed attempt leaves the psk unconsumed: call `accept` again
    /// until the token expires or is used.
    public func accept() async throws -> PigeonPairing {
        if token.isUsed { throw PigeonPairingError.tokenUsed }
        if token.isExpired() { throw PigeonPairingError.tokenExpired }
        let worker = BigStackWorker()
        let result: Result<PigeonPairing, Error> = await worker.run {
            Result {
                let transport = try Ngtcp2Transport(
                    host: self.host, port: self.port,
                    role: .listen(instanceID: self.instanceID, token: self.relayToken,
                                  listenCapability: self.listenCapability),
                    tls: self.tls,
                    timeoutMs: self.timeoutMs)
                let pairing = try PigeonPairing(
                    isInitiator: false, token: self.token, identity: self.identity,
                    transport: transport, primary: try transport.primaryHandle(),
                    worker: worker, closeTransport: { transport.close() })
                try pairing.handshakeOnWorker()
                return pairing
            }
        }
        return try result.get()
    }

    /// Deregister P. Ceremonies already accepted are unaffected.
    public func close() {
        control.close()
    }
}
