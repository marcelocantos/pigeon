// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Auto-generated from protocol definition. Do not edit.
// Source of truth: protocol/*.yaml

import Foundation

public enum SessionBackendState: String, Sendable {
    case paired = "Paired"
    case lookupRecord = "LookupRecord"
    case awaitConfirm = "AwaitConfirm"
    case sessionActive = "SessionActive"
    case relayConnected = "RelayConnected"
    case candidatesAdvertised = "CandidatesAdvertised"
    case altActive = "AltActive"
    case relayBackoff = "RelayBackoff"
    case altDegraded = "AltDegraded"
}

public enum SessionClientState: String, Sendable {
    case paired = "Paired"
    case reconnect = "Reconnect"
    case awaitMessage2 = "AwaitMessage2"
    case sessionActive = "SessionActive"
    case relayConnected = "RelayConnected"
    case pairDialing = "PairDialing"
    case pairChecking = "PairChecking"
    case altActive = "AltActive"
    case relayFallback = "RelayFallback"
}

public enum SessionRelayState: String, Sendable {
    case idle = "Idle"
    case backendRegistered = "BackendRegistered"
    case bridged = "Bridged"
}

/// Protocol wire constants shared across all platforms.
public enum SessionWire {
    public static let fragHeaderSize = 8
    public static let maxDatagramPayload = 1200
    public static let fragmentTimeoutMs = 5000 // ms
    public static let candHost = "host"
    public static let candSrflx = "srflx"
    public static let maxMessageSize = 1048576
    public static let lengthPrefixSize = 4
    public static let pingIntervalMs = 5000 // ms
    public static let pongTimeoutMs = 4000 // ms
    public static let maxPingFailures = 3
    public static let maxBackoffLevel = 5
}

/// The protocol transition table and shared type enums.
public enum SessionProtocol {

    public enum MessageType: String, Sendable {
        case sessionMessage1 = "session_message1"
        case sessionMessage2 = "session_message2"
        case sessionConfirm = "session_confirm"
        case candidates = "candidates"
        case pairCheck = "pair_check"
        case pairCheckAck = "pair_check_ack"
        case pathPing = "path_ping"
        case pathPong = "path_pong"
    }

    public enum GuardID: String, Sendable {
        case recordKnown = "record_known"
        case recordUnknown = "record_unknown"
        case confirmValid = "confirm_valid"
        case confirmInvalid = "confirm_invalid"
        case challengeValid = "challenge_valid"
        case challengeInvalid = "challenge_invalid"
        case altEnabled = "alt_enabled"
        case altDisabled = "alt_disabled"
        case localCandidatesAvailable = "local_candidates_available"
        case underMaxFailures = "under_max_failures"
        case atMaxFailures = "at_max_failures"
    }

    public enum ActionID: String, Sendable {
        case writeMessage2 = "write_message2"
        case activateLan = "activate_lan"
        case fallbackToRelay = "fallback_to_relay"
        case resetFailures = "reset_failures"
        case dialCandidate = "dial_candidate"
        case bridgeStreams = "bridge_streams"
        case unbridge = "unbridge"
    }

    public enum EventID: String, Sendable {
        case appSend = "app_send"
        case appRecv = "app_recv"
        case appSendDatagram = "app_send_datagram"
        case appRecvDatagram = "app_recv_datagram"
        case appClose = "app_close"
        case appForceFallback = "app_force_fallback"
        case relayStreamData = "relay_stream_data"
        case relayStreamError = "relay_stream_error"
        case relayDatagram = "relay_datagram"
        case altStreamData = "alt_stream_data"
        case altStreamError = "alt_stream_error"
        case altDatagram = "alt_datagram"
        case dialOk = "dial_ok"
        case dialFailed = "dial_failed"
        case pairCheckOk = "pair_check_ok"
        case pingTimeout = "ping_timeout"
        case pingTick = "ping_tick"
        case backoffExpired = "backoff_expired"
        case candidatesTimeout = "candidates_timeout"
        case lookup = "lookup"
        case handshakeDeadline = "handshake_deadline"
        case sessionEstablished = "session_established"
        case candidatesGathered = "candidates_gathered"
        case candidatesChanged = "candidates_changed"
        case candidatesRefreshTick = "candidates_refresh_tick"
        case disconnect = "disconnect"
        case appLaunch = "app_launch"
        case relayConnected = "relay_connected"
        case verifyTimeout = "verify_timeout"
        case altError = "alt_error"
        case relayOk = "relay_ok"
        case backendRegister = "backend_register"
        case clientConnect = "client_connect"
        case clientDisconnect = "client_disconnect"
        case backendDisconnect = "backend_disconnect"
        case recvSessionMessage1 = "recv_session_message1"
        case recvSessionConfirm = "recv_session_confirm"
        case recvPairCheck = "recv_pair_check"
        case recvPathPong = "recv_path_pong"
        case recvSessionMessage2 = "recv_session_message2"
        case recvCandidates = "recv_candidates"
        case recvPairCheckAck = "recv_pair_check_ack"
        case recvPathPing = "recv_path_ping"
    }

