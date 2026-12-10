// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Code generated from protocol/*.yaml. DO NOT EDIT.

package protocol

// PairingCeremony responder states.
const (
	PairingCeremonyResponderIdle                State = "Idle"
	PairingCeremonyResponderRegisteringRelay    State = "RegisteringRelay"
	PairingCeremonyResponderWaitingForMessage1  State = "WaitingForMessage1"
	PairingCeremonyResponderAwaitingConfirm     State = "AwaitingConfirm"
	PairingCeremonyResponderAwaitingUserVerdict State = "AwaitingUserVerdict"
	PairingCeremonyResponderAwaitingPeerVerdict State = "AwaitingPeerVerdict"
	PairingCeremonyResponderRejected            State = "Rejected"
	PairingCeremonyResponderPaired              State = "Paired"
	PairingCeremonyResponderAborted             State = "Aborted"
)

// PairingCeremony initiator states.
const (
	PairingCeremonyInitiatorIdle                State = "Idle"
	PairingCeremonyInitiatorConnectingRelay     State = "ConnectingRelay"
	PairingCeremonyInitiatorAborted             State = "Aborted"
	PairingCeremonyInitiatorAwaitingMessage2    State = "AwaitingMessage2"
	PairingCeremonyInitiatorAwaitingUserVerdict State = "AwaitingUserVerdict"
	PairingCeremonyInitiatorAwaitingPeerVerdict State = "AwaitingPeerVerdict"
	PairingCeremonyInitiatorRejected            State = "Rejected"
	PairingCeremonyInitiatorPaired              State = "Paired"
)

// PairingCeremony message types.
const (
	PairingCeremonyMsgMessage1          MsgType = "message1"
	PairingCeremonyMsgMessage2          MsgType = "message2"
	PairingCeremonyMsgConfirm           MsgType = "confirm"
	PairingCeremonyMsgAcceptToInitiator MsgType = "accept_to_initiator"
	PairingCeremonyMsgRejectToInitiator MsgType = "reject_to_initiator"
	PairingCeremonyMsgAcceptToResponder MsgType = "accept_to_responder"
	PairingCeremonyMsgRejectToResponder MsgType = "reject_to_responder"
)

// PairingCeremony guards.
const ()

// PairingCeremony actions.
const (
	PairingCeremonyActionDecodeToken   ActionID = "decode_token"
	PairingCeremonyActionMintToken     ActionID = "mint_token"
	PairingCeremonyActionReadMessage2  ActionID = "read_message2"
	PairingCeremonyActionRegisterRelay ActionID = "register_relay"
	PairingCeremonyActionStoreRecord   ActionID = "store_record"
	PairingCeremonyActionVerifyConfirm ActionID = "verify_confirm"
	PairingCeremonyActionWriteMessage1 ActionID = "write_message1"
	PairingCeremonyActionWriteMessage2 ActionID = "write_message2"
)

// PairingCeremony events.
const (
	PairingCeremonyEventAbort                 EventID = "abort"
	PairingCeremonyEventPairBegin             EventID = "pair_begin"
	PairingCeremonyEventRecvAcceptToInitiator EventID = "recv_accept_to_initiator"
	PairingCeremonyEventRecvAcceptToResponder EventID = "recv_accept_to_responder"
	PairingCeremonyEventRecvConfirm           EventID = "recv_confirm"
	PairingCeremonyEventRecvMessage1          EventID = "recv_message1"
	PairingCeremonyEventRecvMessage2          EventID = "recv_message2"
	PairingCeremonyEventRecvRejectToInitiator EventID = "recv_reject_to_initiator"
	PairingCeremonyEventRecvRejectToResponder EventID = "recv_reject_to_responder"
	PairingCeremonyEventRelayConnected        EventID = "relay_connected"
	PairingCeremonyEventRelayRegistered       EventID = "relay_registered"
	PairingCeremonyEventTokenAccepted         EventID = "token_accepted"
	PairingCeremonyEventUserAccept            EventID = "user_accept"
	PairingCeremonyEventUserReject            EventID = "user_reject"
)

