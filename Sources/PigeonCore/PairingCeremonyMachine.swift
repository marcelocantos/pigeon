// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Auto-generated from protocol definition. Do not edit.
// Source of truth: protocol/*.yaml

import Foundation

public enum PairingCeremonyResponderState: String, Sendable {
    case idle = "Idle"
    case registeringRelay = "RegisteringRelay"
    case waitingForMessage1 = "WaitingForMessage1"
    case awaitingConfirm = "AwaitingConfirm"
    case awaitingUserVerdict = "AwaitingUserVerdict"
    case awaitingPeerVerdict = "AwaitingPeerVerdict"
    case rejected = "Rejected"
    case paired = "Paired"
    case aborted = "Aborted"
}

public enum PairingCeremonyInitiatorState: String, Sendable {
    case idle = "Idle"
    case connectingRelay = "ConnectingRelay"
    case aborted = "Aborted"
    case awaitingMessage2 = "AwaitingMessage2"
    case awaitingUserVerdict = "AwaitingUserVerdict"
    case awaitingPeerVerdict = "AwaitingPeerVerdict"
    case rejected = "Rejected"
    case paired = "Paired"
}

/// The protocol transition table and shared type enums.
public enum PairingCeremonyProtocol {

    public enum MessageType: String, Sendable {
        case message1 = "message1"
        case message2 = "message2"
        case confirm = "confirm"
        case acceptToInitiator = "accept_to_initiator"
        case rejectToInitiator = "reject_to_initiator"
        case acceptToResponder = "accept_to_responder"
        case rejectToResponder = "reject_to_responder"
    }

    public enum ActionID: String, Sendable {
        case registerRelay = "register_relay"
        case mintToken = "mint_token"
        case writeMessage2 = "write_message2"
        case verifyConfirm = "verify_confirm"
        case storeRecord = "store_record"
        case decodeToken = "decode_token"
        case writeMessage1 = "write_message1"
        case readMessage2 = "read_message2"
    }

    public enum EventID: String, Sendable {
        case pairBegin = "pair_begin"
        case relayRegistered = "relay_registered"
        case userAccept = "user_accept"
        case userReject = "user_reject"
        case abort = "abort"
        case tokenAccepted = "token_accepted"
        case relayConnected = "relay_connected"
        case recvMessage1 = "recv_message1"
        case recvConfirm = "recv_confirm"
        case recvAcceptToResponder = "recv_accept_to_responder"
        case recvRejectToResponder = "recv_reject_to_responder"
        case recvMessage2 = "recv_message2"
        case recvAcceptToInitiator = "recv_accept_to_initiator"
        case recvRejectToInitiator = "recv_reject_to_initiator"
    }


    /// responder transitions.
    public static let responderInitial: PairingCeremonyResponderState = .idle

    public static let responderTransitions: [(from: String, to: String, on: String, onKind: String, guard: String?, action: String?, sends: [(to: String, msg: String)])] = [
        (from: "Idle", to: "RegisteringRelay", on: "pair_begin", onKind: "internal", guard: nil, action: "register_relay", sends: []),
        (from: "RegisteringRelay", to: "WaitingForMessage1", on: "relay_registered", onKind: "internal", guard: nil, action: "mint_token", sends: []),
        (from: "WaitingForMessage1", to: "AwaitingConfirm", on: "message1", onKind: "recv", guard: nil, action: "write_message2", sends: [(to: "initiator", msg: "message2")]),
        (from: "AwaitingConfirm", to: "AwaitingUserVerdict", on: "confirm", onKind: "recv", guard: nil, action: "verify_confirm", sends: []),
        (from: "AwaitingUserVerdict", to: "AwaitingPeerVerdict", on: "user_accept", onKind: "internal", guard: nil, action: nil, sends: [(to: "initiator", msg: "accept_to_initiator")]),
        (from: "AwaitingUserVerdict", to: "Rejected", on: "user_reject", onKind: "internal", guard: nil, action: nil, sends: [(to: "initiator", msg: "reject_to_initiator")]),
        (from: "AwaitingPeerVerdict", to: "Paired", on: "accept_to_responder", onKind: "recv", guard: nil, action: "store_record", sends: []),
        (from: "AwaitingPeerVerdict", to: "Rejected", on: "reject_to_responder", onKind: "recv", guard: nil, action: nil, sends: []),
        (from: "RegisteringRelay", to: "Aborted", on: "abort", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "WaitingForMessage1", to: "Aborted", on: "abort", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "AwaitingConfirm", to: "Aborted", on: "abort", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "AwaitingUserVerdict", to: "Aborted", on: "abort", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "AwaitingPeerVerdict", to: "Aborted", on: "abort", onKind: "internal", guard: nil, action: nil, sends: []),
    ]