    public enum CmdID: String, Sendable {
        case writeActiveStream = "write_active_stream"
        case sendActiveDatagram = "send_active_datagram"
        case sendPathPing = "send_path_ping"
        case sendPathPong = "send_path_pong"
        case sendCandidates = "send_candidates"
        case sendPairCheck = "send_pair_check"
        case sendPairCheckAck = "send_pair_check_ack"
        case dialCandidate = "dial_candidate"
        case deliverRecv = "deliver_recv"
        case deliverRecvError = "deliver_recv_error"
        case deliverRecvDatagram = "deliver_recv_datagram"
        case startAltStreamReader = "start_alt_stream_reader"
        case stopAltStreamReader = "stop_alt_stream_reader"
        case startAltDgReader = "start_alt_dg_reader"
        case stopAltDgReader = "stop_alt_dg_reader"
        case startMonitor = "start_monitor"
        case stopMonitor = "stop_monitor"
        case startPongTimeout = "start_pong_timeout"
        case cancelPongTimeout = "cancel_pong_timeout"
        case startBackoffTimer = "start_backoff_timer"
        case closeAltPath = "close_alt_path"
        case signalAltReady = "signal_alt_ready"
        case resetAltReady = "reset_alt_ready"
        case setCryptoDatagram = "set_crypto_datagram"
    }


    /// backend transitions.
    public static let backendInitial: SessionBackendState = .paired

    public static let backendTransitions: [(from: String, to: String, on: String, onKind: String, guard: String?, action: String?, sends: [(to: String, msg: String)])] = [
        (from: "Paired", to: "LookupRecord", on: "session_message1", onKind: "recv", guard: nil, action: nil, sends: []),
        (from: "LookupRecord", to: "AwaitConfirm", on: "lookup", onKind: "internal", guard: "record_known", action: "write_message2", sends: [(to: "client", msg: "session_message2")]),
        (from: "LookupRecord", to: "Paired", on: "lookup", onKind: "internal", guard: "record_unknown", action: nil, sends: []),
        (from: "AwaitConfirm", to: "SessionActive", on: "session_confirm", onKind: "recv", guard: "confirm_valid", action: nil, sends: []),
        (from: "AwaitConfirm", to: "Paired", on: "session_confirm", onKind: "recv", guard: "confirm_invalid", action: nil, sends: []),
        (from: "AwaitConfirm", to: "Paired", on: "handshake_deadline", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "SessionActive", to: "RelayConnected", on: "session_established", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "RelayConnected", to: "CandidatesAdvertised", on: "candidates_gathered", onKind: "internal", guard: nil, action: nil, sends: [(to: "client", msg: "candidates")]),
        (from: "CandidatesAdvertised", to: "AltActive", on: "pair_check", onKind: "recv", guard: "challenge_valid", action: "activate_lan", sends: [(to: "client", msg: "pair_check_ack")]),
        (from: "CandidatesAdvertised", to: "RelayConnected", on: "pair_check", onKind: "recv", guard: "challenge_invalid", action: nil, sends: []),
        (from: "CandidatesAdvertised", to: "RelayBackoff", on: "candidates_timeout", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "AltActive", to: "AltActive", on: "ping_tick", onKind: "internal", guard: nil, action: nil, sends: [(to: "client", msg: "path_ping")]),
        (from: "AltActive", to: "AltDegraded", on: "ping_timeout", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "AltDegraded", to: "AltDegraded", on: "ping_tick", onKind: "internal", guard: nil, action: nil, sends: [(to: "client", msg: "path_ping")]),
        (from: "AltActive", to: "RelayBackoff", on: "alt_stream_error", onKind: "internal", guard: nil, action: "fallback_to_relay", sends: []),
        (from: "AltDegraded", to: "RelayBackoff", on: "alt_stream_error", onKind: "internal", guard: nil, action: "fallback_to_relay", sends: []),
        (from: "AltDegraded", to: "AltActive", on: "path_pong", onKind: "recv", guard: nil, action: "reset_failures", sends: []),
        (from: "AltDegraded", to: "AltDegraded", on: "ping_timeout", onKind: "internal", guard: "under_max_failures", action: nil, sends: []),
        (from: "AltDegraded", to: "RelayBackoff", on: "ping_timeout", onKind: "internal", guard: "at_max_failures", action: "fallback_to_relay", sends: []),
        (from: "RelayBackoff", to: "CandidatesAdvertised", on: "backoff_expired", onKind: "internal", guard: nil, action: nil, sends: [(to: "client", msg: "candidates")]),
        (from: "RelayBackoff", to: "CandidatesAdvertised", on: "candidates_changed", onKind: "internal", guard: nil, action: nil, sends: [(to: "client", msg: "candidates")]),
        (from: "RelayConnected", to: "CandidatesAdvertised", on: "candidates_refresh_tick", onKind: "internal", guard: "local_candidates_available", action: nil, sends: [(to: "client", msg: "candidates")]),
        (from: "CandidatesAdvertised", to: "RelayConnected", on: "app_force_fallback", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "AltActive", to: "RelayBackoff", on: "app_force_fallback", onKind: "internal", guard: nil, action: "fallback_to_relay", sends: []),
        (from: "AltDegraded", to: "RelayBackoff", on: "app_force_fallback", onKind: "internal", guard: nil, action: "fallback_to_relay", sends: []),
        (from: "RelayConnected", to: "Paired", on: "disconnect", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "RelayConnected", to: "RelayConnected", on: "app_send", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "CandidatesAdvertised", to: "CandidatesAdvertised", on: "app_send", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "AltActive", to: "AltActive", on: "app_send", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "AltDegraded", to: "AltDegraded", on: "app_send", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "RelayBackoff", to: "RelayBackoff", on: "app_send", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "RelayConnected", to: "RelayConnected", on: "relay_stream_data", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "CandidatesAdvertised", to: "CandidatesAdvertised", on: "relay_stream_data", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "AltActive", to: "AltActive", on: "relay_stream_data", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "AltDegraded", to: "AltDegraded", on: "relay_stream_data", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "RelayBackoff", to: "RelayBackoff", on: "relay_stream_data", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "RelayConnected", to: "RelayConnected", on: "relay_stream_error", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "CandidatesAdvertised", to: "CandidatesAdvertised", on: "relay_stream_error", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "AltActive", to: "AltActive", on: "relay_stream_error", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "AltDegraded", to: "AltDegraded", on: "relay_stream_error", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "RelayBackoff", to: "RelayBackoff", on: "relay_stream_error", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "RelayConnected", to: "RelayConnected", on: "app_send_datagram", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "CandidatesAdvertised", to: "CandidatesAdvertised", on: "app_send_datagram", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "AltActive", to: "AltActive", on: "app_send_datagram", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "AltDegraded", to: "AltDegraded", on: "app_send_datagram", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "RelayBackoff", to: "RelayBackoff", on: "app_send_datagram", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "RelayConnected", to: "RelayConnected", on: "relay_datagram", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "CandidatesAdvertised", to: "CandidatesAdvertised", on: "relay_datagram", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "AltActive", to: "AltActive", on: "relay_datagram", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "AltDegraded", to: "AltDegraded", on: "relay_datagram", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "RelayBackoff", to: "RelayBackoff", on: "relay_datagram", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "AltActive", to: "AltActive", on: "alt_stream_data", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "AltDegraded", to: "AltDegraded", on: "alt_stream_data", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "AltActive", to: "AltActive", on: "alt_datagram", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "AltDegraded", to: "AltDegraded", on: "alt_datagram", onKind: "internal", guard: nil, action: nil, sends: []),
    ]

