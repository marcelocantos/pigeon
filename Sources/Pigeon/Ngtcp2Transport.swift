// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Real QUIC transport for PigeonSession. Wraps the C
// pigeon_ngtcp2_transport struct (c/src/ngtcp2_transport.c) and
// exposes it to the Swift Session/Stream/Datagram façade through the
// PigeonTransport vtable bridging in Transport.swift.
//
// Three roles are supported, mirroring the C-side `pigeon_role` under
// the T45 remote-Listen L1 model (docs/DESIGN.md §3):
//
//   * .connect(peerInstanceID:) — client-side: opens a QUIC connection
//     to the relay and asks it to bridge to a registered backend by ID.
//     The relay answers with an admission challenge (`admitChallenge`,
//     docs/protocol-v2.md section 5.5) that handshake message 1 must
//     carry; it bridges this transport's primary to a backend listen
//     only once the backend admits that message 1.
//   * .register(selfInstanceID:) — backend control connection: runs the
//     `register` handshake; the relay assigns/echoes the instance ID
//     and holds the connection open for the instance's lifetime.
//   * .listen(instanceID:) — backend listen slot: runs the `listen`
//     handshake; the relay parks the connection and bridges the next
//     arriving client onto it end-to-end. Each accepted client rides
//     its own listen connection — no per-client tag demux.
//
// Greetings are emitted by the C layer (pigeon_ngtcp2_transport_init →
// PIGEON_ROLE_{CONNECT,REGISTER,LISTEN}), which speaks the remote-Listen
// wire and reads the relay's connect admission challenge.
//
// Lifetime: Ngtcp2Transport is a reference type (class). The underlying
// C struct lives on the heap (allocated in this Swift object) so its
// address stays stable for the lifetime of the Swift object — that
// pointer is handed to the vtable as userdata. `close()` and `deinit`
// both call pigeon_ngtcp2_transport_close, which is idempotent.
//
// Threading: ngtcp2 is not thread-safe and the underlying transport
// uses blocking select() loops in send/recv. Drive it from a single
// thread (typically PigeonSession's BigStackWorker, which already
// serialises calls into pigeon_session_* / pigeon_stream_* /
// pigeon_datagram_*). Do NOT share an Ngtcp2Transport between two
// concurrent PigeonSession instances.

import CPigeon
import Foundation

/// Errors raised by `Ngtcp2Transport.init`.
public enum Ngtcp2TransportError: LocalizedError {
    /// pigeon_ngtcp2_transport_init failed. `message` is the
    /// transport's `last_error` field (capped at 127 chars in C).
    case initFailed(message: String)

    /// pigeon_ngtcp2_transport_primary_handle returned NULL (no
    /// primary stream open, or the extra-streams slot table is full).
    case noPrimaryHandle

    public var errorDescription: String? {
        switch self {
        case .initFailed(let m): return "ngtcp2 transport init failed: \(m)"
        case .noPrimaryHandle:   return "ngtcp2 transport has no primary stream handle"
        }
    }
}

/// Role discriminator for an Ngtcp2Transport, mirroring the C-side
/// `pigeon_role`.
public enum Ngtcp2Role: Sendable {
    /// Client side. The transport sends `connect:<peerInstanceID>` on
    /// the primary QUIC stream during init and routes through the
    /// relay to the registered backend with that ID.
    case connect(peerInstanceID: String)

    /// Backend control connection. Runs the `register` handshake; the
    /// relay assigns (or echoes) the instance ID and holds this
    /// connection open for the instance's lifetime; after the ack it
    /// carries only the relay's admit requests and the backend's verdicts
    /// (docs/protocol-v2.md section 5.5). After init, read the ID via
    /// `Ngtcp2Transport.instanceID`.
    ///
    /// Ownership proof (🎯T73.10): a non-empty `selfInstanceID` must be
    /// derived from `identityPrivateKey` (the 32-byte X25519 private
    /// key), which answers the relay's challenge. With no
    /// `selfInstanceID` the relay assigns an ID and returns a listen
    /// capability, read via `Ngtcp2Transport.listenCapability`.
    case register(selfInstanceID: String? = nil, token: String? = nil,
                  identityPrivateKey: Data? = nil)

