// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Code generated from protocol/*.yaml. DO NOT EDIT.

package pairing

import (
	"github.com/marcelocantos/pigeon/protocol"
)

type (
	State      = protocol.State
	MsgType    = protocol.MsgType
	GuardID    = protocol.GuardID
	ActionID   = protocol.ActionID
	EventID    = protocol.EventID
	CmdID      = protocol.CmdID
	Protocol   = protocol.Protocol
	Actor      = protocol.Actor
	Transition = protocol.Transition
	Send       = protocol.Send
	Message    = protocol.Message
	VarDef     = protocol.VarDef
	VarUpdate  = protocol.VarUpdate
	GuardDef   = protocol.GuardDef
	Operator   = protocol.Operator
	AdvAction  = protocol.AdvAction
	Property   = protocol.Property
)

var (
	Recv      = protocol.Recv
	Internal  = protocol.Internal
	Invariant = protocol.Invariant
	Liveness  = protocol.Liveness
)

// PairingCeremonyProtocol responder states.
const (
	PairingCeremonyProtocolResponderIdle                State = "Idle"
	PairingCeremonyProtocolResponderRegisteringRelay    State = "RegisteringRelay"
	PairingCeremonyProtocolResponderWaitingForMessage1  State = "WaitingForMessage1"
	PairingCeremonyProtocolResponderAwaitingConfirm     State = "AwaitingConfirm"
	PairingCeremonyProtocolResponderAwaitingUserVerdict State = "AwaitingUserVerdict"
	PairingCeremonyProtocolResponderAwaitingPeerVerdict State = "AwaitingPeerVerdict"
	PairingCeremonyProtocolResponderRejected            State = "Rejected"
	PairingCeremonyProtocolResponderPaired              State = "Paired"
	PairingCeremonyProtocolResponderAborted             State = "Aborted"
)

// PairingCeremonyProtocol initiator states.
const (
	PairingCeremonyProtocolInitiatorIdle                State = "Idle"
	PairingCeremonyProtocolInitiatorConnectingRelay     State = "ConnectingRelay"
	PairingCeremonyProtocolInitiatorAborted             State = "Aborted"
	PairingCeremonyProtocolInitiatorAwaitingMessage2    State = "AwaitingMessage2"
	PairingCeremonyProtocolInitiatorAwaitingUserVerdict State = "AwaitingUserVerdict"
	PairingCeremonyProtocolInitiatorAwaitingPeerVerdict State = "AwaitingPeerVerdict"
	PairingCeremonyProtocolInitiatorRejected            State = "Rejected"
	PairingCeremonyProtocolInitiatorPaired              State = "Paired"
)

// PairingCeremonyProtocol message types.
const (
	PairingCeremonyProtocolMsgMessage1          MsgType = "message1"
	PairingCeremonyProtocolMsgMessage2          MsgType = "message2"
	PairingCeremonyProtocolMsgConfirm           MsgType = "confirm"
	PairingCeremonyProtocolMsgAcceptToInitiator MsgType = "accept_to_initiator"
	PairingCeremonyProtocolMsgRejectToInitiator MsgType = "reject_to_initiator"
	PairingCeremonyProtocolMsgAcceptToResponder MsgType = "accept_to_responder"
	PairingCeremonyProtocolMsgRejectToResponder MsgType = "reject_to_responder"
)

// PairingCeremonyProtocol guards.
const ()

// PairingCeremonyProtocol actions.
const (
	PairingCeremonyProtocolActionDecodeToken   ActionID = "decode_token"
	PairingCeremonyProtocolActionMintToken     ActionID = "mint_token"
	PairingCeremonyProtocolActionReadMessage2  ActionID = "read_message2"
	PairingCeremonyProtocolActionRegisterRelay ActionID = "register_relay"
	PairingCeremonyProtocolActionStoreRecord   ActionID = "store_record"
	PairingCeremonyProtocolActionVerifyConfirm ActionID = "verify_confirm"
	PairingCeremonyProtocolActionWriteMessage1 ActionID = "write_message1"
	PairingCeremonyProtocolActionWriteMessage2 ActionID = "write_message2"
)

// PairingCeremonyProtocol events.
const (
	PairingCeremonyProtocolEventAbort                 EventID = "abort"
	PairingCeremonyProtocolEventPairBegin             EventID = "pair_begin"
	PairingCeremonyProtocolEventRecvAcceptToInitiator EventID = "recv_accept_to_initiator"
	PairingCeremonyProtocolEventRecvAcceptToResponder EventID = "recv_accept_to_responder"
	PairingCeremonyProtocolEventRecvConfirm           EventID = "recv_confirm"
	PairingCeremonyProtocolEventRecvMessage1          EventID = "recv_message1"
	PairingCeremonyProtocolEventRecvMessage2          EventID = "recv_message2"
	PairingCeremonyProtocolEventRecvRejectToInitiator EventID = "recv_reject_to_initiator"
	PairingCeremonyProtocolEventRecvRejectToResponder EventID = "recv_reject_to_responder"
	PairingCeremonyProtocolEventRelayConnected        EventID = "relay_connected"
	PairingCeremonyProtocolEventRelayRegistered       EventID = "relay_registered"
	PairingCeremonyProtocolEventTokenAccepted         EventID = "token_accepted"
	PairingCeremonyProtocolEventUserAccept            EventID = "user_accept"
	PairingCeremonyProtocolEventUserReject            EventID = "user_reject"
)