    /// client transitions.
    public static let clientInitial: SessionClientState = .paired

    public static let clientTransitions: [(from: String, to: String, on: String, onKind: String, guard: String?, action: String?, sends: [(to: String, msg: String)])] = [
        (from: "Paired", to: "Reconnect", on: "app_launch", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "Reconnect", to: "AwaitMessage2", on: "relay_connected", onKind: "internal", guard: nil, action: nil, sends: [(to: "backend", msg: "session_message1")]),
        (from: "AwaitMessage2", to: "SessionActive", on: "session_message2", onKind: "recv", guard: nil, action: nil, sends: [(to: "backend", msg: "session_confirm")]),
        (from: "SessionActive", to: "RelayConnected", on: "session_established", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "RelayConnected", to: "PairDialing", on: "candidates", onKind: "recv", guard: "alt_enabled", action: "dial_candidate", sends: []),
        (from: "RelayConnected", to: "RelayConnected", on: "candidates", onKind: "recv", guard: "alt_disabled", action: nil, sends: []),
        (from: "PairDialing", to: "PairChecking", on: "dial_ok", onKind: "internal", guard: nil, action: nil, sends: [(to: "backend", msg: "pair_check")]),
        (from: "PairDialing", to: "RelayConnected", on: "dial_failed", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "PairChecking", to: "AltActive", on: "pair_check_ack", onKind: "recv", guard: nil, action: "activate_lan", sends: []),
        (from: "PairChecking", to: "RelayConnected", on: "verify_timeout", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "AltActive", to: "AltActive", on: "path_ping", onKind: "recv", guard: nil, action: nil, sends: [(to: "backend", msg: "path_pong")]),
        (from: "AltActive", to: "RelayFallback", on: "alt_error", onKind: "internal", guard: nil, action: "fallback_to_relay", sends: []),
        (from: "AltActive", to: "RelayFallback", on: "alt_stream_error", onKind: "internal", guard: nil, action: "fallback_to_relay", sends: []),
        (from: "RelayFallback", to: "RelayConnected", on: "relay_ok", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "AltActive", to: "PairDialing", on: "candidates", onKind: "recv", guard: "alt_enabled", action: "dial_candidate", sends: []),
        (from: "PairDialing", to: "RelayConnected", on: "app_force_fallback", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "PairChecking", to: "RelayConnected", on: "app_force_fallback", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "AltActive", to: "RelayConnected", on: "app_force_fallback", onKind: "internal", guard: nil, action: "fallback_to_relay", sends: []),
        (from: "RelayConnected", to: "Paired", on: "disconnect", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "RelayConnected", to: "RelayConnected", on: "app_send", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "PairDialing", to: "PairDialing", on: "app_send", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "PairChecking", to: "PairChecking", on: "app_send", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "AltActive", to: "AltActive", on: "app_send", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "RelayFallback", to: "RelayFallback", on: "app_send", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "RelayConnected", to: "RelayConnected", on: "relay_stream_data", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "PairDialing", to: "PairDialing", on: "relay_stream_data", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "PairChecking", to: "PairChecking", on: "relay_stream_data", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "AltActive", to: "AltActive", on: "relay_stream_data", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "RelayFallback", to: "RelayFallback", on: "relay_stream_data", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "RelayConnected", to: "RelayConnected", on: "relay_stream_error", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "PairDialing", to: "PairDialing", on: "relay_stream_error", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "PairChecking", to: "PairChecking", on: "relay_stream_error", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "AltActive", to: "AltActive", on: "relay_stream_error", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "RelayFallback", to: "RelayFallback", on: "relay_stream_error", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "RelayConnected", to: "RelayConnected", on: "app_send_datagram", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "PairDialing", to: "PairDialing", on: "app_send_datagram", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "PairChecking", to: "PairChecking", on: "app_send_datagram", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "AltActive", to: "AltActive", on: "app_send_datagram", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "RelayFallback", to: "RelayFallback", on: "app_send_datagram", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "RelayConnected", to: "RelayConnected", on: "relay_datagram", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "PairDialing", to: "PairDialing", on: "relay_datagram", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "PairChecking", to: "PairChecking", on: "relay_datagram", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "AltActive", to: "AltActive", on: "relay_datagram", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "RelayFallback", to: "RelayFallback", on: "relay_datagram", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "AltActive", to: "AltActive", on: "alt_stream_data", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "AltActive", to: "AltActive", on: "alt_datagram", onKind: "internal", guard: nil, action: nil, sends: []),
    ]