    /// Backend listen slot. Runs the `listen` handshake against an
    /// already-registered instance; the relay parks the connection and
    /// bridges the next arriving client onto it end-to-end. Each
    /// accepted client rides its own listen connection — there is no
    /// per-client tag demux (docs/DESIGN.md §3 L1).
    ///
    /// Ownership proof (🎯T73.10): pass `identityPrivateKey` for a
    /// key-derived ID, or the register's `listenCapability` for a
    /// relay-assigned one.
    case listen(instanceID: String, token: String? = nil,
                identityPrivateKey: Data? = nil, listenCapability: Data? = nil)
}

/// QUIC transport for PigeonSession, backed by the vendored ngtcp2 +
/// OpenSSL 3.5 stack. Each Ngtcp2Transport owns one QUIC
/// connection.
public final class Ngtcp2Transport: PigeonTransport, @unchecked Sendable {
    // Heap-allocated C transport struct. We own its lifetime; the
    // struct itself is caller-allocated per the C-side memory model.
    // We free it after pigeon_ngtcp2_transport_close.
    private let cTransport: UnsafeMutablePointer<pigeon_ngtcp2_transport>
    private let closeLock = NSLock()
    private var closed: Bool = false

    /// The instance ID associated with this transport. For
    /// `.connect`, this is the peer's ID. For `.register` / `.listen`,
    /// it is the relay-assigned (or echoed self-assigned) ID after the
    /// handshake completes.
    public let instanceID: String

    /// For `.register` with no `selfInstanceID`: the relay-issued listen
    /// capability that `.listen` on `instanceID` must present
    /// (🎯T73.10). nil otherwise.
    public let listenCapability: Data?

    /// For `.connect`: the relay's admission challenge R
    /// (docs/protocol-v2.md section 5.5), which the session or pairing
    /// handshake's message 1 carries. nil for other roles.
    public let admitChallenge: Data?

    /// Create the transport and run the QUIC handshake plus the
    /// pigeon role handshake. Blocks the calling thread for up to
    /// `timeoutMs` milliseconds (default 10s — the C-side default
    /// when 0 is passed).
    ///
    /// - Parameters:
    ///   - host: relay hostname or IP (required).
    ///   - port: relay UDP port (e.g. "4433").
    ///   - role: connect (client), register or listen (backend).
    ///   - tls: how the relay's certificate is checked. The default
    ///     verifies it against the system's roots (see `RelayTLS`).
    ///   - timeoutMs: overall connect + handshake timeout. Pass 0 to
    ///     use the C-side default (10000 ms).
    public convenience init(
        host: String,
        port: String,
        role: Ngtcp2Role,
        tls: RelayTLS = RelayTLS(),
        timeoutMs: Int32 = 0
    ) throws {
        // Ownership proof inputs (🎯T73.10), validated before dialing.
        var privateKeyArg: Data? = nil
        switch role {
        case .connect: break
        case .register(_, _, let privateKey): privateKeyArg = privateKey
        case .listen(_, _, let privateKey, _): privateKeyArg = privateKey
        }
        let keySize = MemoryLayout.size(ofValue: pigeon_keypair().private_key)
        let identity = UnsafeMutablePointer<pigeon_keypair>.allocate(capacity: 1)
        identity.initialize(to: pigeon_keypair())
        defer {
            pigeon_secure_zero(identity, MemoryLayout<pigeon_keypair>.size)
            identity.deallocate()
        }
        if let privateKey = privateKeyArg {
            let rv: Int32 = privateKey.count == keySize
                ? privateKey.withUnsafeBytes { raw in
                    pigeon_keypair_from_private(identity, raw.bindMemory(to: UInt8.self).baseAddress)
                }
                : -1
            if rv != 0 {
                throw Ngtcp2TransportError.initFailed(message: "identityPrivateKey must be a \(keySize)-byte X25519 private key")
            }
        }
        try self.init(host: host, port: port, role: role,
                      identityKeypair: privateKeyArg == nil ? nil : UnsafePointer(identity),
                      tls: tls, timeoutMs: timeoutMs)
    }