    /// initiator transitions.
    public static let initiatorInitial: PairingCeremonyInitiatorState = .idle

    public static let initiatorTransitions: [(from: String, to: String, on: String, onKind: String, guard: String?, action: String?, sends: [(to: String, msg: String)])] = [
        (from: "Idle", to: "ConnectingRelay", on: "token_accepted", onKind: "internal", guard: nil, action: "decode_token", sends: []),
        (from: "Idle", to: "Aborted", on: "abort", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "ConnectingRelay", to: "AwaitingMessage2", on: "relay_connected", onKind: "internal", guard: nil, action: "write_message1", sends: [(to: "responder", msg: "message1")]),
        (from: "AwaitingMessage2", to: "AwaitingUserVerdict", on: "message2", onKind: "recv", guard: nil, action: "read_message2", sends: [(to: "responder", msg: "confirm")]),
        (from: "AwaitingUserVerdict", to: "AwaitingPeerVerdict", on: "user_accept", onKind: "internal", guard: nil, action: nil, sends: [(to: "responder", msg: "accept_to_responder")]),
        (from: "AwaitingUserVerdict", to: "Rejected", on: "user_reject", onKind: "internal", guard: nil, action: nil, sends: [(to: "responder", msg: "reject_to_responder")]),
        (from: "AwaitingPeerVerdict", to: "Paired", on: "accept_to_initiator", onKind: "recv", guard: nil, action: "store_record", sends: []),
        (from: "AwaitingPeerVerdict", to: "Rejected", on: "reject_to_initiator", onKind: "recv", guard: nil, action: nil, sends: []),
        (from: "ConnectingRelay", to: "Aborted", on: "abort", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "AwaitingMessage2", to: "Aborted", on: "abort", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "AwaitingUserVerdict", to: "Aborted", on: "abort", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "AwaitingPeerVerdict", to: "Aborted", on: "abort", onKind: "internal", guard: nil, action: nil, sends: []),
    ]
}

/// PairingCeremonyResponderMachine is the generated state machine for the responder actor.
public final class PairingCeremonyResponderMachine: @unchecked Sendable {
    public typealias MessageType = PairingCeremonyProtocol.MessageType
    public typealias ActionID = PairingCeremonyProtocol.ActionID
    public typealias EventID = PairingCeremonyProtocol.EventID

    public private(set) var state: PairingCeremonyResponderState
    public var responderTokenPsk: String // one-time psk the responder minted into the token
    public var responderPskConsumed: String // has a confirm record verified (consuming the psk)?
    public var responderPeerStatic: String // initiator static key the responder authenticated from message 1
    public var responderPeerEph: String // initiator ephemeral key from message 1
    public var responderSecret: String // pairing secret the responder sent in message 2
    public var responderCode: String // confirmation code from the responder's final handshake hash
    public var responderVerdict: String // the responder user's verdict
    public var responderPeerVerdict: String // the initiator's verdict as the responder received it

    public var actions: [ActionID: () throws -> Void] = [:]

    public init() {
        self.state = .idle
        self.responderTokenPsk = "none"
        self.responderPskConsumed = "false"
        self.responderPeerStatic = "none"
        self.responderPeerEph = "none"
        self.responderSecret = "none"
        self.responderCode = ""
        self.responderVerdict = "none"
        self.responderPeerVerdict = "none"
    }