    /// relay transitions.
    public static let relayInitial: SessionRelayState = .idle

    public static let relayTransitions: [(from: String, to: String, on: String, onKind: String, guard: String?, action: String?, sends: [(to: String, msg: String)])] = [
        (from: "Idle", to: "BackendRegistered", on: "backend_register", onKind: "internal", guard: nil, action: nil, sends: []),
        (from: "BackendRegistered", to: "Bridged", on: "client_connect", onKind: "internal", guard: nil, action: "bridge_streams", sends: []),
        (from: "Bridged", to: "BackendRegistered", on: "client_disconnect", onKind: "internal", guard: nil, action: "unbridge", sends: []),
        (from: "BackendRegistered", to: "Idle", on: "backend_disconnect", onKind: "internal", guard: nil, action: nil, sends: []),
    ]
}

/// SessionBackendMachine is the generated state machine for the backend actor.
public final class SessionBackendMachine: @unchecked Sendable {
    public typealias MessageType = SessionProtocol.MessageType
    public typealias GuardID = SessionProtocol.GuardID
    public typealias ActionID = SessionProtocol.ActionID
    public typealias EventID = SessionProtocol.EventID
    public typealias CmdID = SessionProtocol.CmdID

    public private(set) var state: SessionBackendState
    public var receivedPeerStatic: String // initiator static key decrypted from session_message1
    public var receivedClientEph: String // initiator ephemeral from session_message1
    public var backendSessionEph: String // the backend's fresh ephemeral for this handshake (session_message2)
    public var confirmedSessionKey: String // key the accepted confirm record was sealed under
    public var pingFailures: Int // consecutive failed pings
    public var backoffLevel: Int // exponential backoff level
    public var bActivePath: String // backend active path
    public var bDispatcherPath: String // backend datagram dispatcher binding
    public var monitorTarget: String // health monitor target
    public var altSignal: String // AltReady notification state

    public var guards: [GuardID: () -> Bool] = [:]
    public var actions: [ActionID: () throws -> Void] = [:]

    public init() {
        self.state = .paired
        self.receivedPeerStatic = "none"
        self.receivedClientEph = "none"
        self.backendSessionEph = "none"
        self.confirmedSessionKey = ""
        self.pingFailures = 0
        self.backoffLevel = 0
        self.bActivePath = "relay"
        self.bDispatcherPath = "relay"
        self.monitorTarget = "none"
        self.altSignal = "pending"
    }