    /// As the public initialiser, with the ownership proof computed from
    /// `identity` (the role's `identityPrivateKey` is ignored).
    convenience init(
        host: String,
        port: String,
        role: Ngtcp2Role,
        identity: PigeonIdentity,
        tls: RelayTLS,
        timeoutMs: Int32
    ) throws {
        try self.init(host: host, port: port, role: role,
                      identityKeypair: UnsafePointer(identity.keypair),
                      tls: tls, timeoutMs: timeoutMs)
    }

    private init(
        host: String,
        port: String,
        role: Ngtcp2Role,
        identityKeypair: UnsafePointer<pigeon_keypair>?,
        tls: RelayTLS,
        timeoutMs: Int32
    ) throws {
        // Marshal the role enum into the C fields.
        let cRole: pigeon_role
        let instanceArg: String?
        let tokenArg: String?
        var capabilityArg: Data? = nil
        switch role {
        case .connect(let peerID):
            cRole = PIGEON_ROLE_CONNECT
            instanceArg = peerID
            tokenArg = nil
        case .register(let selfID, let token, _):
            cRole = PIGEON_ROLE_REGISTER
            instanceArg = selfID
            tokenArg = token
        case .listen(let instID, let token, _, let capability):
            cRole = PIGEON_ROLE_LISTEN
            instanceArg = instID
            tokenArg = token
            capabilityArg = capability
        }
        let capabilityBytes = capabilityArg.map { [UInt8]($0) }
        if let cap = capabilityBytes, cap.count != Int(PIGEON_LISTEN_CAPABILITY_LEN) {
            throw Ngtcp2TransportError.initFailed(message: "listenCapability must be \(PIGEON_LISTEN_CAPABILITY_LEN) bytes")
        }

        let tPtr = UnsafeMutablePointer<pigeon_ngtcp2_transport>.allocate(capacity: 1)
        // The struct is ~1.1 MiB (17 × 64 KiB ringbufs + slot tables);
        // do NOT construct it as a Swift value type via
        // `pigeon_ngtcp2_transport()` — that materialises the whole
        // thing on the stack and blows the cooperative-pool thread's
        // ~544 KiB stack. memset the heap allocation directly, which
        // is what the C-side contract asks for anyway ("zero-
        // initialise before calling init").
        memset(UnsafeMutableRawPointer(tPtr), 0,
               MemoryLayout<pigeon_ngtcp2_transport>.size)

        // Build the C config inside the closure so the CString pointers
        // live until pigeon_ngtcp2_transport_init returns — it copies
        // the strings into the transport struct internally.
        let rc: Int32 = host.withCString { hostC in
            port.withCString { portC in
                instanceArg.withCStringOrNull { instC in
                    tokenArg.withCStringOrNull { tokC in
                        tls.caCertFile.withCStringOrNull { caC in
                            tls.caCertPEM.withCStringOrNull { pemC in
                                var cfg = pigeon_ngtcp2_config()
                                cfg.host = hostC
                                cfg.port = portC
                                cfg.instance_id = instC
                                cfg.tls.ca_file = caC
                                cfg.tls.ca_pem = pemC
                                cfg.tls.insecure_skip_verify = tls.insecureSkipVerify
                                cfg.timeout_ms = timeoutMs
                                cfg.role = cRole
                                cfg.token = tokC
                                cfg.identity = identityKeypair
                                guard let cap = capabilityBytes else {
                                    return pigeon_ngtcp2_transport_init(tPtr, &cfg)
                                }
                                return cap.withUnsafeBufferPointer { capPtr in
                                    cfg.listen_capability = capPtr.baseAddress
                                    return pigeon_ngtcp2_transport_init(tPtr, &cfg)
                                }
                            }
                        }
                    }
                }
            }
        }
        if rc != 0 {
            // pigeon_ngtcp2_transport_init populates last_error on
            // failure and tears down anything it allocated, but does
            // NOT free the struct itself (which is fine — we own it).
            // Read last_error via the C-side accessor — touching the
            // field through `tPtr.pointee.last_error` would force
            // Swift to copy the surrounding ~1.1 MiB transport struct
            // and blow the cooperative-pool thread stack.
            let cstr = pigeon_ngtcp2_transport_last_error(tPtr)
            let msg = cstr.map { String(cString: $0) } ?? ""
            tPtr.deallocate()
            throw Ngtcp2TransportError.initFailed(message: msg)
        }
        self.cTransport = tPtr

        // Read back the (possibly-relay-assigned) instance ID from
        // the transport struct via the C-side accessor. For .connect
        // this echoes the input; for .register / .listen this is the value
        // assigned by the relay.
        let idC = pigeon_ngtcp2_transport_instance_id(tPtr)
        self.instanceID = idC.map { String(cString: $0) } ?? ""
        self.listenCapability = pigeon_ngtcp2_transport_listen_capability(tPtr).map {
            Data(bytes: $0, count: Int(PIGEON_LISTEN_CAPABILITY_LEN))
        }
        self.admitChallenge = pigeon_ngtcp2_transport_admit_challenge(tPtr).map {
            Data(bytes: $0, count: Int(PIGEON_ADMIT_CHALLENGE_LEN))
        }
    }

