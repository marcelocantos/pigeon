// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Auto-generated from protocol definition. Do not edit.
// Source of truth: protocol/*.yaml

package com.marcelocantos.pigeon.crypto

enum class PairingCeremonyResponderState(val value: String) {
    Idle("Idle"),
    RegisteringRelay("RegisteringRelay"),
    WaitingForMessage1("WaitingForMessage1"),
    AwaitingConfirm("AwaitingConfirm"),
    AwaitingUserVerdict("AwaitingUserVerdict"),
    AwaitingPeerVerdict("AwaitingPeerVerdict"),
    Rejected("Rejected"),
    Paired("Paired"),
    Aborted("Aborted");
}

enum class PairingCeremonyInitiatorState(val value: String) {
    Idle("Idle"),
    ConnectingRelay("ConnectingRelay"),
    Aborted("Aborted"),
    AwaitingMessage2("AwaitingMessage2"),
    AwaitingUserVerdict("AwaitingUserVerdict"),
    AwaitingPeerVerdict("AwaitingPeerVerdict"),
    Rejected("Rejected"),
    Paired("Paired");
}

/** The protocol transition table and shared type enums. */
object PairingCeremonyProtocol {

    enum class MessageType(val value: String) {
        Message1("message1"),
        Message2("message2"),
        Confirm("confirm"),
        AcceptToInitiator("accept_to_initiator"),
        RejectToInitiator("reject_to_initiator"),
        AcceptToResponder("accept_to_responder"),
        RejectToResponder("reject_to_responder");
    }

    enum class ActionID(val value: String) {
        RegisterRelay("register_relay"),
        MintToken("mint_token"),
        WriteMessage2("write_message2"),
        VerifyConfirm("verify_confirm"),
        StoreRecord("store_record"),
        DecodeToken("decode_token"),
        WriteMessage1("write_message1"),
        ReadMessage2("read_message2");
    }

    enum class EventID(val value: String) {
        Abort("abort"),
        PairBegin("pair_begin"),
        RecvAcceptToInitiator("recv_accept_to_initiator"),
        RecvAcceptToResponder("recv_accept_to_responder"),
        RecvConfirm("recv_confirm"),
        RecvMessage1("recv_message1"),
        RecvMessage2("recv_message2"),
        RecvRejectToInitiator("recv_reject_to_initiator"),
        RecvRejectToResponder("recv_reject_to_responder"),
        RelayConnected("relay_connected"),
        RelayRegistered("relay_registered"),
        TokenAccepted("token_accepted"),
        UserAccept("user_accept"),
        UserReject("user_reject");
    }

    /** responder transition table. */
    object ResponderTable {
        val initial = PairingCeremonyResponderState.Idle

        data class Transition(
            val from: String,
            val to: String,
            val on: String,
            val onKind: String,
            val guard: String? = null,
            val action: String? = null,
            val sends: List<Pair<String, String>> = emptyList(),
        )

        val transitions = listOf(
            Transition("Idle", "RegisteringRelay", "pair_begin", "internal", null, "register_relay", emptyList()),
            Transition("RegisteringRelay", "WaitingForMessage1", "relay_registered", "internal", null, "mint_token", emptyList()),
            Transition("WaitingForMessage1", "AwaitingConfirm", "message1", "recv", null, "write_message2", listOf("initiator" to "message2")),
            Transition("AwaitingConfirm", "AwaitingUserVerdict", "confirm", "recv", null, "verify_confirm", emptyList()),
            Transition("AwaitingUserVerdict", "AwaitingPeerVerdict", "user_accept", "internal", null, null, listOf("initiator" to "accept_to_initiator")),
            Transition("AwaitingUserVerdict", "Rejected", "user_reject", "internal", null, null, listOf("initiator" to "reject_to_initiator")),
            Transition("AwaitingPeerVerdict", "Paired", "accept_to_responder", "recv", null, "store_record", emptyList()),
            Transition("AwaitingPeerVerdict", "Rejected", "reject_to_responder", "recv", null, null, emptyList()),
            Transition("RegisteringRelay", "Aborted", "abort", "internal", null, null, emptyList()),
            Transition("WaitingForMessage1", "Aborted", "abort", "internal", null, null, emptyList()),
            Transition("AwaitingConfirm", "Aborted", "abort", "internal", null, null, emptyList()),
            Transition("AwaitingUserVerdict", "Aborted", "abort", "internal", null, null, emptyList()),
            Transition("AwaitingPeerVerdict", "Aborted", "abort", "internal", null, null, emptyList()),
        )
    }

