// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

import CryptoKit
import XCTest
@testable import PigeonCore

/// 🎯T73.10: the Swift relay-auth proof matches the frozen Go vector
/// (relay_auth_test.go TestRelayAuthVector). Static private key
/// 0x01..0x20, relay ephemeral private key 0x40..0x5f.
final class RelayAuthTests: XCTestCase {
    private func hex(_ s: String) -> Data {
        var out = Data()
        var i = s.startIndex
        while i < s.endIndex {
            let j = s.index(i, offsetBy: 2)
            out.append(UInt8(s[i..<j], radix: 16)!)
            i = j
        }
        return out
    }

    private let instanceID = "qqj_9wO1CyKX9PbhNQj3JA"

    private func identity() throws -> Curve25519.KeyAgreement.PrivateKey {
        try Curve25519.KeyAgreement.PrivateKey(rawRepresentation: Data((0..<32).map { UInt8(0x01 + $0) }))
    }

    private func challenge() throws -> Data {
        let eph = try Curve25519.KeyAgreement.PrivateKey(rawRepresentation: Data((0..<32).map { UInt8(0x40 + $0) }))
        return eph.publicKey.rawRepresentation
    }

    func testChallengeMatchesVector() throws {
        XCTAssertEqual(try challenge(), hex("79a631eede1bf9c98f12032cdeadd0e7a079398fc786b88cc846ec89af85a51a"))
    }

    func testRegisterProofMatchesGoVector() throws {
        let want = hex("07a37cbc142093c8b755dc1b10e86cb426374ad16aa853ed0bdfc0b2b86d1c7c"
            + "dd4e88c058660f50fe61ae0d909f417d7638cd7ccf897ba8da7f02e638ea0a79")
        let got = try RelayAuth.proof(identity: identity(), role: RelayAuth.roleRegister,
                                      instanceID: instanceID, challenge: challenge())
        XCTAssertEqual(got, want)
    }

    func testListenProofMatchesGoVector() throws {
        let want = hex("07a37cbc142093c8b755dc1b10e86cb426374ad16aa853ed0bdfc0b2b86d1c7c"
            + "2f23f15ba06e40bd5f883ef238c635c2da9f918fc0830c1521f6b5932738541a")
        let got = try RelayAuth.proof(identity: identity(), role: RelayAuth.roleListen,
                                      instanceID: instanceID, challenge: challenge())
        XCTAssertEqual(got, want)
    }

    func testAllZeroChallengeRejected() throws {
        XCTAssertThrowsError(try RelayAuth.proof(identity: identity(), role: RelayAuth.roleRegister,
                                                 instanceID: instanceID, challenge: Data(count: 32)))
    }
}