func PairingCeremonyProtocol() *Protocol {
	return &Protocol{
		Name: "PairingCeremony",
		Actors: []Actor{
			{Name: "responder", Initial: "Idle", Transitions: []Transition{
				{From: "Idle", To: "RegisteringRelay", On: Internal("pair_begin"), Do: "register_relay"},
				{From: "RegisteringRelay", To: "WaitingForMessage1", On: Internal("relay_registered"), Do: "mint_token", Updates: []VarUpdate{{Var: "responder_token_psk", Expr: "\"psk\""}}},
				{From: "WaitingForMessage1", To: "AwaitingConfirm", On: Recv("message1"), Do: "write_message2", Sends: []Send{{To: "initiator", Msg: "message2", Fields: map[string]string{"eph": "\"responder_eph\"", "secret": "\"pairing_secret\""}}}, Updates: []VarUpdate{{Var: "responder_peer_static", Expr: "recv_msg.static"}, {Var: "responder_peer_eph", Expr: "recv_msg.eph"}, {Var: "responder_secret", Expr: "\"pairing_secret\""}}},
				{From: "AwaitingConfirm", To: "AwaitingUserVerdict", On: Recv("confirm"), Do: "verify_confirm", Updates: []VarUpdate{{Var: "responder_psk_consumed", Expr: "\"true\""}, {Var: "responder_code", Expr: "DeriveCode(HandshakeHash(responder_peer_static, responder_peer_eph, responder_static_pub, \"responder_eph\", responder_token_psk))"}}},
				{From: "AwaitingUserVerdict", To: "AwaitingPeerVerdict", On: Internal("user_accept"), Sends: []Send{{To: "initiator", Msg: "accept_to_initiator"}}, Updates: []VarUpdate{{Var: "responder_verdict", Expr: "\"accept\""}}},
				{From: "AwaitingUserVerdict", To: "Rejected", On: Internal("user_reject"), Sends: []Send{{To: "initiator", Msg: "reject_to_initiator"}}, Updates: []VarUpdate{{Var: "responder_verdict", Expr: "\"reject\""}}},
				{From: "AwaitingPeerVerdict", To: "Paired", On: Recv("accept_to_responder"), Do: "store_record", Updates: []VarUpdate{{Var: "responder_peer_verdict", Expr: "\"accept\""}}},
				{From: "AwaitingPeerVerdict", To: "Rejected", On: Recv("reject_to_responder"), Updates: []VarUpdate{{Var: "responder_peer_verdict", Expr: "\"reject\""}}},
				{From: "RegisteringRelay", To: "Aborted", On: Internal("abort")},
				{From: "WaitingForMessage1", To: "Aborted", On: Internal("abort")},
				{From: "AwaitingConfirm", To: "Aborted", On: Internal("abort")},
				{From: "AwaitingUserVerdict", To: "Aborted", On: Internal("abort")},
				{From: "AwaitingPeerVerdict", To: "Aborted", On: Internal("abort")},
			}},
			{Name: "initiator", Initial: "Idle", Transitions: []Transition{
				{From: "Idle", To: "ConnectingRelay", On: Internal("token_accepted"), Do: "decode_token", Updates: []VarUpdate{{Var: "initiator_token_static", Expr: "\"responder_static\""}, {Var: "initiator_token_psk", Expr: "\"psk\""}}},
				{From: "Idle", To: "Aborted", On: Internal("abort")},
				{From: "ConnectingRelay", To: "AwaitingMessage2", On: Internal("relay_connected"), Do: "write_message1", Sends: []Send{{To: "responder", Msg: "message1", Fields: map[string]string{"eph": "\"initiator_eph\"", "static": "initiator_static_pub"}}}},
				{From: "AwaitingMessage2", To: "AwaitingUserVerdict", On: Recv("message2"), Do: "read_message2", Sends: []Send{{To: "responder", Msg: "confirm"}}, Updates: []VarUpdate{{Var: "initiator_peer_eph", Expr: "recv_msg.eph"}, {Var: "initiator_secret", Expr: "recv_msg.secret"}, {Var: "initiator_code", Expr: "DeriveCode(HandshakeHash(initiator_static_pub, \"initiator_eph\", initiator_token_static, recv_msg.eph, initiator_token_psk))"}}},
				{From: "AwaitingUserVerdict", To: "AwaitingPeerVerdict", On: Internal("user_accept"), Sends: []Send{{To: "responder", Msg: "accept_to_responder"}}, Updates: []VarUpdate{{Var: "initiator_verdict", Expr: "\"accept\""}}},
				{From: "AwaitingUserVerdict", To: "Rejected", On: Internal("user_reject"), Sends: []Send{{To: "responder", Msg: "reject_to_responder"}}, Updates: []VarUpdate{{Var: "initiator_verdict", Expr: "\"reject\""}}},
				{From: "AwaitingPeerVerdict", To: "Paired", On: Recv("accept_to_initiator"), Do: "store_record", Updates: []VarUpdate{{Var: "initiator_peer_verdict", Expr: "\"accept\""}}},
				{From: "AwaitingPeerVerdict", To: "Rejected", On: Recv("reject_to_initiator"), Updates: []VarUpdate{{Var: "initiator_peer_verdict", Expr: "\"reject\""}}},
				{From: "ConnectingRelay", To: "Aborted", On: Internal("abort")},
				{From: "AwaitingMessage2", To: "Aborted", On: Internal("abort")},
				{From: "AwaitingUserVerdict", To: "Aborted", On: Internal("abort")},
				{From: "AwaitingPeerVerdict", To: "Aborted", On: Internal("abort")},
			}},
		},
		Messages: []Message{
			{Type: "message1", From: "initiator", To: "responder", Desc: "Noise message 1 \"-> e, es, s, ss\" whose payload is the relay's admission challenge R: initiator ephemeral (cleartext), encrypted initiator static key and encrypted R; exactly 128 bytes"},
			{Type: "message2", From: "responder", To: "initiator", Desc: "Noise message 2 \"<- e, ee, se, psk\": responder ephemeral (cleartext) and the encrypted 32-byte pairing secret; exactly 80 bytes"},
			{Type: "confirm", From: "initiator", To: "responder", Desc: "confirm record: the first primary-stream record from the initiator, data type, empty plaintext; exactly 17 bytes (section 7)"},
			{Type: "accept_to_initiator", From: "responder", To: "initiator", Desc: "verdict record 0x01 (accept): the responder's first primary-stream record (counter 0)"},
			{Type: "reject_to_initiator", From: "responder", To: "initiator", Desc: "verdict record 0x00 (reject): the responder's first primary-stream record (counter 0)"},
			{Type: "accept_to_responder", From: "initiator", To: "responder", Desc: "verdict record 0x01 (accept): the initiator's second primary-stream record (counter 1)"},
			{Type: "reject_to_responder", From: "initiator", To: "responder", Desc: "verdict record 0x00 (reject): the initiator's second primary-stream record (counter 1)"},
		},
		Vars: []VarDef{
			{Name: "responder_static_pub", Initial: "\"responder_static\"", Desc: "responder's long-term X25519 static public key"},
			{Name: "initiator_static_pub", Initial: "\"initiator_static\"", Desc: "initiator's long-term X25519 static public key"},
			{Name: "responder_token_psk", Initial: "\"none\"", Desc: "one-time psk the responder minted into the token"},
			{Name: "responder_psk_consumed", Initial: "\"false\"", Desc: "has a confirm record verified (consuming the psk)?"},
			{Name: "responder_peer_static", Initial: "\"none\"", Desc: "initiator static key the responder authenticated from message 1"},
			{Name: "responder_peer_eph", Initial: "\"none\"", Desc: "initiator ephemeral key from message 1"},
			{Name: "responder_secret", Initial: "\"none\"", Desc: "pairing secret the responder sent in message 2"},
			{Name: "responder_code", Initial: "<<\"none\">>", Desc: "confirmation code from the responder's final handshake hash"},
			{Name: "responder_verdict", Initial: "\"none\"", Desc: "the responder user's verdict"},
			{Name: "responder_peer_verdict", Initial: "\"none\"", Desc: "the initiator's verdict as the responder received it"},
			{Name: "initiator_token_static", Initial: "\"none\"", Desc: "responder static key from the token"},
			{Name: "initiator_token_psk", Initial: "\"none\"", Desc: "psk from the token"},
			{Name: "initiator_peer_eph", Initial: "\"none\"", Desc: "responder ephemeral key from message 2"},
			{Name: "initiator_secret", Initial: "\"none\"", Desc: "pairing secret decrypted from message 2"},
			{Name: "initiator_code", Initial: "<<\"none\">>", Desc: "confirmation code from the initiator's final handshake hash"},
			{Name: "initiator_verdict", Initial: "\"none\"", Desc: "the initiator user's verdict"},
			{Name: "initiator_peer_verdict", Initial: "\"none\"", Desc: "the responder's verdict as the initiator received it"},
			{Name: "recv_msg", Initial: "[type |-> \"none\"]", Desc: "last received message (staging slot)"},
		},
		Guards: []GuardDef{},
		Operators: []Operator{
			{Name: "HandshakeHash", Params: "is, ie, rs, re, psk", Expr: "<<\"h\", is, ie, rs, re, psk>>", Desc: "Symbolic final handshake hash h: it covers both static keys, both ephemeral keys and the psk (section 8.5), in role order, so both sides of one handshake compute the same value."},
			{Name: "DeriveCode", Params: "h", Expr: "<<\"code\", h>>", Desc: "Confirmation code = KDF(h, \"pigeon/v2/pair-code\") reduced to 6 digits (section 8.5)."},
			{Name: "InstanceIDOf", Params: "k", Expr: "<<\"instance_id\", k>>", Desc: "InstanceID(S) = base64url-nopad(HASH(S)[0:16]) (section 3): a function of the static key alone."},
			{Name: "ValidPairingRecord", Params: "r", Expr: "r.peer_static_pub /= \"none\" /\\ r.pairing_secret /= \"none\" /\\ r.peer_instance_id = InstanceIDOf(r.peer_static_pub)", Desc: "Interface contract with SessionMachine: a v2 PairingRecord carries an authenticated peer static key, a pairing secret, and a peer instance ID computed from that key (sections 3 and 9)."},
		},
		AdvActions: []AdvAction{},
		Properties: []Property{
			{Name: "HonestPairingMatchesCodes", Kind: Invariant, Expr: "(responder_code /= <<\"none\">> /\\ initiator_code /= <<\"none\">>) => responder_code = initiator_code", Desc: "In an honest run both sides derive the same confirmation code."},
			{Name: "HonestPairingCompletes", Kind: Liveness, Expr: "responder_state = responder_Paired /\\ initiator_state = initiator_Paired", Desc: "With both users accepting and nothing aborting, both sides eventually reach Paired."},
			{Name: "PairingProducesValidRecord", Kind: Invariant, Expr: "(responder_state = responder_Paired => ValidPairingRecord([peer_static_pub |-> responder_peer_static, peer_instance_id |-> InstanceIDOf(responder_peer_static), pairing_secret |-> responder_secret])) /\\ (initiator_state = initiator_Paired => ValidPairingRecord([peer_static_pub |-> initiator_token_static, peer_instance_id |-> InstanceIDOf(initiator_token_static), pairing_secret |-> initiator_secret]))", Desc: "Postcondition: whenever a side reaches Paired, the record it stores satisfies the ValidPairingRecord contract; the peer instance ID is computed from the authenticated static key, never read from the wire."},
			{Name: "PairedRecordsAgree", Kind: Invariant, Expr: "(responder_state = responder_Paired /\\ initiator_state = initiator_Paired) => (responder_secret = initiator_secret /\\ responder_peer_static = initiator_static_pub /\\ initiator_token_static = responder_static_pub)", Desc: "When both sides pair, they hold the same pairing secret and each holds the other's static key."},
			{Name: "PairedRequiresBothAccepts", Kind: Invariant, Expr: "(responder_state = responder_Paired => (responder_verdict = \"accept\" /\\ initiator_verdict = \"accept\")) /\\ (initiator_state = initiator_Paired => (initiator_verdict = \"accept\" /\\ responder_verdict = \"accept\"))", Desc: "A side stores a record only if its own user and the peer's user both accepted."},
			{Name: "RejectStoresNothing", Kind: Invariant, Expr: "(responder_verdict = \"reject\" \\/ initiator_verdict = \"reject\") => (responder_state /= responder_Paired /\\ initiator_state /= initiator_Paired)", Desc: "A reject verdict on either side means neither side stores a record."},
			{Name: "CodeRequiresConfirm", Kind: Invariant, Expr: "responder_code /= <<\"none\">> => responder_psk_consumed = \"true\"", Desc: "The responder derives (and shows) a code only after the confirm record verified, which consumes the psk."},
		},
		ChannelBound: 3,
		OneShot:      true,
	}
}

