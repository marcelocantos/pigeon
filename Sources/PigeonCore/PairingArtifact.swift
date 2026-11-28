// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Value types for what a device keeps after pairing (protocol v2,
// docs/protocol-v2.md section 9). They hold OPAQUE bytes produced by the
// C core: PigeonCore never parses, derives from or checks key material.
// The Pigeon target decodes a record (pigeon_pairing_record_decode) when
// it runs a session handshake with it.

import Foundation

/// The default lifetime of a `PairingArtifact` when none is specified.
/// After this period elapses the client must re-pair.
public let defaultPairingTTL: TimeInterval = 30 * 24 * 60 * 60

/// Errors specific to pairing artifacts.
public enum PairingError: LocalizedError, Equatable {
    /// The artifact is past its `expiresAt` timestamp.
    case expired(at: Date)
    /// The artifact is missing a required field.
    case missingField(String)
    /// The text encoding could not be decoded.
    case malformedText

    public var errorDescription: String? {
        switch self {
        case .expired(let at): "Pairing artifact expired at \(at)"
        case .missingField(let f): "Pairing artifact missing field: \(f)"
        case .malformedText: "Malformed pairing artifact text encoding"
        }
    }
}

/// The stored pairing record: the C core's "PGR" version 2 encoding of
/// the peer's authenticated static public key, its instance ID, the
/// pairing secret, the relay URL and this side's role.
///
/// It holds no private key (the local static private key stays with the
/// identity), but it does hold the pairing secret: store it under OS
/// protection (`KeychainCredentialStore`, or `FileCredentialStore`'s 0600
/// file). The bytes are checked against the identity in use each time
/// the Pigeon target decodes them.
public struct PairingRecord: Codable, Sendable, Equatable {
    /// The encoded record, exactly as the C core produced it.
    public let encoded: Data

    public init(encoded: Data) {
        self.encoded = encoded
    }

    public init(from decoder: Decoder) throws {
        let c = try decoder.singleValueContainer()
        let text = try c.decode(String.self)
        guard let data = Data(base64Encoded: text) else {
            throw DecodingError.dataCorruptedError(
                in: c, debugDescription: "pairing record is not base64")
        }
        self.encoded = data
    }

    public func encode(to encoder: Encoder) throws {
        var c = encoder.singleValueContainer()
        try c.encode(encoded.base64EncodedString())
    }
}

/// The device's long-term X25519 private key as stored bytes. Produced
/// and consumed only by the Pigeon target's `PigeonIdentity`; persist it
/// with a `CredentialStore`. It never appears in a `PairingArtifact`.
public struct StoredIdentity: Sendable {
    public let secret: Data

    public init(secret: Data) {
        self.secret = secret
    }
}

/// The persistable, expirable envelope around a stored `PairingRecord`:
/// what a `CredentialStore` keeps across restarts.
///
/// JSON form: `{"record":"<base64 PGR bytes>","issued_at":"<ISO-8601>",
/// "expires_at":"<ISO-8601>"}`; `toText()` is base64url-nopad of that
/// JSON. Neither form carries a private key: a record is useful only with
/// the identity it was made for.
public struct PairingArtifact: Codable, Sendable {
    public var record: PairingRecord
    public var issuedAt: Date
    public var expiresAt: Date?

    public init(record: PairingRecord, issuedAt: Date = Date(), ttl: TimeInterval = defaultPairingTTL) {
        self.record = record
        self.issuedAt = issuedAt
        if ttl > 0 {
            self.expiresAt = issuedAt.addingTimeInterval(ttl)
        } else {
            self.expiresAt = nil
        }
    }

    enum CodingKeys: String, CodingKey {
        case record
        case issuedAt = "issued_at"
        case expiresAt = "expires_at"
    }

    public init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        self.record = try c.decode(PairingRecord.self, forKey: .record)
        self.issuedAt = try c.decode(Date.self, forKey: .issuedAt)
        let zero = Date(timeIntervalSince1970: 0)
        if let exp = try? c.decode(Date.self, forKey: .expiresAt), exp != zero {
            self.expiresAt = exp
        } else {
            self.expiresAt = nil
        }
    }

    public func encode(to encoder: Encoder) throws {
        var c = encoder.container(keyedBy: CodingKeys.self)
        try c.encode(record, forKey: .record)
        try c.encode(issuedAt, forKey: .issuedAt)
        // Encode zero (epoch) when no expiry, mirroring Go's time.Time zero value.
        try c.encode(expiresAt ?? Date(timeIntervalSince1970: 0), forKey: .expiresAt)
    }

    /// Reports whether the artifact's `expiresAt` is in the past at the
    /// given instant. An artifact with no expiry never expires.
    public func isExpired(now: Date = Date()) -> Bool {
        guard let exp = expiresAt else { return false }
        return now >= exp
    }

    /// Serialises the artifact to canonical JSON.
    public func toJSON() throws -> Data {
        let enc = JSONEncoder()
        enc.dateEncodingStrategy = .iso8601
        return try enc.encode(self)
    }

    /// Deserialises an artifact from canonical JSON.
    public static func fromJSON(_ data: Data) throws -> PairingArtifact {
        let dec = JSONDecoder()
        dec.dateDecodingStrategy = .iso8601
        return try dec.decode(PairingArtifact.self, from: data)
    }

    /// Returns the canonical single-line text encoding: base64url of the
    /// JSON bytes, with no padding. It carries the pairing secret, so
    /// treat it like the stored record.
    public func toText() throws -> String {
        let s = try toJSON().base64EncodedString()
        return s.replacingOccurrences(of: "+", with: "-")
            .replacingOccurrences(of: "/", with: "_")
            .replacingOccurrences(of: "=", with: "")
    }

    /// Decodes the canonical text encoding produced by `toText()`.
    public static func fromText(_ text: String) throws -> PairingArtifact {
        var t = text.replacingOccurrences(of: "-", with: "+")
            .replacingOccurrences(of: "_", with: "/")
        t += String(repeating: "=", count: (4 - t.count % 4) % 4)
        guard let data = Data(base64Encoded: t) else {
            throw PairingError.malformedText
        }
        return try fromJSON(data)
    }
}