func PairingCeremony() *Protocol {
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

// PairingCeremonyResponderMachine is the generated state machine for the responder actor.
type PairingCeremonyResponderMachine struct {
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

func NewPairingCeremonyResponderMachine() *PairingCeremonyResponderMachine {
	return &PairingCeremonyResponderMachine{
		State:                PairingCeremonyResponderIdle,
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

func (m *PairingCeremonyResponderMachine) HandleMessage(msg MsgType) (bool, error) {
	switch {
	case m.State == PairingCeremonyResponderWaitingForMessage1 && msg == PairingCeremonyMsgMessage1:
		if fn := m.Actions[PairingCeremonyActionWriteMessage2]; fn != nil {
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
		m.State = PairingCeremonyResponderAwaitingConfirm
		return true, nil
	case m.State == PairingCeremonyResponderAwaitingConfirm && msg == PairingCeremonyMsgConfirm:
		if fn := m.Actions[PairingCeremonyActionVerifyConfirm]; fn != nil {
			if err := fn(); err != nil {
				return false, err
			}
		}
		m.ResponderPskConsumed = "true"
		if m.OnChange != nil {
			m.OnChange("responder_psk_consumed")
		}
		// responder_code: DeriveCode(HandshakeHash(responder_peer_static, responder_peer_eph, responder_static_pub, "responder_eph", responder_token_psk)) (set by action)
		m.State = PairingCeremonyResponderAwaitingUserVerdict
		return true, nil
	case m.State == PairingCeremonyResponderAwaitingPeerVerdict && msg == PairingCeremonyMsgAcceptToResponder:
		if fn := m.Actions[PairingCeremonyActionStoreRecord]; fn != nil {
			if err := fn(); err != nil {
				return false, err
			}
		}
		m.ResponderPeerVerdict = "accept"
		if m.OnChange != nil {
			m.OnChange("responder_peer_verdict")
		}
		m.State = PairingCeremonyResponderPaired
		return true, nil
	case m.State == PairingCeremonyResponderAwaitingPeerVerdict && msg == PairingCeremonyMsgRejectToResponder:
		m.ResponderPeerVerdict = "reject"
		if m.OnChange != nil {
			m.OnChange("responder_peer_verdict")
		}
		m.State = PairingCeremonyResponderRejected
		return true, nil
	}
	return false, nil
}

func (m *PairingCeremonyResponderMachine) Step(event EventID) (bool, error) {
	switch {
	case m.State == PairingCeremonyResponderIdle && event == PairingCeremonyEventPairBegin:
		if fn := m.Actions[PairingCeremonyActionRegisterRelay]; fn != nil {
			if err := fn(); err != nil {
				return false, err
			}
		}
		m.State = PairingCeremonyResponderRegisteringRelay
		return true, nil
	case m.State == PairingCeremonyResponderRegisteringRelay && event == PairingCeremonyEventRelayRegistered:
		if fn := m.Actions[PairingCeremonyActionMintToken]; fn != nil {
			if err := fn(); err != nil {
				return false, err
			}
		}
		m.ResponderTokenPsk = "psk"
		if m.OnChange != nil {
			m.OnChange("responder_token_psk")
		}
		m.State = PairingCeremonyResponderWaitingForMessage1
		return true, nil
	case m.State == PairingCeremonyResponderAwaitingUserVerdict && event == PairingCeremonyEventUserAccept:
		m.ResponderVerdict = "accept"
		if m.OnChange != nil {
			m.OnChange("responder_verdict")
		}
		m.State = PairingCeremonyResponderAwaitingPeerVerdict
		return true, nil
	case m.State == PairingCeremonyResponderAwaitingUserVerdict && event == PairingCeremonyEventUserReject:
		m.ResponderVerdict = "reject"
		if m.OnChange != nil {
			m.OnChange("responder_verdict")
		}
		m.State = PairingCeremonyResponderRejected
		return true, nil
	case m.State == PairingCeremonyResponderRegisteringRelay && event == PairingCeremonyEventAbort:
		m.State = PairingCeremonyResponderAborted
		return true, nil
	case m.State == PairingCeremonyResponderWaitingForMessage1 && event == PairingCeremonyEventAbort:
		m.State = PairingCeremonyResponderAborted
		return true, nil
	case m.State == PairingCeremonyResponderAwaitingConfirm && event == PairingCeremonyEventAbort:
		m.State = PairingCeremonyResponderAborted
		return true, nil
	case m.State == PairingCeremonyResponderAwaitingUserVerdict && event == PairingCeremonyEventAbort:
		m.State = PairingCeremonyResponderAborted
		return true, nil
	case m.State == PairingCeremonyResponderAwaitingPeerVerdict && event == PairingCeremonyEventAbort:
		m.State = PairingCeremonyResponderAborted
		return true, nil
	}
	return false, nil
}

func (m *PairingCeremonyResponderMachine) HandleEvent(ev EventID) ([]CmdID, error) {
	switch {
	case m.State == PairingCeremonyResponderIdle && ev == PairingCeremonyEventPairBegin:
		if fn := m.Actions[PairingCeremonyActionRegisterRelay]; fn != nil {
			if err := fn(); err != nil {
				return nil, err
			}
		}
		m.State = PairingCeremonyResponderRegisteringRelay
		return nil, nil
	case m.State == PairingCeremonyResponderRegisteringRelay && ev == PairingCeremonyEventRelayRegistered:
		if fn := m.Actions[PairingCeremonyActionMintToken]; fn != nil {
			if err := fn(); err != nil {
				return nil, err
			}
		}
		m.ResponderTokenPsk = "psk"
		if m.OnChange != nil {
			m.OnChange("responder_token_psk")
		}
		m.State = PairingCeremonyResponderWaitingForMessage1
		return nil, nil
	case m.State == PairingCeremonyResponderWaitingForMessage1 && ev == PairingCeremonyEventRecvMessage1:
		if fn := m.Actions[PairingCeremonyActionWriteMessage2]; fn != nil {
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
		m.State = PairingCeremonyResponderAwaitingConfirm
		return nil, nil
	case m.State == PairingCeremonyResponderAwaitingConfirm && ev == PairingCeremonyEventRecvConfirm:
		if fn := m.Actions[PairingCeremonyActionVerifyConfirm]; fn != nil {
			if err := fn(); err != nil {
				return nil, err
			}
		}
		m.ResponderPskConsumed = "true"
		if m.OnChange != nil {
			m.OnChange("responder_psk_consumed")
		}
		// responder_code: DeriveCode(HandshakeHash(responder_peer_static, responder_peer_eph, responder_static_pub, "responder_eph", responder_token_psk)) (set by action)
		m.State = PairingCeremonyResponderAwaitingUserVerdict
		return nil, nil
	case m.State == PairingCeremonyResponderAwaitingUserVerdict && ev == PairingCeremonyEventUserAccept:
		m.ResponderVerdict = "accept"
		if m.OnChange != nil {
			m.OnChange("responder_verdict")
		}
		m.State = PairingCeremonyResponderAwaitingPeerVerdict
		return nil, nil
	case m.State == PairingCeremonyResponderAwaitingUserVerdict && ev == PairingCeremonyEventUserReject:
		m.ResponderVerdict = "reject"
		if m.OnChange != nil {
			m.OnChange("responder_verdict")
		}
		m.State = PairingCeremonyResponderRejected
		return nil, nil
	case m.State == PairingCeremonyResponderAwaitingPeerVerdict && ev == PairingCeremonyEventRecvAcceptToResponder:
		if fn := m.Actions[PairingCeremonyActionStoreRecord]; fn != nil {
			if err := fn(); err != nil {
				return nil, err
			}
		}
		m.ResponderPeerVerdict = "accept"
		if m.OnChange != nil {
			m.OnChange("responder_peer_verdict")
		}
		m.State = PairingCeremonyResponderPaired
		return nil, nil
	case m.State == PairingCeremonyResponderAwaitingPeerVerdict && ev == PairingCeremonyEventRecvRejectToResponder:
		m.ResponderPeerVerdict = "reject"
		if m.OnChange != nil {
			m.OnChange("responder_peer_verdict")
		}
		m.State = PairingCeremonyResponderRejected
		return nil, nil
	case m.State == PairingCeremonyResponderRegisteringRelay && ev == PairingCeremonyEventAbort:
		m.State = PairingCeremonyResponderAborted
		return nil, nil
	case m.State == PairingCeremonyResponderWaitingForMessage1 && ev == PairingCeremonyEventAbort:
		m.State = PairingCeremonyResponderAborted
		return nil, nil
	case m.State == PairingCeremonyResponderAwaitingConfirm && ev == PairingCeremonyEventAbort:
		m.State = PairingCeremonyResponderAborted
		return nil, nil
	case m.State == PairingCeremonyResponderAwaitingUserVerdict && ev == PairingCeremonyEventAbort:
		m.State = PairingCeremonyResponderAborted
		return nil, nil
	case m.State == PairingCeremonyResponderAwaitingPeerVerdict && ev == PairingCeremonyEventAbort:
		m.State = PairingCeremonyResponderAborted
		return nil, nil
	}
	return nil, nil
}

// PairingCeremonyInitiatorMachine is the generated state machine for the initiator actor.
type PairingCeremonyInitiatorMachine struct {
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

func NewPairingCeremonyInitiatorMachine() *PairingCeremonyInitiatorMachine {
	return &PairingCeremonyInitiatorMachine{
		State:                PairingCeremonyInitiatorIdle,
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

func (m *PairingCeremonyInitiatorMachine) HandleMessage(msg MsgType) (bool, error) {
	switch {
	case m.State == PairingCeremonyInitiatorAwaitingMessage2 && msg == PairingCeremonyMsgMessage2:
		if fn := m.Actions[PairingCeremonyActionReadMessage2]; fn != nil {
			if err := fn(); err != nil {
				return false, err
			}
		}
		// initiator_peer_eph: recv_msg.eph (set by action)
		// initiator_secret: recv_msg.secret (set by action)
		// initiator_code: DeriveCode(HandshakeHash(initiator_static_pub, "initiator_eph", initiator_token_static, recv_msg.eph, initiator_token_psk)) (set by action)
		m.State = PairingCeremonyInitiatorAwaitingUserVerdict
		return true, nil
	case m.State == PairingCeremonyInitiatorAwaitingPeerVerdict && msg == PairingCeremonyMsgAcceptToInitiator:
		if fn := m.Actions[PairingCeremonyActionStoreRecord]; fn != nil {
			if err := fn(); err != nil {
				return false, err
			}
		}
		m.InitiatorPeerVerdict = "accept"
		if m.OnChange != nil {
			m.OnChange("initiator_peer_verdict")
		}
		m.State = PairingCeremonyInitiatorPaired
		return true, nil
	case m.State == PairingCeremonyInitiatorAwaitingPeerVerdict && msg == PairingCeremonyMsgRejectToInitiator:
		m.InitiatorPeerVerdict = "reject"
		if m.OnChange != nil {
			m.OnChange("initiator_peer_verdict")
		}
		m.State = PairingCeremonyInitiatorRejected
		return true, nil
	}
	return false, nil
}

func (m *PairingCeremonyInitiatorMachine) Step(event EventID) (bool, error) {
	switch {
	case m.State == PairingCeremonyInitiatorIdle && event == PairingCeremonyEventTokenAccepted:
		if fn := m.Actions[PairingCeremonyActionDecodeToken]; fn != nil {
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
		m.State = PairingCeremonyInitiatorConnectingRelay
		return true, nil
	case m.State == PairingCeremonyInitiatorIdle && event == PairingCeremonyEventAbort:
		m.State = PairingCeremonyInitiatorAborted
		return true, nil
	case m.State == PairingCeremonyInitiatorConnectingRelay && event == PairingCeremonyEventRelayConnected:
		if fn := m.Actions[PairingCeremonyActionWriteMessage1]; fn != nil {
			if err := fn(); err != nil {
				return false, err
			}
		}
		m.State = PairingCeremonyInitiatorAwaitingMessage2
		return true, nil
	case m.State == PairingCeremonyInitiatorAwaitingUserVerdict && event == PairingCeremonyEventUserAccept:
		m.InitiatorVerdict = "accept"
		if m.OnChange != nil {
			m.OnChange("initiator_verdict")
		}
		m.State = PairingCeremonyInitiatorAwaitingPeerVerdict
		return true, nil
	case m.State == PairingCeremonyInitiatorAwaitingUserVerdict && event == PairingCeremonyEventUserReject:
		m.InitiatorVerdict = "reject"
		if m.OnChange != nil {
			m.OnChange("initiator_verdict")
		}
		m.State = PairingCeremonyInitiatorRejected
		return true, nil
	case m.State == PairingCeremonyInitiatorConnectingRelay && event == PairingCeremonyEventAbort:
		m.State = PairingCeremonyInitiatorAborted
		return true, nil
	case m.State == PairingCeremonyInitiatorAwaitingMessage2 && event == PairingCeremonyEventAbort:
		m.State = PairingCeremonyInitiatorAborted
		return true, nil
	case m.State == PairingCeremonyInitiatorAwaitingUserVerdict && event == PairingCeremonyEventAbort:
		m.State = PairingCeremonyInitiatorAborted
		return true, nil
	case m.State == PairingCeremonyInitiatorAwaitingPeerVerdict && event == PairingCeremonyEventAbort:
		m.State = PairingCeremonyInitiatorAborted
		return true, nil
	}
	return false, nil
}

func (m *PairingCeremonyInitiatorMachine) HandleEvent(ev EventID) ([]CmdID, error) {
	switch {
	case m.State == PairingCeremonyInitiatorIdle && ev == PairingCeremonyEventTokenAccepted:
		if fn := m.Actions[PairingCeremonyActionDecodeToken]; fn != nil {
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
		m.State = PairingCeremonyInitiatorConnectingRelay
		return nil, nil
	case m.State == PairingCeremonyInitiatorIdle && ev == PairingCeremonyEventAbort:
		m.State = PairingCeremonyInitiatorAborted
		return nil, nil
	case m.State == PairingCeremonyInitiatorConnectingRelay && ev == PairingCeremonyEventRelayConnected:
		if fn := m.Actions[PairingCeremonyActionWriteMessage1]; fn != nil {
			if err := fn(); err != nil {
				return nil, err
			}
		}
		m.State = PairingCeremonyInitiatorAwaitingMessage2
		return nil, nil
	case m.State == PairingCeremonyInitiatorAwaitingMessage2 && ev == PairingCeremonyEventRecvMessage2:
		if fn := m.Actions[PairingCeremonyActionReadMessage2]; fn != nil {
			if err := fn(); err != nil {
				return nil, err
			}
		}
		// initiator_peer_eph: recv_msg.eph (set by action)
		// initiator_secret: recv_msg.secret (set by action)
		// initiator_code: DeriveCode(HandshakeHash(initiator_static_pub, "initiator_eph", initiator_token_static, recv_msg.eph, initiator_token_psk)) (set by action)
		m.State = PairingCeremonyInitiatorAwaitingUserVerdict
		return nil, nil
	case m.State == PairingCeremonyInitiatorAwaitingUserVerdict && ev == PairingCeremonyEventUserAccept:
		m.InitiatorVerdict = "accept"
		if m.OnChange != nil {
			m.OnChange("initiator_verdict")
		}
		m.State = PairingCeremonyInitiatorAwaitingPeerVerdict
		return nil, nil
	case m.State == PairingCeremonyInitiatorAwaitingUserVerdict && ev == PairingCeremonyEventUserReject:
		m.InitiatorVerdict = "reject"
		if m.OnChange != nil {
			m.OnChange("initiator_verdict")
		}
		m.State = PairingCeremonyInitiatorRejected
		return nil, nil
	case m.State == PairingCeremonyInitiatorAwaitingPeerVerdict && ev == PairingCeremonyEventRecvAcceptToInitiator:
		if fn := m.Actions[PairingCeremonyActionStoreRecord]; fn != nil {
			if err := fn(); err != nil {
				return nil, err
			}
		}
		m.InitiatorPeerVerdict = "accept"
		if m.OnChange != nil {
			m.OnChange("initiator_peer_verdict")
		}
		m.State = PairingCeremonyInitiatorPaired
		return nil, nil
	case m.State == PairingCeremonyInitiatorAwaitingPeerVerdict && ev == PairingCeremonyEventRecvRejectToInitiator:
		m.InitiatorPeerVerdict = "reject"
		if m.OnChange != nil {
			m.OnChange("initiator_peer_verdict")
		}
		m.State = PairingCeremonyInitiatorRejected
		return nil, nil
	case m.State == PairingCeremonyInitiatorConnectingRelay && ev == PairingCeremonyEventAbort:
		m.State = PairingCeremonyInitiatorAborted
		return nil, nil
	case m.State == PairingCeremonyInitiatorAwaitingMessage2 && ev == PairingCeremonyEventAbort:
		m.State = PairingCeremonyInitiatorAborted
		return nil, nil
	case m.State == PairingCeremonyInitiatorAwaitingUserVerdict && ev == PairingCeremonyEventAbort:
		m.State = PairingCeremonyInitiatorAborted
		return nil, nil
	case m.State == PairingCeremonyInitiatorAwaitingPeerVerdict && ev == PairingCeremonyEventAbort:
		m.State = PairingCeremonyInitiatorAborted
		return nil, nil
	}
	return nil, nil
}