// PairingCeremonyProtocolResponderMachine is the generated state machine for the responder actor.
type PairingCeremonyProtocolResponderMachine struct {
	State                State
	ResponderTokenPsk    string // one-time psk the responder minted into the token
	ResponderPskConsumed string // has a confirm record verified (consuming the psk)?
	ResponderPeerStatic  string // initiator static key the responder authenticated from message 1
	ResponderPeerEph     string // initiator ephemeral key from message 1
	ResponderSecret      string // pairing secret the responder sent in message 2
	ResponderCode        string // confirmation code from the responder's final handshake hash
	ResponderVerdict     string // the responder user's verdict
	ResponderPeerVerdict string // the initiator's verdict as the responder received it

	Guards   map[GuardID]func() bool
	Actions  map[ActionID]func() error
	OnChange func(varName string)
}

func NewPairingCeremonyProtocolResponderMachine() *PairingCeremonyProtocolResponderMachine {
	return &PairingCeremonyProtocolResponderMachine{
		State:                PairingCeremonyProtocolResponderIdle,
		ResponderTokenPsk:    "none",
		ResponderPskConsumed: "false",
		ResponderPeerStatic:  "none",
		ResponderPeerEph:     "none",
		ResponderSecret:      "none",
		ResponderCode:        "",
		ResponderVerdict:     "none",
		ResponderPeerVerdict: "none",
		Guards:               make(map[GuardID]func() bool),
		Actions:              make(map[ActionID]func() error),
	}
}