    /// Handle any event (message receipt or internal). Returns emitted commands.
    @discardableResult
    public func handleEvent(_ ev: EventID) throws -> [String] {
        switch (state, ev) {
        case (.idle, .pairBegin):
            try actions[.registerRelay]?()
            state = .registeringRelay
            return []
        case (.registeringRelay, .relayRegistered):
            try actions[.mintToken]?()
            responderTokenPsk = "psk"
            state = .waitingForMessage1
            return []
        case (.waitingForMessage1, .recvMessage1):
            try actions[.writeMessage2]?()
            // responder_peer_static: recv_msg.static (set by action)
            // responder_peer_eph: recv_msg.eph (set by action)
            responderSecret = "pairing_secret"
            state = .awaitingConfirm
            return []
        case (.awaitingConfirm, .recvConfirm):
            try actions[.verifyConfirm]?()
            responderPskConsumed = "true"
            // responder_code: DeriveCode(HandshakeHash(responder_peer_static, responder_peer_eph, responder_static_pub, "responder_eph", responder_token_psk)) (set by action)
            state = .awaitingUserVerdict
            return []
        case (.awaitingUserVerdict, .userAccept):
            responderVerdict = "accept"
            state = .awaitingPeerVerdict
            return []
        case (.awaitingUserVerdict, .userReject):
            responderVerdict = "reject"
            state = .rejected
            return []
        case (.awaitingPeerVerdict, .recvAcceptToResponder):
            try actions[.storeRecord]?()
            responderPeerVerdict = "accept"
            state = .paired
            return []
        case (.awaitingPeerVerdict, .recvRejectToResponder):
            responderPeerVerdict = "reject"
            state = .rejected
            return []
        case (.registeringRelay, .abort):
            state = .aborted
            return []
        case (.waitingForMessage1, .abort):
            state = .aborted
            return []
        case (.awaitingConfirm, .abort):
            state = .aborted
            return []
        case (.awaitingUserVerdict, .abort):
            state = .aborted
            return []
        case (.awaitingPeerVerdict, .abort):
            state = .aborted
            return []
        default:
            return []
        }
    }

    /// Process a received message. Returns the new state, or nil if rejected.
    @discardableResult
    public func handleMessage(_ msg: MessageType) throws -> PairingCeremonyResponderState? {
        switch (state, msg) {
        case (.waitingForMessage1, .message1):
            try actions[.writeMessage2]?()
            // responder_peer_static: recv_msg.static (set by action)
            // responder_peer_eph: recv_msg.eph (set by action)
            responderSecret = "pairing_secret"
            state = .awaitingConfirm
            return state
        case (.awaitingConfirm, .confirm):
            try actions[.verifyConfirm]?()
            responderPskConsumed = "true"
            // responder_code: DeriveCode(HandshakeHash(responder_peer_static, responder_peer_eph, responder_static_pub, "responder_eph", responder_token_psk)) (set by action)
            state = .awaitingUserVerdict
            return state
        case (.awaitingPeerVerdict, .acceptToResponder):
            try actions[.storeRecord]?()
            responderPeerVerdict = "accept"
            state = .paired
            return state
        case (.awaitingPeerVerdict, .rejectToResponder):
            responderPeerVerdict = "reject"
            state = .rejected
            return state
        default:
            return nil
        }
    }

    /// Attempt an internal transition. Returns the new state, or nil if none available.
    @discardableResult
    public func step() throws -> PairingCeremonyResponderState? {
        switch state {
        case .idle:
            try actions[.registerRelay]?()
            state = .registeringRelay
            return state
        case .waitingForMessage1:
            state = .aborted
            return state
        case .awaitingConfirm:
            state = .aborted
            return state
        case .awaitingPeerVerdict:
            state = .aborted
            return state
        default:
            return nil
        }
    }
}

/// PairingCeremonyInitiatorMachine is the generated state machine for the initiator actor.
public final class PairingCeremonyInitiatorMachine: @unchecked Sendable {
    public typealias MessageType = PairingCeremonyProtocol.MessageType
    public typealias ActionID = PairingCeremonyProtocol.ActionID
    public typealias EventID = PairingCeremonyProtocol.EventID

