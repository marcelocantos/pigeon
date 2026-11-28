// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Unit tests for the regenerated pairing-ceremony state machines (protocol
// v2, docs/protocol-v2.md section 8). These exercise the spec produced by
// `cmd/protogen protocol/pairing.yaml` and so verify that the Swift,
// Kotlin, Go, C, TS, and TLA+ outputs all agree on state names,
// transition order, and action wiring.

import XCTest
@testable import Pigeon

typealias Responder = PairingCeremonyResponderMachine
typealias Initiator = PairingCeremonyInitiatorMachine

final class PairingCeremonyMachineTests: XCTestCase {

    // MARK: - responder

    func testResponderInitialStateIsIdle() {
        let m = Responder()
        XCTAssertEqual(m.state, .idle)
    }

    func testResponderHappyPath() throws {
        let m = Responder()
        var fired: [Responder.ActionID] = []
        let track: (Responder.ActionID) -> () throws -> Void = { id in
            { fired.append(id) }
        }
        m.actions[.registerRelay] = track(.registerRelay)
        m.actions[.mintToken]     = track(.mintToken)
        m.actions[.writeMessage2] = track(.writeMessage2)
        m.actions[.verifyConfirm] = track(.verifyConfirm)
        m.actions[.storeRecord]   = track(.storeRecord)

        try m.handleEvent(.pairBegin)
        XCTAssertEqual(m.state, .registeringRelay)
        try m.handleEvent(.relayRegistered)
        XCTAssertEqual(m.state, .waitingForMessage1)
        try m.handleEvent(.recvMessage1)
        XCTAssertEqual(m.state, .awaitingConfirm)
        try m.handleEvent(.recvConfirm)
        XCTAssertEqual(m.state, .awaitingUserVerdict)
        XCTAssertEqual(m.responderPskConsumed, "true")
        try m.handleEvent(.userAccept)
        XCTAssertEqual(m.state, .awaitingPeerVerdict)
        try m.handleEvent(.recvAcceptToResponder)
        XCTAssertEqual(m.state, .paired)

        XCTAssertEqual(fired, [
            .registerRelay, .mintToken, .writeMessage2, .verifyConfirm, .storeRecord,
        ])
    }

    func testResponderRejectVerdicts() throws {
        let own = Responder()
        try own.handleEvent(.pairBegin)
        try own.handleEvent(.relayRegistered)
        try own.handleEvent(.recvMessage1)
        try own.handleEvent(.recvConfirm)
        try own.handleEvent(.userReject)
        XCTAssertEqual(own.state, .rejected)

        let peer = Responder()
        try peer.handleEvent(.pairBegin)
        try peer.handleEvent(.relayRegistered)
        try peer.handleEvent(.recvMessage1)
        try peer.handleEvent(.recvConfirm)
        try peer.handleEvent(.userAccept)
        try peer.handleEvent(.recvRejectToResponder)
        XCTAssertEqual(peer.state, .rejected)
    }

    func testResponderAbortBeforeConfirm() throws {
        let m = Responder()
        try m.handleEvent(.pairBegin)
        try m.handleEvent(.relayRegistered)
        try m.handleEvent(.recvMessage1)
        XCTAssertEqual(m.state, .awaitingConfirm)
        try m.handleEvent(.abort)
        XCTAssertEqual(m.state, .aborted)
        XCTAssertEqual(m.responderPskConsumed, "false")
    }

    func testResponderActionThrowsPropagates() {
        let m = Responder()
        struct Boom: Error {}
        m.actions[.registerRelay] = { throw Boom() }
        XCTAssertThrowsError(try m.handleEvent(.pairBegin)) { err in
            XCTAssertTrue(err is Boom)
        }
    }

    // MARK: - initiator

    func testInitiatorInitialStateIsIdle() {
        let m = Initiator()
        XCTAssertEqual(m.state, .idle)
    }

    func testInitiatorHappyPath() throws {
        let m = Initiator()
        var fired: [Initiator.ActionID] = []
        let track: (Initiator.ActionID) -> () throws -> Void = { id in
            { fired.append(id) }
        }
        m.actions[.decodeToken]   = track(.decodeToken)
        m.actions[.writeMessage1] = track(.writeMessage1)
        m.actions[.readMessage2]  = track(.readMessage2)
        m.actions[.storeRecord]   = track(.storeRecord)

        try m.handleEvent(.tokenAccepted)
        XCTAssertEqual(m.state, .connectingRelay)
        try m.handleEvent(.relayConnected)
        XCTAssertEqual(m.state, .awaitingMessage2)
        try m.handleEvent(.recvMessage2)
        XCTAssertEqual(m.state, .awaitingUserVerdict)
        try m.handleEvent(.userAccept)
        XCTAssertEqual(m.state, .awaitingPeerVerdict)
        try m.handleEvent(.recvAcceptToInitiator)
        XCTAssertEqual(m.state, .paired)

        XCTAssertEqual(fired, [.decodeToken, .writeMessage1, .readMessage2, .storeRecord])
    }

    func testInitiatorExpiredTokenAborts() throws {
        let m = Initiator()
        try m.handleEvent(.abort)
        XCTAssertEqual(m.state, .aborted)
    }

    func testInitiatorPeerReject() throws {
        let m = Initiator()
        try m.handleEvent(.tokenAccepted)
        try m.handleEvent(.relayConnected)
        try m.handleEvent(.recvMessage2)
        try m.handleEvent(.userAccept)
        try m.handleEvent(.recvRejectToInitiator)
        XCTAssertEqual(m.state, .rejected)
    }

    // MARK: - protocol surface

    func testMessageTypesMatchYAML() {
        XCTAssertEqual(PairingCeremonyProtocol.MessageType.message1.rawValue,          "message1")
        XCTAssertEqual(PairingCeremonyProtocol.MessageType.message2.rawValue,          "message2")
        XCTAssertEqual(PairingCeremonyProtocol.MessageType.confirm.rawValue,           "confirm")
        XCTAssertEqual(PairingCeremonyProtocol.MessageType.acceptToInitiator.rawValue, "accept_to_initiator")
        XCTAssertEqual(PairingCeremonyProtocol.MessageType.rejectToInitiator.rawValue, "reject_to_initiator")
        XCTAssertEqual(PairingCeremonyProtocol.MessageType.acceptToResponder.rawValue, "accept_to_responder")
        XCTAssertEqual(PairingCeremonyProtocol.MessageType.rejectToResponder.rawValue, "reject_to_responder")
    }

    func testActionIDsMatchYAML() {
        XCTAssertEqual(PairingCeremonyProtocol.ActionID.registerRelay.rawValue, "register_relay")
        XCTAssertEqual(PairingCeremonyProtocol.ActionID.mintToken.rawValue,     "mint_token")
        XCTAssertEqual(PairingCeremonyProtocol.ActionID.writeMessage2.rawValue, "write_message2")
        XCTAssertEqual(PairingCeremonyProtocol.ActionID.verifyConfirm.rawValue, "verify_confirm")
        XCTAssertEqual(PairingCeremonyProtocol.ActionID.storeRecord.rawValue,   "store_record")
        XCTAssertEqual(PairingCeremonyProtocol.ActionID.decodeToken.rawValue,   "decode_token")
        XCTAssertEqual(PairingCeremonyProtocol.ActionID.writeMessage1.rawValue, "write_message1")
        XCTAssertEqual(PairingCeremonyProtocol.ActionID.readMessage2.rawValue,  "read_message2")
    }
}