func (m *PairingCeremonyProtocolResponderMachine) HandleMessage(msg MsgType) (bool, error) {
	switch {
	case m.State == PairingCeremonyProtocolResponderWaitingForMessage1 && msg == PairingCeremonyProtocolMsgMessage1:
		if fn := m.Actions[PairingCeremonyProtocolActionWriteMessage2]; fn != nil {
			if err := fn(); err != nil {
				return false, err
			}
		}
		// responder_peer_static: recv_msg.static (set by action)
		// responder_peer_eph: recv_msg.eph (set by action)
		m.ResponderSecret = "pairing_secret"
		if m.OnChange != nil {
			m.OnChange("responder_secret")
		}
		m.State = PairingCeremonyProtocolResponderAwaitingConfirm
		return true, nil
	case m.State == PairingCeremonyProtocolResponderAwaitingConfirm && msg == PairingCeremonyProtocolMsgConfirm:
		if fn := m.Actions[PairingCeremonyProtocolActionVerifyConfirm]; fn != nil {
			if err := fn(); err != nil {
				return false, err
			}
		}
		m.ResponderPskConsumed = "true"
		if m.OnChange != nil {
			m.OnChange("responder_psk_consumed")
		}
		// responder_code: DeriveCode(HandshakeHash(responder_peer_static, responder_peer_eph, responder_static_pub, "responder_eph", responder_token_psk)) (set by action)
		m.State = PairingCeremonyProtocolResponderAwaitingUserVerdict
		return true, nil
	case m.State == PairingCeremonyProtocolResponderAwaitingPeerVerdict && msg == PairingCeremonyProtocolMsgAcceptToResponder:
		if fn := m.Actions[PairingCeremonyProtocolActionStoreRecord]; fn != nil {
			if err := fn(); err != nil {
				return false, err
			}
		}
		m.ResponderPeerVerdict = "accept"
		if m.OnChange != nil {
			m.OnChange("responder_peer_verdict")
		}
		m.State = PairingCeremonyProtocolResponderPaired
		return true, nil
	case m.State == PairingCeremonyProtocolResponderAwaitingPeerVerdict && msg == PairingCeremonyProtocolMsgRejectToResponder:
		m.ResponderPeerVerdict = "reject"
		if m.OnChange != nil {
			m.OnChange("responder_peer_verdict")
		}
		m.State = PairingCeremonyProtocolResponderRejected
		return true, nil
	}
	return false, nil
}

