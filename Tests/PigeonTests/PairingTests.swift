// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Protocol v2 pairing through the Swift bindings of the C core, on the
// in-memory loopback (no relay). The loopback's receive never blocks, so
// each test steps both sides in order on one thread; these tests are
// synchronous so they run on the main thread's large stack.

import XCTest
@testable import Pigeon
import CPigeon

/// Both ends of a loopback, with the initiator's primary stream opened
/// and the responder's accepted.
struct LoopbackPrimary {
    let initiator = LoopbackTransport()
    let responder = LoopbackTransport()
    let initiatorPrimary: OpaquePointer
    let responderPrimary: OpaquePointer

    init() throws {
        LoopbackTransport.pair(initiator, responder)
        var hi: OpaquePointer? = nil
        var hr: OpaquePointer? = nil
        let rcOpen = initiator.withCTransport { $0.pointee.open_stream?($0.pointee.userdata, &hi) ?? -1 }
        let rcAccept = responder.withCTransport { $0.pointee.accept_stream?($0.pointee.userdata, &hr) ?? -1 }
        guard rcOpen == 0, rcAccept == 0, let hi, let hr else {
            throw PigeonSessionError.noPrimary
        }
        initiatorPrimary = hi
        responderPrimary = hr
    }
}

/// One complete loopback pairing.
struct LoopbackPairing {
    let initiatorID: PigeonIdentity
    let responderID: PigeonIdentity
    let initiatorCode: String
    let responderCode: String
    let initiatorRecord: PairingRecord
    let responderRecord: PairingRecord

    static let relayURL = "https://relay.test:4433"

    static func run(initiatorAccepts: Bool = true, responderAccepts: Bool = true) throws -> LoopbackPairing {
        let initiatorID = try PigeonIdentity.generate()
        let responderID = try PigeonIdentity.generate()
        let minted = try PigeonPairingToken.mint(
            responder: responderID, relayInstanceID: "relay-assigned-P",
            relayURL: relayURL, expiry: Date().addingTimeInterval(60))
        let scanned = try PigeonPairingToken(text: try minted.text())
        let lp = try LoopbackPrimary()
        // No relay: any admission challenge (docs/protocol-v2.md section 5.5).
        let ini = try PigeonPairing(isInitiator: true, token: scanned, identity: initiatorID,
                                    transport: lp.initiator, primary: lp.initiatorPrimary,
                                    challenge: Data(repeating: 0x52, count: 32))
        let res = try PigeonPairing(isInitiator: false, token: minted, identity: responderID,
                                    transport: lp.responder, primary: lp.responderPrimary)

        XCTAssertThrowsError(try ini.code(), "no code before the handshake") { err in
            XCTAssertEqual(err as? PigeonPairingError, .outOfOrder)
        }
        XCTAssertEqual(ini.writeMessage1(), PIGEON_OK)
        XCTAssertEqual(res.readMessage1(), PIGEON_OK)
        XCTAssertEqual(ini.readMessage2(), PIGEON_OK)
        XCTAssertEqual(res.readConfirm(), PIGEON_OK)
        XCTAssertTrue(minted.isUsed, "the confirm record consumes the psk")
        XCTAssertThrowsError(try minted.text(), "a used token cannot be shown again") { err in
            XCTAssertEqual(err as? PigeonPairingError, .tokenUsed)
        }

        let initiatorCode = try ini.code()
        let responderCode = try res.code()
        XCTAssertEqual(ini.sendVerdict(initiatorAccepts), PIGEON_OK)
        XCTAssertEqual(res.sendVerdict(responderAccepts), PIGEON_OK)
        let both = initiatorAccepts && responderAccepts
        XCTAssertEqual(ini.readVerdict(), both ? PIGEON_OK : PIGEON_ERR_REJECTED)
        XCTAssertEqual(res.readVerdict(), both ? PIGEON_OK : PIGEON_ERR_REJECTED)
        guard both else { throw PigeonPairingError.rejected }
        XCTAssertEqual(ini.sendClose(), PIGEON_OK)
        XCTAssertEqual(res.sendClose(), PIGEON_OK)
        XCTAssertEqual(ini.awaitClose(), PIGEON_OK)
        XCTAssertEqual(res.awaitClose(), PIGEON_OK)

        return LoopbackPairing(
            initiatorID: initiatorID, responderID: responderID,
            initiatorCode: initiatorCode, responderCode: responderCode,
            initiatorRecord: try ini.record(), responderRecord: try res.record())
    }
}

final class PairingTests: XCTestCase {

    func testLoopbackPairingAgreesOnCodeAndRecords() throws {
        let p = try LoopbackPairing.run()
        XCTAssertEqual(p.initiatorCode, p.responderCode)
        XCTAssertEqual(p.initiatorCode.count, Int(PIGEON_PAIRING_CODE_LEN))
        XCTAssertTrue(p.initiatorCode.allSatisfy(\.isNumber))

        let ini = try p.initiatorID.peer(of: p.initiatorRecord)
        XCTAssertTrue(ini.isInitiator)
        XCTAssertEqual(ini.peerInstanceID, p.responderID.instanceID)
        XCTAssertEqual(ini.peerStaticPublic, p.responderID.publicKey)
        XCTAssertEqual(ini.relayURL, LoopbackPairing.relayURL)

        let res = try p.responderID.peer(of: p.responderRecord)
        XCTAssertFalse(res.isInitiator)
        XCTAssertEqual(res.peerInstanceID, p.initiatorID.instanceID)
        XCTAssertEqual(res.peerStaticPublic, p.initiatorID.publicKey)
    }