    /** initiator transition table. */
    object InitiatorTable {
        val initial = PairingCeremonyInitiatorState.Idle

        data class Transition(
            val from: String,
            val to: String,
            val on: String,
            val onKind: String,
            val guard: String? = null,
            val action: String? = null,
            val sends: List<Pair<String, String>> = emptyList(),
        )

        val transitions = listOf(
            Transition("Idle", "ConnectingRelay", "token_accepted", "internal", null, "decode_token", emptyList()),
            Transition("Idle", "Aborted", "abort", "internal", null, null, emptyList()),
            Transition("ConnectingRelay", "AwaitingMessage2", "relay_connected", "internal", null, "write_message1", listOf("responder" to "message1")),
            Transition("AwaitingMessage2", "AwaitingUserVerdict", "message2", "recv", null, "read_message2", listOf("responder" to "confirm")),
            Transition("AwaitingUserVerdict", "AwaitingPeerVerdict", "user_accept", "internal", null, null, listOf("responder" to "accept_to_responder")),
            Transition("AwaitingUserVerdict", "Rejected", "user_reject", "internal", null, null, listOf("responder" to "reject_to_responder")),
            Transition("AwaitingPeerVerdict", "Paired", "accept_to_initiator", "recv", null, "store_record", emptyList()),
            Transition("AwaitingPeerVerdict", "Rejected", "reject_to_initiator", "recv", null, null, emptyList()),
            Transition("ConnectingRelay", "Aborted", "abort", "internal", null, null, emptyList()),
            Transition("AwaitingMessage2", "Aborted", "abort", "internal", null, null, emptyList()),
            Transition("AwaitingUserVerdict", "Aborted", "abort", "internal", null, null, emptyList()),
            Transition("AwaitingPeerVerdict", "Aborted", "abort", "internal", null, null, emptyList()),
        )
    }

}

/** PairingCeremonyResponderMachine is the generated state machine for the responder actor. */
class PairingCeremonyResponderMachine {
    var state: PairingCeremonyResponderState = PairingCeremonyResponderState.Idle
        private set
    var responderTokenPsk: String = "none" // one-time psk the responder minted into the token
    var responderPskConsumed: String = "false" // has a confirm record verified (consuming the psk)?
    var responderPeerStatic: String = "none" // initiator static key the responder authenticated from message 1
    var responderPeerEph: String = "none" // initiator ephemeral key from message 1
    var responderSecret: String = "none" // pairing secret the responder sent in message 2
    var responderCode: String = "" // confirmation code from the responder's final handshake hash
    var responderVerdict: String = "none" // the responder user's verdict
    var responderPeerVerdict: String = "none" // the initiator's verdict as the responder received it
    val actions = mutableMapOf<PairingCeremonyProtocol.ActionID, () -> Unit>()