func (m *PairingCeremonyProtocolResponderMachine) Step(event EventID) (bool, error) {
	switch {
	case m.State == PairingCeremonyProtocolResponderIdle && event == PairingCeremonyProtocolEventPairBegin:
		if fn := m.Actions[PairingCeremonyProtocolActionRegisterRelay]; fn != nil {
			if err := fn(); err != nil {
				return false, err
			}
		}
		m.State = PairingCeremonyProtocolResponderRegisteringRelay
		return true, nil
	case m.State == PairingCeremonyProtocolResponderRegisteringRelay && event == PairingCeremonyProtocolEventRelayRegistered:
		if fn := m.Actions[PairingCeremonyProtocolActionMintToken]; fn != nil {
			if err := fn(); err != nil {
				return false, err
			}
		}
		m.ResponderTokenPsk = "psk"
		if m.OnChange != nil {
			m.OnChange("responder_token_psk")
		}
		m.State = PairingCeremonyProtocolResponderWaitingForMessage1
		return true, nil
	case m.State == PairingCeremonyProtocolResponderAwaitingUserVerdict && event == PairingCeremonyProtocolEventUserAccept:
		m.ResponderVerdict = "accept"
		if m.OnChange != nil {
			m.OnChange("responder_verdict")
		}
		m.State = PairingCeremonyProtocolResponderAwaitingPeerVerdict
		return true, nil
	case m.State == PairingCeremonyProtocolResponderAwaitingUserVerdict && event == PairingCeremonyProtocolEventUserReject:
		m.ResponderVerdict = "reject"
		if m.OnChange != nil {
			m.OnChange("responder_verdict")
		}
		m.State = PairingCeremonyProtocolResponderRejected
		return true, nil
	case m.State == PairingCeremonyProtocolResponderRegisteringRelay && event == PairingCeremonyProtocolEventAbort:
		m.State = PairingCeremonyProtocolResponderAborted
		return true, nil
	case m.State == PairingCeremonyProtocolResponderWaitingForMessage1 && event == PairingCeremonyProtocolEventAbort:
		m.State = PairingCeremonyProtocolResponderAborted
		return true, nil
	case m.State == PairingCeremonyProtocolResponderAwaitingConfirm && event == PairingCeremonyProtocolEventAbort:
		m.State = PairingCeremonyProtocolResponderAborted
		return true, nil
	case m.State == PairingCeremonyProtocolResponderAwaitingUserVerdict && event == PairingCeremonyProtocolEventAbort:
		m.State = PairingCeremonyProtocolResponderAborted
		return true, nil
	case m.State == PairingCeremonyProtocolResponderAwaitingPeerVerdict && event == PairingCeremonyProtocolEventAbort:
		m.State = PairingCeremonyProtocolResponderAborted
		return true, nil
	}
	return false, nil
}

