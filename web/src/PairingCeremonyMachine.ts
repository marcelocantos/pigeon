// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Auto-generated from protocol definition. Do not edit.
// Source of truth: protocol/*.yaml

export enum PairingCeremonyResponderState {
    Idle = "Idle",
    RegisteringRelay = "RegisteringRelay",
    WaitingForMessage1 = "WaitingForMessage1",
    AwaitingConfirm = "AwaitingConfirm",
    AwaitingUserVerdict = "AwaitingUserVerdict",
    AwaitingPeerVerdict = "AwaitingPeerVerdict",
    Rejected = "Rejected",
    Paired = "Paired",
    Aborted = "Aborted",
}

export enum PairingCeremonyInitiatorState {
    Idle = "Idle",
    ConnectingRelay = "ConnectingRelay",
    Aborted = "Aborted",
    AwaitingMessage2 = "AwaitingMessage2",
    AwaitingUserVerdict = "AwaitingUserVerdict",
    AwaitingPeerVerdict = "AwaitingPeerVerdict",
    Rejected = "Rejected",
    Paired = "Paired",
}

/** The protocol transition table and shared type enums. */
export namespace PairingCeremonyProtocol {

    export enum MessageType {
        Message1 = "message1",
        Message2 = "message2",
        Confirm = "confirm",
        AcceptToInitiator = "accept_to_initiator",
        RejectToInitiator = "reject_to_initiator",
        AcceptToResponder = "accept_to_responder",
        RejectToResponder = "reject_to_responder",
    }

    export enum ActionID {
        RegisterRelay = "register_relay",
        MintToken = "mint_token",
        WriteMessage2 = "write_message2",
        VerifyConfirm = "verify_confirm",
        StoreRecord = "store_record",
        DecodeToken = "decode_token",
        WriteMessage1 = "write_message1",
        ReadMessage2 = "read_message2",
    }

    export enum EventID {
        PairBegin = "pair_begin",
        RelayRegistered = "relay_registered",
        UserAccept = "user_accept",
        UserReject = "user_reject",
        Abort = "abort",
        TokenAccepted = "token_accepted",
        RelayConnected = "relay_connected",
        RecvMessage1 = "recv_message1",
        RecvConfirm = "recv_confirm",
        RecvAcceptToResponder = "recv_accept_to_responder",
        RecvRejectToResponder = "recv_reject_to_responder",
        RecvMessage2 = "recv_message2",
        RecvAcceptToInitiator = "recv_accept_to_initiator",
        RecvRejectToInitiator = "recv_reject_to_initiator",
    }

    export interface Transition {
        readonly from: string;
        readonly to: string;
        readonly on: string;
        readonly onKind: "recv" | "internal";
        readonly guard?: string;
        readonly action?: string;
        readonly sends?: ReadonlyArray<{ readonly to: string; readonly msg: string }>;
    }

    export interface ActorTable {
        readonly initial: string;
        readonly transitions: ReadonlyArray<Transition>;
    }

    /** responder transition table. */
    export const responderTable: ActorTable = {
        initial: PairingCeremonyResponderState.Idle,
        transitions: [
            { from: "Idle", to: "RegisteringRelay", on: "pair_begin", onKind: "internal", action: "register_relay" },
            { from: "RegisteringRelay", to: "WaitingForMessage1", on: "relay_registered", onKind: "internal", action: "mint_token" },
            { from: "WaitingForMessage1", to: "AwaitingConfirm", on: "message1", onKind: "recv", action: "write_message2", sends: [{ to: "initiator", msg: "message2" }] },
            { from: "AwaitingConfirm", to: "AwaitingUserVerdict", on: "confirm", onKind: "recv", action: "verify_confirm" },
            { from: "AwaitingUserVerdict", to: "AwaitingPeerVerdict", on: "user_accept", onKind: "internal", sends: [{ to: "initiator", msg: "accept_to_initiator" }] },
            { from: "AwaitingUserVerdict", to: "Rejected", on: "user_reject", onKind: "internal", sends: [{ to: "initiator", msg: "reject_to_initiator" }] },
            { from: "AwaitingPeerVerdict", to: "Paired", on: "accept_to_responder", onKind: "recv", action: "store_record" },
            { from: "AwaitingPeerVerdict", to: "Rejected", on: "reject_to_responder", onKind: "recv" },
            { from: "RegisteringRelay", to: "Aborted", on: "abort", onKind: "internal" },
            { from: "WaitingForMessage1", to: "Aborted", on: "abort", onKind: "internal" },
            { from: "AwaitingConfirm", to: "Aborted", on: "abort", onKind: "internal" },
            { from: "AwaitingUserVerdict", to: "Aborted", on: "abort", onKind: "internal" },
            { from: "AwaitingPeerVerdict", to: "Aborted", on: "abort", onKind: "internal" },
        ],
    };