    /// Handle any event (message receipt or internal). Returns emitted commands.
    @discardableResult
    public func handleEvent(_ ev: EventID) throws -> [CmdID] {
        switch (state, ev) {
        case (.paired, .recvSessionMessage1):
            // received_peer_static: recv_msg.static (set by action)
            // received_client_eph: recv_msg.eph (set by action)
            state = .lookupRecord
            return []
        case (.lookupRecord, .lookup) where guards[.recordKnown]?() == true:
            try actions[.writeMessage2]?()
            backendSessionEph = "backend_eph"
            state = .awaitConfirm
            return []
        case (.lookupRecord, .lookup) where guards[.recordUnknown]?() == true:
            state = .paired
            return []
        case (.awaitConfirm, .recvSessionConfirm) where guards[.confirmValid]?() == true:
            // confirmed_session_key: recv_msg.key (set by action)
            state = .sessionActive
            return []
        case (.awaitConfirm, .recvSessionConfirm) where guards[.confirmInvalid]?() == true:
            state = .paired
            return []
        case (.awaitConfirm, .handshakeDeadline):
            state = .paired
            return []
        case (.sessionActive, .sessionEstablished):
            state = .relayConnected
            return []
        case (.relayConnected, .candidatesGathered):
            state = .candidatesAdvertised
            return [.sendCandidates]
        case (.candidatesAdvertised, .recvPairCheck) where guards[.challengeValid]?() == true:
            try actions[.activateLan]?()
            pingFailures = 0
            backoffLevel = 0
            bActivePath = "alt"
            bDispatcherPath = "alt"
            monitorTarget = "alt"
            altSignal = "ready"
            state = .altActive
            return [.sendPairCheckAck, .startAltStreamReader, .startAltDgReader, .startMonitor, .signalAltReady, .setCryptoDatagram]
        case (.candidatesAdvertised, .recvPairCheck) where guards[.challengeInvalid]?() == true:
            state = .relayConnected
            return []
        case (.candidatesAdvertised, .candidatesTimeout):
            // backoff_level: Min(backoff_level + 1, max_backoff_level) (set by action)
            altSignal = "pending"
            state = .relayBackoff
            return [.resetAltReady, .startBackoffTimer]
        case (.altActive, .pingTick):
            state = .altActive
            return [.sendPathPing, .startPongTimeout]
        case (.altActive, .pingTimeout):
            pingFailures = 1
            state = .altDegraded
            return []
        case (.altDegraded, .pingTick):
            state = .altDegraded
            return [.sendPathPing, .startPongTimeout]
        case (.altActive, .altStreamError):
            try actions[.fallbackToRelay]?()
            // backoff_level: Min(backoff_level + 1, max_backoff_level) (set by action)
            bActivePath = "relay"
            bDispatcherPath = "relay"
            monitorTarget = "none"
            altSignal = "pending"
            pingFailures = 0
            state = .relayBackoff
            return [.stopMonitor, .stopAltStreamReader, .stopAltDgReader, .closeAltPath, .resetAltReady, .startBackoffTimer]
        case (.altDegraded, .altStreamError):
            try actions[.fallbackToRelay]?()
            // backoff_level: Min(backoff_level + 1, max_backoff_level) (set by action)
            bActivePath = "relay"
            bDispatcherPath = "relay"
            monitorTarget = "none"
            altSignal = "pending"
            pingFailures = 0
            state = .relayBackoff
            return [.stopMonitor, .stopAltStreamReader, .stopAltDgReader, .closeAltPath, .resetAltReady, .startBackoffTimer]
        case (.altDegraded, .recvPathPong):
            try actions[.resetFailures]?()
            pingFailures = 0
            state = .altActive
            return [.cancelPongTimeout]
        case (.altDegraded, .pingTimeout) where guards[.underMaxFailures]?() == true:
            // ping_failures: ping_failures + 1 (set by action)
            state = .altDegraded
            return []
        case (.altDegraded, .pingTimeout) where guards[.atMaxFailures]?() == true:
            try actions[.fallbackToRelay]?()
            // backoff_level: Min(backoff_level + 1, max_backoff_level) (set by action)
            bActivePath = "relay"
            bDispatcherPath = "relay"
            monitorTarget = "none"
            altSignal = "pending"
            pingFailures = 0
            state = .relayBackoff
            return [.stopMonitor, .stopAltStreamReader, .stopAltDgReader, .closeAltPath, .resetAltReady, .startBackoffTimer]
        case (.relayBackoff, .backoffExpired):
            state = .candidatesAdvertised
            return [.sendCandidates]
        case (.relayBackoff, .candidatesChanged):
            backoffLevel = 0
            state = .candidatesAdvertised
            return [.sendCandidates]
        case (.relayConnected, .candidatesRefreshTick) where guards[.localCandidatesAvailable]?() == true:
            state = .candidatesAdvertised
            return [.sendCandidates]
        case (.candidatesAdvertised, .appForceFallback):
            altSignal = "pending"
            state = .relayConnected
            return [.resetAltReady]
        case (.altActive, .appForceFallback):
            try actions[.fallbackToRelay]?()
            // backoff_level: Min(backoff_level + 1, max_backoff_level) (set by action)
            bActivePath = "relay"
            bDispatcherPath = "relay"
            monitorTarget = "none"
            altSignal = "pending"
            pingFailures = 0
            state = .relayBackoff
            return [.stopMonitor, .cancelPongTimeout, .stopAltStreamReader, .stopAltDgReader, .closeAltPath, .resetAltReady, .startBackoffTimer]
        case (.altDegraded, .appForceFallback):
            try actions[.fallbackToRelay]?()
            // backoff_level: Min(backoff_level + 1, max_backoff_level) (set by action)
            bActivePath = "relay"
            bDispatcherPath = "relay"
            monitorTarget = "none"
            altSignal = "pending"
            pingFailures = 0
            state = .relayBackoff
            return [.stopMonitor, .cancelPongTimeout, .stopAltStreamReader, .stopAltDgReader, .closeAltPath, .resetAltReady, .startBackoffTimer]
        case (.relayConnected, .disconnect):
            state = .paired
            return []
        case (.relayConnected, .appSend):
            state = .relayConnected
            return [.writeActiveStream]
        case (.candidatesAdvertised, .appSend):
            state = .candidatesAdvertised
            return [.writeActiveStream]
        case (.altActive, .appSend):
            state = .altActive
            return [.writeActiveStream]
        case (.altDegraded, .appSend):
            state = .altDegraded
            return [.writeActiveStream]
        case (.relayBackoff, .appSend):
            state = .relayBackoff
            return [.writeActiveStream]
        case (.relayConnected, .relayStreamData):
            state = .relayConnected
            return [.deliverRecv]
        case (.candidatesAdvertised, .relayStreamData):
            state = .candidatesAdvertised
            return [.deliverRecv]
        case (.altActive, .relayStreamData):
            state = .altActive
            return [.deliverRecv]
        case (.altDegraded, .relayStreamData):
            state = .altDegraded
            return [.deliverRecv]
        case (.relayBackoff, .relayStreamData):
            state = .relayBackoff
            return [.deliverRecv]
        case (.relayConnected, .relayStreamError):
            state = .relayConnected
            return [.deliverRecvError]
        case (.candidatesAdvertised, .relayStreamError):
            state = .candidatesAdvertised
            return [.deliverRecvError]
        case (.altActive, .relayStreamError):
            state = .altActive
            return [.deliverRecvError]
        case (.altDegraded, .relayStreamError):
            state = .altDegraded
            return [.deliverRecvError]
        case (.relayBackoff, .relayStreamError):
            state = .relayBackoff
            return [.deliverRecvError]
        case (.relayConnected, .appSendDatagram):
            state = .relayConnected
            return [.sendActiveDatagram]
        case (.candidatesAdvertised, .appSendDatagram):
            state = .candidatesAdvertised
            return [.sendActiveDatagram]
        case (.altActive, .appSendDatagram):
            state = .altActive
            return [.sendActiveDatagram]
        case (.altDegraded, .appSendDatagram):
            state = .altDegraded
            return [.sendActiveDatagram]
        case (.relayBackoff, .appSendDatagram):
            state = .relayBackoff
            return [.sendActiveDatagram]
        case (.relayConnected, .relayDatagram):
            state = .relayConnected
            return [.deliverRecvDatagram]
        case (.candidatesAdvertised, .relayDatagram):
            state = .candidatesAdvertised
            return [.deliverRecvDatagram]
        case (.altActive, .relayDatagram):
            state = .altActive
            return [.deliverRecvDatagram]
        case (.altDegraded, .relayDatagram):
            state = .altDegraded
            return [.deliverRecvDatagram]
        case (.relayBackoff, .relayDatagram):
            state = .relayBackoff
            return [.deliverRecvDatagram]
        case (.altActive, .altStreamData):
            state = .altActive
            return [.deliverRecv]
        case (.altDegraded, .altStreamData):
            state = .altDegraded
            return [.deliverRecv]
        case (.altActive, .altDatagram):
            state = .altActive
            return [.deliverRecvDatagram]
        case (.altDegraded, .altDatagram):
            state = .altDegraded
            return [.deliverRecvDatagram]
        default:
            return []
        }
    }