func (m *PairingCeremonyProtocolResponderMachine) HandleEvent(ev EventID) ([]CmdID, error) {
	switch {
	case m.State == PairingCeremonyProtocolResponderIdle && ev == PairingCeremonyProtocolEventPairBegin:
		if fn := m.Actions[PairingCeremonyProtocolActionRegisterRelay]; fn != nil {
			if err := fn(); err != nil {
				return nil, err
			}
		}
		m.State = PairingCeremonyProtocolResponderRegisteringRelay
		return nil, nil
	case m.State == PairingCeremonyProtocolResponderRegisteringRelay && ev == PairingCeremonyProtocolEventRelayRegistered:
		if fn := m.Actions[PairingCeremonyProtocolActionMintToken]; fn != nil {
			if err := fn(); err != nil {
				return nil, err
			}
		}
		m.ResponderTokenPsk = "psk"
		if m.OnChange != nil {
			m.OnChange("responder_token_psk")
		}
		m.State = PairingCeremonyProtocolResponderWaitingForMessage1
		return nil, nil
	case m.State == PairingCeremonyProtocolResponderWaitingForMessage1 && ev == PairingCeremonyProtocolEventRecvMessage1:
		if fn := m.Actions[PairingCeremonyProtocolActionWriteMessage2]; fn != nil {
			if err := fn(); err != nil {
				return nil, err
			}
		}
		// responder_peer_static: recv_msg.static (set by action)
		// responder_peer_eph: recv_msg.eph (set by action)
		m.ResponderSecret = "pairing_secret"
		if m.OnChange != nil {
			m.OnChange("responder_secret")
		}
		m.State = PairingCeremonyProtocolResponderAwaitingConfirm
		return nil, nil
	case m.State == PairingCeremonyProtocolResponderAwaitingConfirm && ev == PairingCeremonyProtocolEventRecvConfirm:
		if fn := m.Actions[PairingCeremonyProtocolActionVerifyConfirm]; fn != nil {
			if err := fn(); err != nil {
				return nil, err
			}
		}
		m.ResponderPskConsumed = "true"
		if m.OnChange != nil {
			m.OnChange("responder_psk_consumed")
		}
		// responder_code: DeriveCode(HandshakeHash(responder_peer_static, responder_peer_eph, responder_static_pub, "responder_eph", responder_token_psk)) (set by action)
		m.State = PairingCeremonyProtocolResponderAwaitingUserVerdict
		return nil, nil
	case m.State == PairingCeremonyProtocolResponderAwaitingUserVerdict && ev == PairingCeremonyProtocolEventUserAccept:
		m.ResponderVerdict = "accept"
		if m.OnChange != nil {
			m.OnChange("responder_verdict")
		}
		m.State = PairingCeremonyProtocolResponderAwaitingPeerVerdict
		return nil, nil
	case m.State == PairingCeremonyProtocolResponderAwaitingUserVerdict && ev == PairingCeremonyProtocolEventUserReject:
		m.ResponderVerdict = "reject"
		if m.OnChange != nil {
			m.OnChange("responder_verdict")
		}
		m.State = PairingCeremonyProtocolResponderRejected
		return nil, nil
	case m.State == PairingCeremonyProtocolResponderAwaitingPeerVerdict && ev == PairingCeremonyProtocolEventRecvAcceptToResponder:
		if fn := m.Actions[PairingCeremonyProtocolActionStoreRecord]; fn != nil {
			if err := fn(); err != nil {
				return nil, err
			}
		}
		m.ResponderPeerVerdict = "accept"
		if m.OnChange != nil {
			m.OnChange("responder_peer_verdict")
		}
		m.State = PairingCeremonyProtocolResponderPaired
		return nil, nil
	case m.State == PairingCeremonyProtocolResponderAwaitingPeerVerdict && ev == PairingCeremonyProtocolEventRecvRejectToResponder:
		m.ResponderPeerVerdict = "reject"
		if m.OnChange != nil {
			m.OnChange("responder_peer_verdict")
		}
		m.State = PairingCeremonyProtocolResponderRejected
		return nil, nil
	case m.State == PairingCeremonyProtocolResponderRegisteringRelay && ev == PairingCeremonyProtocolEventAbort:
		m.State = PairingCeremonyProtocolResponderAborted
		return nil, nil
	case m.State == PairingCeremonyProtocolResponderWaitingForMessage1 && ev == PairingCeremonyProtocolEventAbort:
		m.State = PairingCeremonyProtocolResponderAborted
		return nil, nil
	case m.State == PairingCeremonyProtocolResponderAwaitingConfirm && ev == PairingCeremonyProtocolEventAbort:
		m.State = PairingCeremonyProtocolResponderAborted
		return nil, nil
	case m.State == PairingCeremonyProtocolResponderAwaitingUserVerdict && ev == PairingCeremonyProtocolEventAbort:
		m.State = PairingCeremonyProtocolResponderAborted
		return nil, nil
	case m.State == PairingCeremonyProtocolResponderAwaitingPeerVerdict && ev == PairingCeremonyProtocolEventAbort:
		m.State = PairingCeremonyProtocolResponderAborted
		return nil, nil
	}
	return nil, nil
}

// PairingCeremonyProtocolInitiatorMachine is the generated state machine for the initiator actor.
type PairingCeremonyProtocolInitiatorMachine struct {
	State                State
	InitiatorTokenStatic string // responder static key from the token
	InitiatorTokenPsk    string // psk from the token
	InitiatorPeerEph     string // responder ephemeral key from message 2
	InitiatorSecret      string // pairing secret decrypted from message 2
	InitiatorCode        string // confirmation code from the initiator's final handshake hash
	InitiatorVerdict     string // the initiator user's verdict
	InitiatorPeerVerdict string // the responder's verdict as the initiator received it

	Guards   map[GuardID]func() bool
	Actions  map[ActionID]func() error
	OnChange func(varName string)
}