    /** Handle an event and return the list of commands to execute. */
    fun handleEvent(ev: PairingCeremonyProtocol.EventID): List<String> {
        val cmds: List<String> = when {
            state == PairingCeremonyResponderState.Idle && ev == PairingCeremonyProtocol.EventID.PairBegin ->
                run {
                    actions[PairingCeremonyProtocol.ActionID.RegisterRelay]?.invoke()
                    state = PairingCeremonyResponderState.RegisteringRelay
                    emptyList()
                }
            state == PairingCeremonyResponderState.RegisteringRelay && ev == PairingCeremonyProtocol.EventID.RelayRegistered ->
                run {
                    actions[PairingCeremonyProtocol.ActionID.MintToken]?.invoke()
                    responderTokenPsk = "psk"
                    state = PairingCeremonyResponderState.WaitingForMessage1
                    emptyList()
                }
            state == PairingCeremonyResponderState.WaitingForMessage1 && ev == PairingCeremonyProtocol.EventID.RecvMessage1 ->
                run {
                    actions[PairingCeremonyProtocol.ActionID.WriteMessage2]?.invoke()
                    // responder_peer_static: recv_msg.static (set by action)
                    // responder_peer_eph: recv_msg.eph (set by action)
                    responderSecret = "pairing_secret"
                    state = PairingCeremonyResponderState.AwaitingConfirm
                    emptyList()
                }
            state == PairingCeremonyResponderState.AwaitingConfirm && ev == PairingCeremonyProtocol.EventID.RecvConfirm ->
                run {
                    actions[PairingCeremonyProtocol.ActionID.VerifyConfirm]?.invoke()
                    responderPskConsumed = "true"
                    // responder_code: DeriveCode(HandshakeHash(responder_peer_static, responder_peer_eph, responder_static_pub, "responder_eph", responder_token_psk)) (set by action)
                    state = PairingCeremonyResponderState.AwaitingUserVerdict
                    emptyList()
                }
            state == PairingCeremonyResponderState.AwaitingUserVerdict && ev == PairingCeremonyProtocol.EventID.UserAccept ->
                run {
                    responderVerdict = "accept"
                    state = PairingCeremonyResponderState.AwaitingPeerVerdict
                    emptyList()
                }
            state == PairingCeremonyResponderState.AwaitingUserVerdict && ev == PairingCeremonyProtocol.EventID.UserReject ->
                run {
                    responderVerdict = "reject"
                    state = PairingCeremonyResponderState.Rejected
                    emptyList()
                }
            state == PairingCeremonyResponderState.AwaitingPeerVerdict && ev == PairingCeremonyProtocol.EventID.RecvAcceptToResponder ->
                run {
                    actions[PairingCeremonyProtocol.ActionID.StoreRecord]?.invoke()
                    responderPeerVerdict = "accept"
                    state = PairingCeremonyResponderState.Paired
                    emptyList()
                }
            state == PairingCeremonyResponderState.AwaitingPeerVerdict && ev == PairingCeremonyProtocol.EventID.RecvRejectToResponder ->
                run {
                    responderPeerVerdict = "reject"
                    state = PairingCeremonyResponderState.Rejected
                    emptyList()
                }
            state == PairingCeremonyResponderState.RegisteringRelay && ev == PairingCeremonyProtocol.EventID.Abort ->
                run {
                    state = PairingCeremonyResponderState.Aborted
                    emptyList()
                }
            state == PairingCeremonyResponderState.WaitingForMessage1 && ev == PairingCeremonyProtocol.EventID.Abort ->
                run {
                    state = PairingCeremonyResponderState.Aborted
                    emptyList()
                }
            state == PairingCeremonyResponderState.AwaitingConfirm && ev == PairingCeremonyProtocol.EventID.Abort ->
                run {
                    state = PairingCeremonyResponderState.Aborted
                    emptyList()
                }
            state == PairingCeremonyResponderState.AwaitingUserVerdict && ev == PairingCeremonyProtocol.EventID.Abort ->
                run {
                    state = PairingCeremonyResponderState.Aborted
                    emptyList()
                }
            state == PairingCeremonyResponderState.AwaitingPeerVerdict && ev == PairingCeremonyProtocol.EventID.Abort ->
                run {
                    state = PairingCeremonyResponderState.Aborted
                    emptyList()
                }
            else -> emptyList()
        }
        return cmds
    }
}

/** PairingCeremonyInitiatorMachine is the generated state machine for the initiator actor. */
class PairingCeremonyInitiatorMachine {
    var state: PairingCeremonyInitiatorState = PairingCeremonyInitiatorState.Idle
        private set
    var initiatorTokenStatic: String = "none" // responder static key from the token
    var initiatorTokenPsk: String = "none" // psk from the token
    var initiatorPeerEph: String = "none" // responder ephemeral key from message 2
    var initiatorSecret: String = "none" // pairing secret decrypted from message 2
    var initiatorCode: String = "" // confirmation code from the initiator's final handshake hash
    var initiatorVerdict: String = "none" // the initiator user's verdict
    var initiatorPeerVerdict: String = "none" // the responder's verdict as the initiator received it
    val actions = mutableMapOf<PairingCeremonyProtocol.ActionID, () -> Unit>()