    /** initiator transition table. */
    export const initiatorTable: ActorTable = {
        initial: PairingCeremonyInitiatorState.Idle,
        transitions: [
            { from: "Idle", to: "ConnectingRelay", on: "token_accepted", onKind: "internal", action: "decode_token" },
            { from: "Idle", to: "Aborted", on: "abort", onKind: "internal" },
            { from: "ConnectingRelay", to: "AwaitingMessage2", on: "relay_connected", onKind: "internal", action: "write_message1", sends: [{ to: "responder", msg: "message1" }] },
            { from: "AwaitingMessage2", to: "AwaitingUserVerdict", on: "message2", onKind: "recv", action: "read_message2", sends: [{ to: "responder", msg: "confirm" }] },
            { from: "AwaitingUserVerdict", to: "AwaitingPeerVerdict", on: "user_accept", onKind: "internal", sends: [{ to: "responder", msg: "accept_to_responder" }] },
            { from: "AwaitingUserVerdict", to: "Rejected", on: "user_reject", onKind: "internal", sends: [{ to: "responder", msg: "reject_to_responder" }] },
            { from: "AwaitingPeerVerdict", to: "Paired", on: "accept_to_initiator", onKind: "recv", action: "store_record" },
            { from: "AwaitingPeerVerdict", to: "Rejected", on: "reject_to_initiator", onKind: "recv" },
            { from: "ConnectingRelay", to: "Aborted", on: "abort", onKind: "internal" },
            { from: "AwaitingMessage2", to: "Aborted", on: "abort", onKind: "internal" },
            { from: "AwaitingUserVerdict", to: "Aborted", on: "abort", onKind: "internal" },
            { from: "AwaitingPeerVerdict", to: "Aborted", on: "abort", onKind: "internal" },
        ],
    };

}

/** PairingCeremonyResponderMachine is the generated state machine for the responder actor. */
export class PairingCeremonyResponderMachine {
    readonly protocol = PairingCeremonyProtocol;
    state: PairingCeremonyResponderState;
    responderTokenPsk: string = "none"; // one-time psk the responder minted into the token
    responderPskConsumed: string = "false"; // has a confirm record verified (consuming the psk)?
    responderPeerStatic: string = "none"; // initiator static key the responder authenticated from message 1
    responderPeerEph: string = "none"; // initiator ephemeral key from message 1
    responderSecret: string = "none"; // pairing secret the responder sent in message 2
    responderCode: string = ""; // confirmation code from the responder's final handshake hash
    responderVerdict: string = "none"; // the responder user's verdict
    responderPeerVerdict: string = "none"; // the initiator's verdict as the responder received it
    actions: Map<PairingCeremonyProtocol.ActionID, () => void> = new Map();

    constructor() {
        this.state = PairingCeremonyResponderState.Idle;
    }