    /// Process a received message. Returns the new state, or nil if rejected.
    @discardableResult
    public func handleMessage(_ msg: MessageType) throws -> SessionBackendState? {
        switch (state, msg) {
        case (.paired, .sessionMessage1):
            // received_peer_static: recv_msg.static (set by action)
            // received_client_eph: recv_msg.eph (set by action)
            state = .lookupRecord
            return state
        case (.awaitConfirm, .sessionConfirm) where guards[.confirmValid]?() == true:
            // confirmed_session_key: recv_msg.key (set by action)
            state = .sessionActive
            return state
        case (.awaitConfirm, .sessionConfirm) where guards[.confirmInvalid]?() == true:
            state = .paired
            return state
        case (.candidatesAdvertised, .pairCheck) where guards[.challengeValid]?() == true:
            try actions[.activateLan]?()
            pingFailures = 0
            backoffLevel = 0
            bActivePath = "alt"
            bDispatcherPath = "alt"
            monitorTarget = "alt"
            altSignal = "ready"
            state = .altActive
            return state
        case (.candidatesAdvertised, .pairCheck) where guards[.challengeInvalid]?() == true:
            state = .relayConnected
            return state
        case (.altDegraded, .pathPong):
            try actions[.resetFailures]?()
            pingFailures = 0
            state = .altActive
            return state
        default:
            return nil
        }
    }

    /// Attempt an internal transition. Returns the new state, or nil if none available.
    @discardableResult
    public func step() throws -> SessionBackendState? {
        switch state {
        case .lookupRecord:
            if guards[.recordKnown]?() == true {
                try actions[.writeMessage2]?()
                backendSessionEph = "backend_eph"
                state = .awaitConfirm
                return state
            }
            if guards[.recordUnknown]?() == true {
                state = .paired
                return state
            }
            return nil
        case .awaitConfirm:
            state = .paired
            return state
        case .sessionActive:
            state = .relayConnected
            return state
        default:
            return nil
        }
    }
}