    /** Handle an event and return the list of commands to execute. */
    fun handleEvent(ev: PairingCeremonyProtocol.EventID): List<String> {
        val cmds: List<String> = when {
            state == PairingCeremonyInitiatorState.Idle && ev == PairingCeremonyProtocol.EventID.TokenAccepted ->
                run {
                    actions[PairingCeremonyProtocol.ActionID.DecodeToken]?.invoke()
                    initiatorTokenStatic = "responder_static"
                    initiatorTokenPsk = "psk"
                    state = PairingCeremonyInitiatorState.ConnectingRelay
                    emptyList()
                }
            state == PairingCeremonyInitiatorState.Idle && ev == PairingCeremonyProtocol.EventID.Abort ->
                run {
                    state = PairingCeremonyInitiatorState.Aborted
                    emptyList()
                }
            state == PairingCeremonyInitiatorState.ConnectingRelay && ev == PairingCeremonyProtocol.EventID.RelayConnected ->
                run {
                    actions[PairingCeremonyProtocol.ActionID.WriteMessage1]?.invoke()
                    state = PairingCeremonyInitiatorState.AwaitingMessage2
                    emptyList()
                }
            state == PairingCeremonyInitiatorState.AwaitingMessage2 && ev == PairingCeremonyProtocol.EventID.RecvMessage2 ->
                run {
                    actions[PairingCeremonyProtocol.ActionID.ReadMessage2]?.invoke()
                    // initiator_peer_eph: recv_msg.eph (set by action)
                    // initiator_secret: recv_msg.secret (set by action)
                    // initiator_code: DeriveCode(HandshakeHash(initiator_static_pub, "initiator_eph", initiator_token_static, recv_msg.eph, initiator_token_psk)) (set by action)
                    state = PairingCeremonyInitiatorState.AwaitingUserVerdict
                    emptyList()
                }
            state == PairingCeremonyInitiatorState.AwaitingUserVerdict && ev == PairingCeremonyProtocol.EventID.UserAccept ->
                run {
                    initiatorVerdict = "accept"
                    state = PairingCeremonyInitiatorState.AwaitingPeerVerdict
                    emptyList()
                }
            state == PairingCeremonyInitiatorState.AwaitingUserVerdict && ev == PairingCeremonyProtocol.EventID.UserReject ->
                run {
                    initiatorVerdict = "reject"
                    state = PairingCeremonyInitiatorState.Rejected
                    emptyList()
                }
            state == PairingCeremonyInitiatorState.AwaitingPeerVerdict && ev == PairingCeremonyProtocol.EventID.RecvAcceptToInitiator ->
                run {
                    actions[PairingCeremonyProtocol.ActionID.StoreRecord]?.invoke()
                    initiatorPeerVerdict = "accept"
                    state = PairingCeremonyInitiatorState.Paired
                    emptyList()
                }
            state == PairingCeremonyInitiatorState.AwaitingPeerVerdict && ev == PairingCeremonyProtocol.EventID.RecvRejectToInitiator ->
                run {
                    initiatorPeerVerdict = "reject"
                    state = PairingCeremonyInitiatorState.Rejected
                    emptyList()
                }
            state == PairingCeremonyInitiatorState.ConnectingRelay && ev == PairingCeremonyProtocol.EventID.Abort ->
                run {
                    state = PairingCeremonyInitiatorState.Aborted
                    emptyList()
                }
            state == PairingCeremonyInitiatorState.AwaitingMessage2 && ev == PairingCeremonyProtocol.EventID.Abort ->
                run {
                    state = PairingCeremonyInitiatorState.Aborted
                    emptyList()
                }
            state == PairingCeremonyInitiatorState.AwaitingUserVerdict && ev == PairingCeremonyProtocol.EventID.Abort ->
                run {
                    state = PairingCeremonyInitiatorState.Aborted
                    emptyList()
                }
            state == PairingCeremonyInitiatorState.AwaitingPeerVerdict && ev == PairingCeremonyProtocol.EventID.Abort ->
                run {
                    state = PairingCeremonyInitiatorState.Aborted
                    emptyList()
                }
            else -> emptyList()
        }
        return cmds
    }
}