    handleEvent(ev: PairingCeremonyProtocol.EventID): string[] {
        switch (true) {
            case this.state === PairingCeremonyResponderState.Idle && ev === PairingCeremonyProtocol.EventID.PairBegin: {
                this.actions.get(PairingCeremonyProtocol.ActionID.RegisterRelay)?.();
                this.state = PairingCeremonyResponderState.RegisteringRelay;
                return [];
            }
            case this.state === PairingCeremonyResponderState.RegisteringRelay && ev === PairingCeremonyProtocol.EventID.RelayRegistered: {
                this.actions.get(PairingCeremonyProtocol.ActionID.MintToken)?.();
                this.responderTokenPsk = "psk";
                this.state = PairingCeremonyResponderState.WaitingForMessage1;
                return [];
            }
            case this.state === PairingCeremonyResponderState.WaitingForMessage1 && ev === PairingCeremonyProtocol.EventID.RecvMessage1: {
                this.actions.get(PairingCeremonyProtocol.ActionID.WriteMessage2)?.();
                // responder_peer_static: recv_msg.static (set by action)
                // responder_peer_eph: recv_msg.eph (set by action)
                this.responderSecret = "pairing_secret";
                this.state = PairingCeremonyResponderState.AwaitingConfirm;
                return [];
            }
            case this.state === PairingCeremonyResponderState.AwaitingConfirm && ev === PairingCeremonyProtocol.EventID.RecvConfirm: {
                this.actions.get(PairingCeremonyProtocol.ActionID.VerifyConfirm)?.();
                this.responderPskConsumed = "true";
                // responder_code: DeriveCode(HandshakeHash(responder_peer_static, responder_peer_eph, responder_static_pub, "responder_eph", responder_token_psk)) (set by action)
                this.state = PairingCeremonyResponderState.AwaitingUserVerdict;
                return [];
            }
            case this.state === PairingCeremonyResponderState.AwaitingUserVerdict && ev === PairingCeremonyProtocol.EventID.UserAccept: {
                this.responderVerdict = "accept";
                this.state = PairingCeremonyResponderState.AwaitingPeerVerdict;
                return [];
            }
            case this.state === PairingCeremonyResponderState.AwaitingUserVerdict && ev === PairingCeremonyProtocol.EventID.UserReject: {
                this.responderVerdict = "reject";
                this.state = PairingCeremonyResponderState.Rejected;
                return [];
            }
            case this.state === PairingCeremonyResponderState.AwaitingPeerVerdict && ev === PairingCeremonyProtocol.EventID.RecvAcceptToResponder: {
                this.actions.get(PairingCeremonyProtocol.ActionID.StoreRecord)?.();
                this.responderPeerVerdict = "accept";
                this.state = PairingCeremonyResponderState.Paired;
                return [];
            }
            case this.state === PairingCeremonyResponderState.AwaitingPeerVerdict && ev === PairingCeremonyProtocol.EventID.RecvRejectToResponder: {
                this.responderPeerVerdict = "reject";
                this.state = PairingCeremonyResponderState.Rejected;
                return [];
            }
            case this.state === PairingCeremonyResponderState.RegisteringRelay && ev === PairingCeremonyProtocol.EventID.Abort: {
                this.state = PairingCeremonyResponderState.Aborted;
                return [];
            }
            case this.state === PairingCeremonyResponderState.WaitingForMessage1 && ev === PairingCeremonyProtocol.EventID.Abort: {
                this.state = PairingCeremonyResponderState.Aborted;
                return [];
            }
            case this.state === PairingCeremonyResponderState.AwaitingConfirm && ev === PairingCeremonyProtocol.EventID.Abort: {
                this.state = PairingCeremonyResponderState.Aborted;
                return [];
            }
            case this.state === PairingCeremonyResponderState.AwaitingUserVerdict && ev === PairingCeremonyProtocol.EventID.Abort: {
                this.state = PairingCeremonyResponderState.Aborted;
                return [];
            }
            case this.state === PairingCeremonyResponderState.AwaitingPeerVerdict && ev === PairingCeremonyProtocol.EventID.Abort: {
                this.state = PairingCeremonyResponderState.Aborted;
                return [];
            }
        }
        return [];
    }
}

/** PairingCeremonyInitiatorMachine is the generated state machine for the initiator actor. */
export class PairingCeremonyInitiatorMachine {
    readonly protocol = PairingCeremonyProtocol;
    state: PairingCeremonyInitiatorState;
    initiatorTokenStatic: string = "none"; // responder static key from the token
    initiatorTokenPsk: string = "none"; // psk from the token
    initiatorPeerEph: string = "none"; // responder ephemeral key from message 2
    initiatorSecret: string = "none"; // pairing secret decrypted from message 2
    initiatorCode: string = ""; // confirmation code from the initiator's final handshake hash
    initiatorVerdict: string = "none"; // the initiator user's verdict
    initiatorPeerVerdict: string = "none"; // the responder's verdict as the initiator received it
    actions: Map<PairingCeremonyProtocol.ActionID, () => void> = new Map();