/// SessionClientMachine is the generated state machine for the client actor.
public final class SessionClientMachine: @unchecked Sendable {
    public typealias MessageType = SessionProtocol.MessageType
    public typealias GuardID = SessionProtocol.GuardID
    public typealias ActionID = SessionProtocol.ActionID
    public typealias EventID = SessionProtocol.EventID
    public typealias CmdID = SessionProtocol.CmdID

    public private(set) var state: SessionClientState
    public var cActivePath: String // client active path
    public var cDispatcherPath: String // client datagram dispatcher binding
    public var altSignal: String // AltReady notification state

    public var guards: [GuardID: () -> Bool] = [:]
    public var actions: [ActionID: () throws -> Void] = [:]

    public init() {
        self.state = .paired
        self.cActivePath = "relay"
        self.cDispatcherPath = "relay"
        self.altSignal = "pending"
    }

    /// Handle any event (message receipt or internal). Returns emitted commands.
    @discardableResult
    public func handleEvent(_ ev: EventID) throws -> [CmdID] {
        switch (state, ev) {
        case (.paired, .appLaunch):
            state = .reconnect
            return []
        case (.reconnect, .relayConnected):
            state = .awaitMessage2
            return []
        case (.awaitMessage2, .recvSessionMessage2):
            state = .sessionActive
            return []
        case (.sessionActive, .sessionEstablished):
            state = .relayConnected
            return []
        case (.relayConnected, .recvCandidates) where guards[.altEnabled]?() == true:
            try actions[.dialCandidate]?()
            state = .pairDialing
            return [.dialCandidate]
        case (.relayConnected, .recvCandidates) where guards[.altDisabled]?() == true:
            state = .relayConnected
            return []
        case (.pairDialing, .dialOk):
            state = .pairChecking
            return [.sendPairCheck]
        case (.pairDialing, .dialFailed):
            state = .relayConnected
            return []
        case (.pairChecking, .recvPairCheckAck):
            try actions[.activateLan]?()
            cActivePath = "alt"
            cDispatcherPath = "alt"
            altSignal = "ready"
            state = .altActive
            return [.startAltStreamReader, .startAltDgReader, .signalAltReady, .setCryptoDatagram]
        case (.pairChecking, .verifyTimeout):
            cDispatcherPath = "relay"
            state = .relayConnected
            return []
        case (.altActive, .recvPathPing):
            state = .altActive
            return [.sendPathPong]
        case (.altActive, .altError):
            try actions[.fallbackToRelay]?()
            cActivePath = "relay"
            cDispatcherPath = "relay"
            altSignal = "pending"
            state = .relayFallback
            return [.stopAltStreamReader, .stopAltDgReader, .closeAltPath, .resetAltReady]
        case (.altActive, .altStreamError):
            try actions[.fallbackToRelay]?()
            cActivePath = "relay"
            cDispatcherPath = "relay"
            altSignal = "pending"
            state = .relayFallback
            return [.stopAltStreamReader, .stopAltDgReader, .closeAltPath, .resetAltReady]
        case (.relayFallback, .relayOk):
            state = .relayConnected
            return []
        case (.altActive, .recvCandidates) where guards[.altEnabled]?() == true:
            try actions[.dialCandidate]?()
            state = .pairDialing
            return [.stopAltStreamReader, .stopAltDgReader, .closeAltPath, .dialCandidate]
        case (.pairDialing, .appForceFallback):
            state = .relayConnected
            return []
        case (.pairChecking, .appForceFallback):
            cDispatcherPath = "relay"
            state = .relayConnected
            return [.stopAltStreamReader, .stopAltDgReader, .closeAltPath]
        case (.altActive, .appForceFallback):
            try actions[.fallbackToRelay]?()
            cActivePath = "relay"
            cDispatcherPath = "relay"
            altSignal = "pending"
            state = .relayConnected
            return [.stopAltStreamReader, .stopAltDgReader, .closeAltPath, .resetAltReady]
        case (.relayConnected, .disconnect):
            state = .paired
            return []
        case (.relayConnected, .appSend):
            state = .relayConnected
            return [.writeActiveStream]
        case (.pairDialing, .appSend):
            state = .pairDialing
            return [.writeActiveStream]
        case (.pairChecking, .appSend):
            state = .pairChecking
            return [.writeActiveStream]
        case (.altActive, .appSend):
            state = .altActive
            return [.writeActiveStream]
        case (.relayFallback, .appSend):
            state = .relayFallback
            return [.writeActiveStream]
        case (.relayConnected, .relayStreamData):
            state = .relayConnected
            return [.deliverRecv]
        case (.pairDialing, .relayStreamData):
            state = .pairDialing
            return [.deliverRecv]
        case (.pairChecking, .relayStreamData):
            state = .pairChecking
            return [.deliverRecv]
        case (.altActive, .relayStreamData):
            state = .altActive
            return [.deliverRecv]
        case (.relayFallback, .relayStreamData):
            state = .relayFallback
            return [.deliverRecv]
        case (.relayConnected, .relayStreamError):
            state = .relayConnected
            return [.deliverRecvError]
        case (.pairDialing, .relayStreamError):
            state = .pairDialing
            return [.deliverRecvError]
        case (.pairChecking, .relayStreamError):
            state = .pairChecking
            return [.deliverRecvError]
        case (.altActive, .relayStreamError):
            state = .altActive
            return [.deliverRecvError]
        case (.relayFallback, .relayStreamError):
            state = .relayFallback
            return [.deliverRecvError]
        case (.relayConnected, .appSendDatagram):
            state = .relayConnected
            return [.sendActiveDatagram]
        case (.pairDialing, .appSendDatagram):
            state = .pairDialing
            return [.sendActiveDatagram]
        case (.pairChecking, .appSendDatagram):
            state = .pairChecking
            return [.sendActiveDatagram]
        case (.altActive, .appSendDatagram):
            state = .altActive
            return [.sendActiveDatagram]
        case (.relayFallback, .appSendDatagram):
            state = .relayFallback
            return [.sendActiveDatagram]
        case (.relayConnected, .relayDatagram):
            state = .relayConnected
            return [.deliverRecvDatagram]
        case (.pairDialing, .relayDatagram):
            state = .pairDialing
            return [.deliverRecvDatagram]
        case (.pairChecking, .relayDatagram):
            state = .pairChecking
            return [.deliverRecvDatagram]
        case (.altActive, .relayDatagram):
            state = .altActive
            return [.deliverRecvDatagram]
        case (.relayFallback, .relayDatagram):
            state = .relayFallback
            return [.deliverRecvDatagram]
        case (.altActive, .altStreamData):
            state = .altActive
            return [.deliverRecv]
        case (.altActive, .altDatagram):
            state = .altActive
            return [.deliverRecvDatagram]
        default:
            return []
        }
    }

