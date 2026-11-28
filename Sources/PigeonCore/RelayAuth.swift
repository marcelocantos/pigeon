// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

import CryptoKit
import Foundation

/// Relay ownership proof (🎯T73.10). Keep in lockstep with relayauth.go.
///
/// After a register greeting with a non-empty instance ID, or any listen
/// greeting, the relay sends a 32-byte ephemeral X25519 public key R. The
/// peer replies with S || tag, where
///
///     key = HKDF-SHA256(X25519(s, R), salt = empty, info = "pigeon/v2/relay-auth")
///     tag = HMAC-SHA256(key, role || uvarint(len(id)) || id || R || S)
///
/// A listen on a relay-assigned ID replies with the 32-byte listen
/// capability from the register ack instead.
public enum RelayAuth {
    public static let keySize = 32
    public static let capabilitySize = 32
    public static let roleRegister: UInt8 = 0x01
    public static let roleListen: UInt8 = 0x02
    static let info = Data("pigeon/v2/relay-auth".utf8)

    public enum Error: Swift.Error {
        case badChallenge
        case lowOrderChallenge
    }

    /// Compute S || tag for `challenge` with the static key `identity`.
    public static func proof(
        identity: Curve25519.KeyAgreement.PrivateKey,
        role: UInt8,
        instanceID: String,
        challenge: Data
    ) throws -> Data {
        guard challenge.count == keySize else { throw Error.badChallenge }
        let relayKey = try Curve25519.KeyAgreement.PublicKey(rawRepresentation: challenge)
        let shared = try identity.sharedSecretFromKeyAgreement(with: relayKey)
        let isZero = shared.withUnsafeBytes { raw in raw.allSatisfy { $0 == 0 } }
        if isZero { throw Error.lowOrderChallenge }
        let key = shared.hkdfDerivedSymmetricKey(
            using: SHA256.self, salt: Data(), sharedInfo: info, outputByteCount: 32)

        let staticPub = identity.publicKey.rawRepresentation
        let id = Data(instanceID.utf8)
        var msg = Data([role])
        var n = UInt64(id.count)
        while n >= 0x80 {
            msg.append(UInt8(truncatingIfNeeded: n) | 0x80)
            n >>= 7
        }
        msg.append(UInt8(n))
        msg.append(id)
        msg.append(challenge)
        msg.append(staticPub)
        let tag = HMAC<SHA256>.authenticationCode(for: msg, using: key)
        return staticPub + Data(tag)
    }
}