    deinit {
        // close() is idempotent; safe to call from deinit even if the
        // caller already invoked it explicitly.
        close()
        // The struct was zero-initialised via memset (NOT via
        // .initialize(to:)) — it holds no Swift-managed values, so
        // we skip .deinitialize() to avoid a phantom struct copy.
        cTransport.deallocate()
    }

    /// Tear down the QUIC connection. Idempotent. After this call the
    /// transport must not be used; any PigeonSession built on it
    /// will see I/O errors on subsequent send/recv calls.
    ///
    /// May be called from any thread, and while calls are parked in the
    /// transport: they wake and fail (the C transport joins them before it
    /// tears the connection down).
    public func close() {
        closeLock.lock()
        let first = !closed
        closed = true
        closeLock.unlock()
        if first { pigeon_ngtcp2_transport_close(cTransport) }
    }

    /// Hand the underlying `pigeon_transport` vtable to the session.
    /// The pointer is valid only while this Ngtcp2Transport is alive,
    /// which the session guarantees by retaining the transport.
    public func withCTransport<R>(_ body: (UnsafePointer<pigeon_transport>) -> R) -> R {
        // `pigeon_transport` is the first field of `pigeon_ngtcp2_transport`
        // (the C-side header guarantees offset 0 for vtable-compatible
        // casting). Using a raw-pointer cast sidesteps Swift's
        // pointee-field accessor, which would otherwise risk copying
        // the ~1.1 MiB parent struct onto the stack.
        let raw = UnsafeRawPointer(cTransport)
        let p = raw.assumingMemoryBound(to: pigeon_transport.self)
        return body(p)
    }

    /// Promote the primary QUIC stream (stream 0, opened during init)
    /// into the multi-channel slot table and return its
    /// `pigeon_stream_handle`. Idempotent: subsequent calls return
    /// the same handle.
    ///
    /// Required for handing the primary off to a session handshake
    /// (`pigeon_session_connect` / `pigeon_session_accept`) or a pairing. The C-side function returns NULL if
    /// the slot table is full or the primary has not been opened yet;
    /// either case maps to `.noPrimaryHandle`.
    public func primaryHandle() throws -> OpaquePointer {
        guard let h = pigeon_ngtcp2_transport_primary_handle(cTransport) else {
            throw Ngtcp2TransportError.noPrimaryHandle
        }
        // pigeon_stream_handle is forward-declared in the public
        // header, so Swift imports the pointer as OpaquePointer.
        return h
    }

    /// Pointer to the underlying C transport struct, for callers that
    /// need to drop into the C API directly.
    /// Use with care: the lifetime of the pointer is tied to `self`.
    public var rawTransport: UnsafeMutablePointer<pigeon_ngtcp2_transport> {
        return cTransport
    }
}

// MARK: - Helpers

private extension Optional where Wrapped == String {
    /// Run `body` with a C string pointer, or NULL if self is nil/empty.
    /// The pointer is valid only for the duration of the call.
    func withCStringOrNull<R>(_ body: (UnsafePointer<CChar>?) -> R) -> R {
        switch self {
        case .some(let s) where !s.isEmpty:
            return s.withCString { body($0) }
        default:
            return body(nil)
        }
    }
}