    public private(set) var state: PairingCeremonyInitiatorState
    public var initiatorTokenStatic: String // responder static key from the token
    public var initiatorTokenPsk: String // psk from the token
    public var initiatorPeerEph: String // responder ephemeral key from message 2
    public var initiatorSecret: String // pairing secret decrypted from message 2
    public var initiatorCode: String // confirmation code from the initiator's final handshake hash
    public var initiatorVerdict: String // the initiator user's verdict
    public var initiatorPeerVerdict: String // the responder's verdict as the initiator received it

    public var actions: [ActionID: () throws -> Void] = [:]

    public init() {
        self.state = .idle
        self.initiatorTokenStatic = "none"
        self.initiatorTokenPsk = "none"
        self.initiatorPeerEph = "none"
        self.initiatorSecret = "none"
        self.initiatorCode = ""
        self.initiatorVerdict = "none"
        self.initiatorPeerVerdict = "none"
    }

    /// Handle any event (message receipt or internal). Returns emitted commands.
    @discardableResult
    public func handleEvent(_ ev: EventID) throws -> [String] {
        switch (state, ev) {
        case (.idle, .tokenAccepted):
            try actions[.decodeToken]?()
            initiatorTokenStatic = "responder_static"
            initiatorTokenPsk = "psk"
            state = .connectingRelay
            return []
        case (.idle, .abort):
            state = .aborted
            return []
        case (.connectingRelay, .relayConnected):
            try actions[.writeMessage1]?()
            state = .awaitingMessage2
            return []
        case (.awaitingMessage2, .recvMessage2):
            try actions[.readMessage2]?()
            // initiator_peer_eph: recv_msg.eph (set by action)
            // initiator_secret: recv_msg.secret (set by action)
            // initiator_code: DeriveCode(HandshakeHash(initiator_static_pub, "initiator_eph", initiator_token_static, recv_msg.eph, initiator_token_psk)) (set by action)
            state = .awaitingUserVerdict
            return []
        case (.awaitingUserVerdict, .userAccept):
            initiatorVerdict = "accept"
            state = .awaitingPeerVerdict
            return []
        case (.awaitingUserVerdict, .userReject):
            initiatorVerdict = "reject"
            state = .rejected
            return []
        case (.awaitingPeerVerdict, .recvAcceptToInitiator):
            try actions[.storeRecord]?()
            initiatorPeerVerdict = "accept"
            state = .paired
            return []
        case (.awaitingPeerVerdict, .recvRejectToInitiator):
            initiatorPeerVerdict = "reject"
            state = .rejected
            return []
        case (.connectingRelay, .abort):
            state = .aborted
            return []
        case (.awaitingMessage2, .abort):
            state = .aborted
            return []
        case (.awaitingUserVerdict, .abort):
            state = .aborted
            return []
        case (.awaitingPeerVerdict, .abort):
            state = .aborted
            return []
        default:
            return []
        }
    }

    /// Process a received message. Returns the new state, or nil if rejected.
    @discardableResult
    public func handleMessage(_ msg: MessageType) throws -> PairingCeremonyInitiatorState? {
        switch (state, msg) {
        case (.awaitingMessage2, .message2):
            try actions[.readMessage2]?()
            // initiator_peer_eph: recv_msg.eph (set by action)
            // initiator_secret: recv_msg.secret (set by action)
            // initiator_code: DeriveCode(HandshakeHash(initiator_static_pub, "initiator_eph", initiator_token_static, recv_msg.eph, initiator_token_psk)) (set by action)
            state = .awaitingUserVerdict
            return state
        case (.awaitingPeerVerdict, .acceptToInitiator):
            try actions[.storeRecord]?()
            initiatorPeerVerdict = "accept"
            state = .paired
            return state
        case (.awaitingPeerVerdict, .rejectToInitiator):
            initiatorPeerVerdict = "reject"
            state = .rejected
            return state
        default:
            return nil
        }
    }

    /// Attempt an internal transition. Returns the new state, or nil if none available.
    @discardableResult
    public func step() throws -> PairingCeremonyInitiatorState? {
        switch state {
        case .awaitingMessage2:
            state = .aborted
            return state
        case .awaitingPeerVerdict:
            state = .aborted
            return state
        default:
            return nil
        }
    }
}