func NewPairingCeremonyProtocolInitiatorMachine() *PairingCeremonyProtocolInitiatorMachine {
	return &PairingCeremonyProtocolInitiatorMachine{
		State:                PairingCeremonyProtocolInitiatorIdle,
		InitiatorTokenStatic: "none",
		InitiatorTokenPsk:    "none",
		InitiatorPeerEph:     "none",
		InitiatorSecret:      "none",
		InitiatorCode:        "",
		InitiatorVerdict:     "none",
		InitiatorPeerVerdict: "none",
		Guards:               make(map[GuardID]func() bool),
		Actions:              make(map[ActionID]func() error),
	}
}

func (m *PairingCeremonyProtocolInitiatorMachine) HandleMessage(msg MsgType) (bool, error) {
	switch {
	case m.State == PairingCeremonyProtocolInitiatorAwaitingMessage2 && msg == PairingCeremonyProtocolMsgMessage2:
		if fn := m.Actions[PairingCeremonyProtocolActionReadMessage2]; fn != nil {
			if err := fn(); err != nil {
				return false, err
			}
		}
		// initiator_peer_eph: recv_msg.eph (set by action)
		// initiator_secret: recv_msg.secret (set by action)
		// initiator_code: DeriveCode(HandshakeHash(initiator_static_pub, "initiator_eph", initiator_token_static, recv_msg.eph, initiator_token_psk)) (set by action)
		m.State = PairingCeremonyProtocolInitiatorAwaitingUserVerdict
		return true, nil
	case m.State == PairingCeremonyProtocolInitiatorAwaitingPeerVerdict && msg == PairingCeremonyProtocolMsgAcceptToInitiator:
		if fn := m.Actions[PairingCeremonyProtocolActionStoreRecord]; fn != nil {
			if err := fn(); err != nil {
				return false, err
			}
		}
		m.InitiatorPeerVerdict = "accept"
		if m.OnChange != nil {
			m.OnChange("initiator_peer_verdict")
		}
		m.State = PairingCeremonyProtocolInitiatorPaired
		return true, nil
	case m.State == PairingCeremonyProtocolInitiatorAwaitingPeerVerdict && msg == PairingCeremonyProtocolMsgRejectToInitiator:
		m.InitiatorPeerVerdict = "reject"
		if m.OnChange != nil {
			m.OnChange("initiator_peer_verdict")
		}
		m.State = PairingCeremonyProtocolInitiatorRejected
		return true, nil
	}
	return false, nil
}

func (m *PairingCeremonyProtocolInitiatorMachine) Step(event EventID) (bool, error) {
	switch {
	case m.State == PairingCeremonyProtocolInitiatorIdle && event == PairingCeremonyProtocolEventTokenAccepted:
		if fn := m.Actions[PairingCeremonyProtocolActionDecodeToken]; fn != nil {
			if err := fn(); err != nil {
				return false, err
			}
		}
		m.InitiatorTokenStatic = "responder_static"
		if m.OnChange != nil {
			m.OnChange("initiator_token_static")
		}
		m.InitiatorTokenPsk = "psk"
		if m.OnChange != nil {
			m.OnChange("initiator_token_psk")
		}
		m.State = PairingCeremonyProtocolInitiatorConnectingRelay
		return true, nil
	case m.State == PairingCeremonyProtocolInitiatorIdle && event == PairingCeremonyProtocolEventAbort:
		m.State = PairingCeremonyProtocolInitiatorAborted
		return true, nil
	case m.State == PairingCeremonyProtocolInitiatorConnectingRelay && event == PairingCeremonyProtocolEventRelayConnected:
		if fn := m.Actions[PairingCeremonyProtocolActionWriteMessage1]; fn != nil {
			if err := fn(); err != nil {
				return false, err
			}
		}
		m.State = PairingCeremonyProtocolInitiatorAwaitingMessage2
		return true, nil
	case m.State == PairingCeremonyProtocolInitiatorAwaitingUserVerdict && event == PairingCeremonyProtocolEventUserAccept:
		m.InitiatorVerdict = "accept"
		if m.OnChange != nil {
			m.OnChange("initiator_verdict")
		}
		m.State = PairingCeremonyProtocolInitiatorAwaitingPeerVerdict
		return true, nil
	case m.State == PairingCeremonyProtocolInitiatorAwaitingUserVerdict && event == PairingCeremonyProtocolEventUserReject:
		m.InitiatorVerdict = "reject"
		if m.OnChange != nil {
			m.OnChange("initiator_verdict")
		}
		m.State = PairingCeremonyProtocolInitiatorRejected
		return true, nil
	case m.State == PairingCeremonyProtocolInitiatorConnectingRelay && event == PairingCeremonyProtocolEventAbort:
		m.State = PairingCeremonyProtocolInitiatorAborted
		return true, nil
	case m.State == PairingCeremonyProtocolInitiatorAwaitingMessage2 && event == PairingCeremonyProtocolEventAbort:
		m.State = PairingCeremonyProtocolInitiatorAborted
		return true, nil
	case m.State == PairingCeremonyProtocolInitiatorAwaitingUserVerdict && event == PairingCeremonyProtocolEventAbort:
		m.State = PairingCeremonyProtocolInitiatorAborted
		return true, nil
	case m.State == PairingCeremonyProtocolInitiatorAwaitingPeerVerdict && event == PairingCeremonyProtocolEventAbort:
		m.State = PairingCeremonyProtocolInitiatorAborted
		return true, nil
	}
	return false, nil
}