    constructor() {
        this.state = PairingCeremonyInitiatorState.Idle;
    }

    handleEvent(ev: PairingCeremonyProtocol.EventID): string[] {
        switch (true) {
            case this.state === PairingCeremonyInitiatorState.Idle && ev === PairingCeremonyProtocol.EventID.TokenAccepted: {
                this.actions.get(PairingCeremonyProtocol.ActionID.DecodeToken)?.();
                this.initiatorTokenStatic = "responder_static";
                this.initiatorTokenPsk = "psk";
                this.state = PairingCeremonyInitiatorState.ConnectingRelay;
                return [];
            }
            case this.state === PairingCeremonyInitiatorState.Idle && ev === PairingCeremonyProtocol.EventID.Abort: {
                this.state = PairingCeremonyInitiatorState.Aborted;
                return [];
            }
            case this.state === PairingCeremonyInitiatorState.ConnectingRelay && ev === PairingCeremonyProtocol.EventID.RelayConnected: {
                this.actions.get(PairingCeremonyProtocol.ActionID.WriteMessage1)?.();
                this.state = PairingCeremonyInitiatorState.AwaitingMessage2;
                return [];
            }
            case this.state === PairingCeremonyInitiatorState.AwaitingMessage2 && ev === PairingCeremonyProtocol.EventID.RecvMessage2: {
                this.actions.get(PairingCeremonyProtocol.ActionID.ReadMessage2)?.();
                // initiator_peer_eph: recv_msg.eph (set by action)
                // initiator_secret: recv_msg.secret (set by action)
                // initiator_code: DeriveCode(HandshakeHash(initiator_static_pub, "initiator_eph", initiator_token_static, recv_msg.eph, initiator_token_psk)) (set by action)
                this.state = PairingCeremonyInitiatorState.AwaitingUserVerdict;
                return [];
            }
            case this.state === PairingCeremonyInitiatorState.AwaitingUserVerdict && ev === PairingCeremonyProtocol.EventID.UserAccept: {
                this.initiatorVerdict = "accept";
                this.state = PairingCeremonyInitiatorState.AwaitingPeerVerdict;
                return [];
            }
            case this.state === PairingCeremonyInitiatorState.AwaitingUserVerdict && ev === PairingCeremonyProtocol.EventID.UserReject: {
                this.initiatorVerdict = "reject";
                this.state = PairingCeremonyInitiatorState.Rejected;
                return [];
            }
            case this.state === PairingCeremonyInitiatorState.AwaitingPeerVerdict && ev === PairingCeremonyProtocol.EventID.RecvAcceptToInitiator: {
                this.actions.get(PairingCeremonyProtocol.ActionID.StoreRecord)?.();
                this.initiatorPeerVerdict = "accept";
                this.state = PairingCeremonyInitiatorState.Paired;
                return [];
            }
            case this.state === PairingCeremonyInitiatorState.AwaitingPeerVerdict && ev === PairingCeremonyProtocol.EventID.RecvRejectToInitiator: {
                this.initiatorPeerVerdict = "reject";
                this.state = PairingCeremonyInitiatorState.Rejected;
                return [];
            }
            case this.state === PairingCeremonyInitiatorState.ConnectingRelay && ev === PairingCeremonyProtocol.EventID.Abort: {
                this.state = PairingCeremonyInitiatorState.Aborted;
                return [];
            }
            case this.state === PairingCeremonyInitiatorState.AwaitingMessage2 && ev === PairingCeremonyProtocol.EventID.Abort: {
                this.state = PairingCeremonyInitiatorState.Aborted;
                return [];
            }
            case this.state === PairingCeremonyInitiatorState.AwaitingUserVerdict && ev === PairingCeremonyProtocol.EventID.Abort: {
                this.state = PairingCeremonyInitiatorState.Aborted;
                return [];
            }
            case this.state === PairingCeremonyInitiatorState.AwaitingPeerVerdict && ev === PairingCeremonyProtocol.EventID.Abort: {
                this.state = PairingCeremonyInitiatorState.Aborted;
                return [];
            }
        }
        return [];
    }
}