    /// Process a received message. Returns the new state, or nil if rejected.
    @discardableResult
    public func handleMessage(_ msg: MessageType) throws -> SessionClientState? {
        switch (state, msg) {
        case (.awaitMessage2, .sessionMessage2):
            state = .sessionActive
            return state
        case (.relayConnected, .candidates) where guards[.altEnabled]?() == true:
            try actions[.dialCandidate]?()
            state = .pairDialing
            return state
        case (.relayConnected, .candidates) where guards[.altDisabled]?() == true:
            state = .relayConnected
            return state
        case (.pairChecking, .pairCheckAck):
            try actions[.activateLan]?()
            cActivePath = "alt"
            cDispatcherPath = "alt"
            altSignal = "ready"
            state = .altActive
            return state
        case (.altActive, .pathPing):
            state = .altActive
            return state
        case (.altActive, .candidates) where guards[.altEnabled]?() == true:
            try actions[.dialCandidate]?()
            state = .pairDialing
            return state
        default:
            return nil
        }
    }

    /// Attempt an internal transition. Returns the new state, or nil if none available.
    @discardableResult
    public func step() throws -> SessionClientState? {
        switch state {
        case .paired:
            state = .reconnect
            return state
        case .reconnect:
            state = .awaitMessage2
            return state
        case .sessionActive:
            state = .relayConnected
            return state
        default:
            return nil
        }
    }
}

/// SessionRelayMachine is the generated state machine for the relay actor.
public final class SessionRelayMachine: @unchecked Sendable {
    public typealias MessageType = SessionProtocol.MessageType
    public typealias GuardID = SessionProtocol.GuardID
    public typealias ActionID = SessionProtocol.ActionID
    public typealias EventID = SessionProtocol.EventID
    public typealias CmdID = SessionProtocol.CmdID

    public private(set) var state: SessionRelayState
    public var relayBridge: String // relay bridge state

    public var guards: [GuardID: () -> Bool] = [:]
    public var actions: [ActionID: () throws -> Void] = [:]

    public init() {
        self.state = .idle
        self.relayBridge = "idle"
    }

    /// Handle any event (message receipt or internal). Returns emitted commands.
    @discardableResult
    public func handleEvent(_ ev: EventID) throws -> [CmdID] {
        switch (state, ev) {
        case (.idle, .backendRegister):
            state = .backendRegistered
            return []
        case (.backendRegistered, .clientConnect):
            try actions[.bridgeStreams]?()
            relayBridge = "active"
            state = .bridged
            return []
        case (.bridged, .clientDisconnect):
            try actions[.unbridge]?()
            relayBridge = "idle"
            state = .backendRegistered
            return []
        case (.backendRegistered, .backendDisconnect):
            state = .idle
            return []
        default:
            return []
        }
    }

    /// Process a received message. Returns the new state, or nil if rejected.
    @discardableResult
    public func handleMessage(_ msg: MessageType) throws -> SessionRelayState? {
        switch (state, msg) {
        default:
            return nil
        }
    }

    /// Attempt an internal transition. Returns the new state, or nil if none available.
    @discardableResult
    public func step() throws -> SessionRelayState? {
        switch state {
        case .idle:
            state = .backendRegistered
            return state
        case .bridged:
            try actions[.unbridge]?()
            relayBridge = "idle"
            state = .backendRegistered
            return state
        default:
            return nil
        }
    }
}