func (m *PairingCeremonyProtocolInitiatorMachine) HandleEvent(ev EventID) ([]CmdID, error) {
	switch {
	case m.State == PairingCeremonyProtocolInitiatorIdle && ev == PairingCeremonyProtocolEventTokenAccepted:
		if fn := m.Actions[PairingCeremonyProtocolActionDecodeToken]; fn != nil {
			if err := fn(); err != nil {
				return nil, err
			}
		}
		m.InitiatorTokenStatic = "responder_static"
		if m.OnChange != nil {
			m.OnChange("initiator_token_static")
		}
		m.InitiatorTokenPsk = "psk"
		if m.OnChange != nil {
			m.OnChange("initiator_token_psk")
		}
		m.State = PairingCeremonyProtocolInitiatorConnectingRelay
		return nil, nil
	case m.State == PairingCeremonyProtocolInitiatorIdle && ev == PairingCeremonyProtocolEventAbort:
		m.State = PairingCeremonyProtocolInitiatorAborted
		return nil, nil
	case m.State == PairingCeremonyProtocolInitiatorConnectingRelay && ev == PairingCeremonyProtocolEventRelayConnected:
		if fn := m.Actions[PairingCeremonyProtocolActionWriteMessage1]; fn != nil {
			if err := fn(); err != nil {
				return nil, err
			}
		}
		m.State = PairingCeremonyProtocolInitiatorAwaitingMessage2
		return nil, nil
	case m.State == PairingCeremonyProtocolInitiatorAwaitingMessage2 && ev == PairingCeremonyProtocolEventRecvMessage2:
		if fn := m.Actions[PairingCeremonyProtocolActionReadMessage2]; fn != nil {
			if err := fn(); err != nil {
				return nil, err
			}
		}
		// initiator_peer_eph: recv_msg.eph (set by action)
		// initiator_secret: recv_msg.secret (set by action)
		// initiator_code: DeriveCode(HandshakeHash(initiator_static_pub, "initiator_eph", initiator_token_static, recv_msg.eph, initiator_token_psk)) (set by action)
		m.State = PairingCeremonyProtocolInitiatorAwaitingUserVerdict
		return nil, nil
	case m.State == PairingCeremonyProtocolInitiatorAwaitingUserVerdict && ev == PairingCeremonyProtocolEventUserAccept:
		m.InitiatorVerdict = "accept"
		if m.OnChange != nil {
			m.OnChange("initiator_verdict")
		}
		m.State = PairingCeremonyProtocolInitiatorAwaitingPeerVerdict
		return nil, nil
	case m.State == PairingCeremonyProtocolInitiatorAwaitingUserVerdict && ev == PairingCeremonyProtocolEventUserReject:
		m.InitiatorVerdict = "reject"
		if m.OnChange != nil {
			m.OnChange("initiator_verdict")
		}
		m.State = PairingCeremonyProtocolInitiatorRejected
		return nil, nil
	case m.State == PairingCeremonyProtocolInitiatorAwaitingPeerVerdict && ev == PairingCeremonyProtocolEventRecvAcceptToInitiator:
		if fn := m.Actions[PairingCeremonyProtocolActionStoreRecord]; fn != nil {
			if err := fn(); err != nil {
				return nil, err
			}
		}
		m.InitiatorPeerVerdict = "accept"
		if m.OnChange != nil {
			m.OnChange("initiator_peer_verdict")
		}
		m.State = PairingCeremonyProtocolInitiatorPaired
		return nil, nil
	case m.State == PairingCeremonyProtocolInitiatorAwaitingPeerVerdict && ev == PairingCeremonyProtocolEventRecvRejectToInitiator:
		m.InitiatorPeerVerdict = "reject"
		if m.OnChange != nil {
			m.OnChange("initiator_peer_verdict")
		}
		m.State = PairingCeremonyProtocolInitiatorRejected
		return nil, nil
	case m.State == PairingCeremonyProtocolInitiatorConnectingRelay && ev == PairingCeremonyProtocolEventAbort:
		m.State = PairingCeremonyProtocolInitiatorAborted
		return nil, nil
	case m.State == PairingCeremonyProtocolInitiatorAwaitingMessage2 && ev == PairingCeremonyProtocolEventAbort:
		m.State = PairingCeremonyProtocolInitiatorAborted
		return nil, nil
	case m.State == PairingCeremonyProtocolInitiatorAwaitingUserVerdict && ev == PairingCeremonyProtocolEventAbort:
		m.State = PairingCeremonyProtocolInitiatorAborted
		return nil, nil
	case m.State == PairingCeremonyProtocolInitiatorAwaitingPeerVerdict && ev == PairingCeremonyProtocolEventAbort:
		m.State = PairingCeremonyProtocolInitiatorAborted
		return nil, nil
	}
	return nil, nil
}