    func testRecordIsBoundToItsIdentity() throws {
        let p = try LoopbackPairing.run()
        XCTAssertThrowsError(try p.responderID.peer(of: p.initiatorRecord)) { err in
            XCTAssertEqual(err as? PigeonPairingError, .malformedRecord)
        }
        XCTAssertThrowsError(try PigeonIdentity.generate().peer(of: p.initiatorRecord))
        var tampered = p.initiatorRecord.encoded
        tampered[tampered.count / 2] ^= 0x01
        XCTAssertThrowsError(try p.initiatorID.peer(of: PairingRecord(encoded: tampered)))
        XCTAssertThrowsError(try p.initiatorID.peer(of: PairingRecord(encoded: Data([0x50, 0x47]))))
        XCTAssertThrowsError(try p.initiatorID.peer(of: PairingRecord(encoded: Data())))
    }

    func testRecordHoldsNoPrivateKey() throws {
        let p = try LoopbackPairing.run()
        let secret = p.initiatorID.stored().secret
        XCTAssertNil(p.initiatorRecord.encoded.range(of: secret))
        let text = try PairingArtifact(record: p.initiatorRecord).toText()
        XCTAssertNil(try PairingArtifact.fromText(text).record.encoded.range(of: secret))
        XCTAssertFalse(text.contains(secret.base64EncodedString()))
    }

    func testRejectStoresNothing() {
        XCTAssertThrowsError(try LoopbackPairing.run(responderAccepts: false)) { err in
            XCTAssertEqual(err as? PigeonPairingError, .rejected)
        }
        XCTAssertThrowsError(try LoopbackPairing.run(initiatorAccepts: false)) { err in
            XCTAssertEqual(err as? PigeonPairingError, .rejected)
        }
    }

    func testTokenRoundTrip() throws {
        let responder = try PigeonIdentity.generate()
        let expiry = Date(timeIntervalSince1970: 4_000_000_000)
        let minted = try PigeonPairingToken.mint(
            responder: responder, relayInstanceID: "P", relayURL: "https://relay.test",
            expiry: expiry)
        let scanned = try PigeonPairingToken(text: try minted.text())
        XCTAssertEqual(scanned.relayInstanceID, "P")
        XCTAssertEqual(scanned.relayURL, "https://relay.test")
        XCTAssertEqual(scanned.responderStaticPublic, responder.publicKey)
        XCTAssertEqual(scanned.expiry, expiry)
        XCTAssertFalse(scanned.isExpired(now: Date()))
        XCTAssertTrue(scanned.isExpired(now: expiry))
    }

    func testMalformedTokenTextThrows() {
        for text in ["", "!!!", "AAAA", String(repeating: "A", count: 2000)] {
            XCTAssertThrowsError(try PigeonPairingToken(text: text), text) { err in
                XCTAssertEqual(err as? PigeonPairingError, .malformedToken)
            }
        }
    }

    func testExpiredTokenIsRefusedBeforeAnyIO() async throws {
        let responder = try PigeonIdentity.generate()
        let token = try PigeonPairingToken.mint(
            responder: responder, relayInstanceID: "P", relayURL: "https://127.0.0.1:1",
            expiry: Date(timeIntervalSince1970: 1))
        do {
            _ = try await PigeonPairing.initiate(token: try token.text(),
                                                 identity: try PigeonIdentity.generate())
            XCTFail("an expired token must not pair")
        } catch PigeonPairingError.tokenExpired {
        }
    }

    func testIdentityStoredRoundTrip() throws {
        let id = try PigeonIdentity.generate()
        let again = try PigeonIdentity(stored: id.stored())
        XCTAssertEqual(again.publicKey, id.publicKey)
        XCTAssertEqual(again.instanceID, id.instanceID)
        XCTAssertEqual(id.instanceID.count, Int(PIGEON_INSTANCE_ID_LEN))
        for bad in [Data(), Data(count: 31), Data(count: 33)] {
            XCTAssertThrowsError(try PigeonIdentity(stored: StoredIdentity(secret: bad))) { err in
                XCTAssertEqual(err as? PigeonPairingError, .invalidIdentity)
            }
        }
    }

    func testRelayEndpointNeverTraps() throws {
        XCTAssertEqual(try relayEndpoint("https://relay.test:4433").port, "4433")
        XCTAssertEqual(try relayEndpoint("https://relay.test").port, "4433")
        XCTAssertEqual(try relayEndpoint("https://relay.test:443").host, "relay.test")
        for bad in ["https://relay.test:70000", "https://relay.test:0", "relay.test", "", "https://:4433"] {
            XCTAssertThrowsError(try relayEndpoint(bad), bad)
        }
    }
}
