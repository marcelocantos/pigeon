// Code generated from pairingceremony.yaml by machgen. DO NOT EDIT.

// Package pairingceremony holds the PairingCeremony machines.
package pairingceremony

import (
	"strconv"
	"strings"
)

type LogLevel uint8

const (
	LogDebug LogLevel = iota
	LogInfo
	LogWarn
	LogError
)

func traceHex(s string) string {
	const digits = "0123456789abcdef"
	var b strings.Builder
	for _, c := range []byte(s) {
		b.WriteByte(digits[c>>4])
		b.WriteByte(digits[c&15])
	}
	return b.String()
}
func traceBool(r *strings.Builder, v bool) {
	if v {
		r.WriteString("TRUE")
	} else {
		r.WriteString("FALSE")
	}
}

var _ = strconv.Quote

// Sym is a value compared only for equality.
type Sym uint8

const (
	SymPsk Sym = iota
	SymPairingSecret
	SymIsTrue
	SymAccept
	SymReject
	SymResponderStatic
	SymNone
	SymIsFalse
)

func (x Sym) String() string {
	names := [...]string{"psk", "pairing_secret", "is_true", "accept", "reject", "responder_static", "none", "is_false"}
	if int(x) < len(names) {
		return names[x]
	}
	return "?"
}

// MsgType says which message a record is.
type MsgType uint8

const (
	MsgNone              MsgType = iota
	MsgMessage1                  // Initiator to Responder: Noise message 1 "-> e, es, s, ss" whose payload is the relay's admission challenge R: initiator ephemeral (cleartext), encrypted initiator static key and encrypted R; exactly 128 bytes
	MsgMessage2                  // Responder to Initiator: Noise message 2 "<- e, ee, se, psk": responder ephemeral (cleartext) and the encrypted 32-byte pairing secret; exactly 80 bytes
	MsgConfirm                   // Initiator to Responder: confirm record: the first primary-stream record from the initiator, data type, empty plaintext; exactly 17 bytes (section 7)
	MsgAcceptToInitiator         // Responder to Initiator: verdict record 0x01 (accept): the responder's first primary-stream record (counter 0)
	MsgRejectToInitiator         // Responder to Initiator: verdict record 0x00 (reject): the responder's first primary-stream record (counter 0)
	MsgAcceptToResponder         // Initiator to Responder: verdict record 0x01 (accept): the initiator's second primary-stream record (counter 1)
	MsgRejectToResponder         // Initiator to Responder: verdict record 0x00 (reject): the initiator's second primary-stream record (counter 1)
)

func (x MsgType) String() string {
	names := [...]string{"none", "message1", "message2", "confirm", "accept_to_initiator", "reject_to_initiator", "accept_to_responder", "reject_to_responder"}
	if int(x) < len(names) {
		return names[x]
	}
	return "?"
}

// Msg is a message: one record with every field any message has. The
// fields a message does not define, or that its version does not carry,
// are zero.
type Msg struct {
	Type MsgType
}

func (m Msg) trace(r *strings.Builder) {
	r.WriteString(`[type |-> "` + m.Type.String() + `"`)
	r.WriteString("]")
}

// ── Responder ──

type ResponderState uint8

const (
	ResponderIdle ResponderState = iota
	ResponderRegisteringRelay
	ResponderWaitingForMessage1
	ResponderAwaitingConfirm
	ResponderAwaitingUserVerdict
	ResponderAwaitingPeerVerdict
	ResponderRejected
	ResponderPaired
	ResponderAborted
)

func (x ResponderState) String() string {
	names := [...]string{"Idle", "RegisteringRelay", "WaitingForMessage1", "AwaitingConfirm", "AwaitingUserVerdict", "AwaitingPeerVerdict", "Rejected", "Paired", "Aborted"}
	if int(x) < len(names) {
		return names[x]
	}
	return "?"
}

const ResponderInitialState = ResponderIdle

type ResponderEvent uint8

const (
	ResponderEvPairBegin             ResponderEvent = iota // pair_begin
	ResponderEvRelayRegistered                             // relay_registered
	ResponderEvUserAccept                                  // user_accept
	ResponderEvUserReject                                  // user_reject
	ResponderEvAbort                                       // abort
	ResponderEvRecvMessage1                                // Noise message 1 "-> e, es, s, ss" whose payload is the relay's admission challenge R: initiator ephemeral (cleartext), encrypted initiator static key and encrypted R; exactly 128 bytes
	ResponderEvRecvConfirm                                 // confirm record: the first primary-stream record from the initiator, data type, empty plaintext; exactly 17 bytes (section 7)
	ResponderEvRecvAcceptToResponder                       // verdict record 0x01 (accept): the initiator's second primary-stream record (counter 1)
	ResponderEvRecvRejectToResponder                       // verdict record 0x00 (reject): the initiator's second primary-stream record (counter 1)
)

func (x ResponderEvent) String() string {
	names := [...]string{"pair_begin", "relay_registered", "user_accept", "user_reject", "abort", "recv_message1", "recv_confirm", "recv_accept_to_responder", "recv_reject_to_responder"}
	if int(x) < len(names) {
		return names[x]
	}
	return "?"
}

// ResponderTransition says which transition a step took. None means the event
// had no transition and was dropped.
type ResponderTransition uint8

const (
	ResponderTrNone ResponderTransition = iota
	ResponderTrIdlePairBegin
	ResponderTrRegisteringRelayRelayRegistered
	ResponderTrWaitingForMessage1RecvMessage1
	ResponderTrAwaitingConfirmRecvConfirm
	ResponderTrAwaitingUserVerdictUserAccept
	ResponderTrAwaitingUserVerdictUserReject
	ResponderTrAwaitingPeerVerdictRecvAcceptToResponder
	ResponderTrAwaitingPeerVerdictRecvRejectToResponder
	ResponderTrRegisteringRelayAbort
	ResponderTrWaitingForMessage1Abort
	ResponderTrAwaitingConfirmAbort
	ResponderTrAwaitingUserVerdictAbort
	ResponderTrAwaitingPeerVerdictAbort
)

func (x ResponderTransition) String() string {
	names := [...]string{"none", "idle_pair_begin", "registering_relay_relay_registered", "waiting_for_message1_recv_message1", "awaiting_confirm_recv_confirm", "awaiting_user_verdict_user_accept", "awaiting_user_verdict_user_reject", "awaiting_peer_verdict_recv_accept_to_responder", "awaiting_peer_verdict_recv_reject_to_responder", "registering_relay_abort", "waiting_for_message1_abort", "awaiting_confirm_abort", "awaiting_user_verdict_abort", "awaiting_peer_verdict_abort"}
	if int(x) < len(names) {
		return names[x]
	}
	return "?"
}

// ResponderVars are the Responder machine's variables.
type ResponderVars struct {
	// one-time psk the responder minted into the token
	ResponderTokenPsk Sym
	// has a confirm record verified (consuming the psk)?
	ResponderPskConsumed Sym
	// pairing secret the responder sent in message 2
	ResponderSecret Sym
	// the responder user's verdict
	ResponderVerdict Sym
	// the initiator's verdict as the responder received it
	ResponderPeerVerdict Sym
}

func ResponderInitialVars() ResponderVars {
	return ResponderVars{
		ResponderTokenPsk:    SymNone,
		ResponderPskConsumed: SymIsFalse,
		ResponderSecret:      SymNone,
		ResponderVerdict:     SymNone,
		ResponderPeerVerdict: SymNone,
	}
}

// ResponderInput is the facts about an event that the machine's guards read.
type ResponderInput struct {
}

type ResponderCmdKind uint8

const (
	ResponderCmdRegisterRelay ResponderCmdKind = iota // register_relay
	ResponderCmdMintToken                             // mint_token
	ResponderCmdWriteMessage2                         // write_message2
	ResponderCmdVerifyConfirm                         // verify_confirm
	ResponderCmdStoreRecord                           // store_record
)

func (x ResponderCmdKind) String() string {
	names := [...]string{"register_relay", "mint_token", "write_message2", "verify_confirm", "store_record"}
	if int(x) < len(names) {
		return names[x]
	}
	return "?"
}

// ResponderCmd is a command the executor must carry out after a step.
type ResponderCmd struct {
	Kind ResponderCmdKind
}

// ResponderStep is the result of one step: where the machine goes and what the
// executor must do.
type ResponderStep struct {
	Next       ResponderState
	Vars       ResponderVars
	Transition ResponderTransition
	Cmds       []ResponderCmd
	Sends      []Msg
	Logged     bool
	LogLevel   LogLevel
	Log        string
}

// ResponderFx supplies the effects and externs the definition names.
type ResponderFx interface {
}

// ResponderStepOf is one step of the Responder machine. Everything but the effects and
// externs is decided here.
func ResponderStepOf(state ResponderState, v ResponderVars, event ResponderEvent, msg ResponderInput, fx ResponderFx) ResponderStep {
	step := ResponderStep{Next: state, Vars: v}
	switch event {
	case ResponderEvPairBegin:
		if state == ResponderIdle {
			step.Transition = ResponderTrIdlePairBegin
			step.Next = ResponderRegisteringRelay
			step.Cmds = append(step.Cmds, ResponderCmd{Kind: ResponderCmdRegisterRelay})
			return step
		}
	case ResponderEvRelayRegistered:
		if state == ResponderRegisteringRelay {
			step.Transition = ResponderTrRegisteringRelayRelayRegistered
			step.Next = ResponderWaitingForMessage1
			step.Vars.ResponderTokenPsk = SymPsk
			step.Cmds = append(step.Cmds, ResponderCmd{Kind: ResponderCmdMintToken})
			return step
		}
	case ResponderEvUserAccept:
		if state == ResponderAwaitingUserVerdict {
			step.Transition = ResponderTrAwaitingUserVerdictUserAccept
			step.Next = ResponderAwaitingPeerVerdict
			step.Vars.ResponderVerdict = SymAccept
			step.Sends = append(step.Sends, Msg{Type: MsgAcceptToInitiator})
			return step
		}
	case ResponderEvUserReject:
		if state == ResponderAwaitingUserVerdict {
			step.Transition = ResponderTrAwaitingUserVerdictUserReject
			step.Next = ResponderRejected
			step.Vars.ResponderVerdict = SymReject
			step.Sends = append(step.Sends, Msg{Type: MsgRejectToInitiator})
			return step
		}
	case ResponderEvAbort:
		if state == ResponderRegisteringRelay {
			step.Transition = ResponderTrRegisteringRelayAbort
			step.Next = ResponderAborted
			return step
		}
		if state == ResponderWaitingForMessage1 {
			step.Transition = ResponderTrWaitingForMessage1Abort
			step.Next = ResponderAborted
			return step
		}
		if state == ResponderAwaitingConfirm {
			step.Transition = ResponderTrAwaitingConfirmAbort
			step.Next = ResponderAborted
			return step
		}
		if state == ResponderAwaitingUserVerdict {
			step.Transition = ResponderTrAwaitingUserVerdictAbort
			step.Next = ResponderAborted
			return step
		}
		if state == ResponderAwaitingPeerVerdict {
			step.Transition = ResponderTrAwaitingPeerVerdictAbort
			step.Next = ResponderAborted
			return step
		}
	case ResponderEvRecvMessage1:
		if state == ResponderWaitingForMessage1 {
			step.Transition = ResponderTrWaitingForMessage1RecvMessage1
			step.Next = ResponderAwaitingConfirm
			step.Vars.ResponderSecret = SymPairingSecret
			step.Cmds = append(step.Cmds, ResponderCmd{Kind: ResponderCmdWriteMessage2})
			step.Sends = append(step.Sends, Msg{Type: MsgMessage2})
			return step
		}
	case ResponderEvRecvConfirm:
		if state == ResponderAwaitingConfirm {
			step.Transition = ResponderTrAwaitingConfirmRecvConfirm
			step.Next = ResponderAwaitingUserVerdict
			step.Vars.ResponderPskConsumed = SymIsTrue
			step.Cmds = append(step.Cmds, ResponderCmd{Kind: ResponderCmdVerifyConfirm})
			return step
		}
	case ResponderEvRecvAcceptToResponder:
		if state == ResponderAwaitingPeerVerdict {
			step.Transition = ResponderTrAwaitingPeerVerdictRecvAcceptToResponder
			step.Next = ResponderPaired
			step.Vars.ResponderPeerVerdict = SymAccept
			step.Cmds = append(step.Cmds, ResponderCmd{Kind: ResponderCmdStoreRecord})
			return step
		}
	case ResponderEvRecvRejectToResponder:
		if state == ResponderAwaitingPeerVerdict {
			step.Transition = ResponderTrAwaitingPeerVerdictRecvRejectToResponder
			step.Next = ResponderRejected
			step.Vars.ResponderPeerVerdict = SymReject
			return step
		}
	}
	return step
}

// ResponderTraced is an Fx for a recorded step: it passes every call through
// and keeps what it returned. An effect the step did not consult stays
// "-", an extern zero.
type ResponderTraced struct {
	Fx         ResponderFx
	Ran, Calls []string
}

func traceResponderVars(r *strings.Builder, v ResponderVars) {
	r.WriteString("[")
	r.WriteString("responder_token_psk |-> ")
	r.WriteString(strconv.Quote(v.ResponderTokenPsk.String()))
	r.WriteString(", responder_psk_consumed |-> ")
	r.WriteString(strconv.Quote(v.ResponderPskConsumed.String()))
	r.WriteString(", responder_secret |-> ")
	r.WriteString(strconv.Quote(v.ResponderSecret.String()))
	r.WriteString(", responder_verdict |-> ")
	r.WriteString(strconv.Quote(v.ResponderVerdict.String()))
	r.WriteString(", responder_peer_verdict |-> ")
	r.WriteString(strconv.Quote(v.ResponderPeerVerdict.String()))
	r.WriteString("]")
}

// ResponderTraceRecord is one step as a TLA+ record: what went in, what the
// effects and externs returned, and what came out.
func ResponderTraceRecord(state ResponderState, v ResponderVars, event ResponderEvent, msg ResponderInput, fx *ResponderTraced, step ResponderStep) string {
	r := &strings.Builder{}
	r.WriteString(`[state |-> "` + state.String() + `", v |-> `)
	traceResponderVars(r, v)
	r.WriteString(`, event |-> "` + event.String() + `", msg |-> [`)
	_ = msg
	r.WriteString(`key \in {} |-> key`)
	r.WriteString("], fx |-> [")
	_ = fx
	r.WriteString(`key \in {} |-> key`)
	r.WriteString(`], next |-> "` + step.Next.String() + `", vars |-> `)
	traceResponderVars(r, step.Vars)
	r.WriteString(", cmds |-> <<")
	for i, c := range step.Cmds {
		if i > 0 {
			r.WriteString(", ")
		}
		r.WriteString(strconv.Quote(c.Kind.String()))
	}
	r.WriteString(">>, sends |-> <<")
	for i, s := range step.Sends {
		if i > 0 {
			r.WriteString(", ")
		}
		s.trace(r)
	}

	r.WriteString(">>, ran |-> <<" + strings.Join(fx.Ran, ", ") + ">>, calls |-> <<" + strings.Join(fx.Calls, ", ") + ">>, args |-> <<")
	var args []string

	r.WriteString(strings.Join(args, ", ") + ">>, log |-> <<")
	if step.Logged {
		r.WriteString(strconv.Itoa(int(step.LogLevel)) + ", " + strconv.Quote(traceHex(step.Log)))
	}
	r.WriteString(`>>, transition |-> "` + step.Transition.String() + `"]`)
	return r.String()
}

// ResponderFromMessage gives the event and facts a received message is to the
// Responder machine. It is false for a message that is not sent to it.
func ResponderFromMessage(m Msg) (ResponderEvent, ResponderInput, bool) {
	var in ResponderInput
	switch m.Type {
	case MsgMessage1:
		return ResponderEvRecvMessage1, in, true
	case MsgConfirm:
		return ResponderEvRecvConfirm, in, true
	case MsgAcceptToResponder:
		return ResponderEvRecvAcceptToResponder, in, true
	case MsgRejectToResponder:
		return ResponderEvRecvRejectToResponder, in, true
	}
	return 0, in, false
}

// ── Initiator ──

type InitiatorState uint8

const (
	InitiatorIdle InitiatorState = iota
	InitiatorConnectingRelay
	InitiatorAborted
	InitiatorAwaitingMessage2
	InitiatorAwaitingUserVerdict
	InitiatorAwaitingPeerVerdict
	InitiatorRejected
	InitiatorPaired
)

func (x InitiatorState) String() string {
	names := [...]string{"Idle", "ConnectingRelay", "Aborted", "AwaitingMessage2", "AwaitingUserVerdict", "AwaitingPeerVerdict", "Rejected", "Paired"}
	if int(x) < len(names) {
		return names[x]
	}
	return "?"
}

const InitiatorInitialState = InitiatorIdle

type InitiatorEvent uint8

const (
	InitiatorEvTokenAccepted         InitiatorEvent = iota // token_accepted
	InitiatorEvAbort                                       // abort
	InitiatorEvRelayConnected                              // relay_connected
	InitiatorEvUserAccept                                  // user_accept
	InitiatorEvUserReject                                  // user_reject
	InitiatorEvRecvMessage2                                // Noise message 2 "<- e, ee, se, psk": responder ephemeral (cleartext) and the encrypted 32-byte pairing secret; exactly 80 bytes
	InitiatorEvRecvAcceptToInitiator                       // verdict record 0x01 (accept): the responder's first primary-stream record (counter 0)
	InitiatorEvRecvRejectToInitiator                       // verdict record 0x00 (reject): the responder's first primary-stream record (counter 0)
)

func (x InitiatorEvent) String() string {
	names := [...]string{"token_accepted", "abort", "relay_connected", "user_accept", "user_reject", "recv_message2", "recv_accept_to_initiator", "recv_reject_to_initiator"}
	if int(x) < len(names) {
		return names[x]
	}
	return "?"
}

// InitiatorTransition says which transition a step took. None means the event
// had no transition and was dropped.
type InitiatorTransition uint8

const (
	InitiatorTrNone InitiatorTransition = iota
	InitiatorTrIdleTokenAccepted
	InitiatorTrIdleAbort
	InitiatorTrConnectingRelayRelayConnected
	InitiatorTrAwaitingMessage2RecvMessage2
	InitiatorTrAwaitingUserVerdictUserAccept
	InitiatorTrAwaitingUserVerdictUserReject
	InitiatorTrAwaitingPeerVerdictRecvAcceptToInitiator
	InitiatorTrAwaitingPeerVerdictRecvRejectToInitiator
	InitiatorTrConnectingRelayAbort
	InitiatorTrAwaitingMessage2Abort
	InitiatorTrAwaitingUserVerdictAbort
	InitiatorTrAwaitingPeerVerdictAbort
)

func (x InitiatorTransition) String() string {
	names := [...]string{"none", "idle_token_accepted", "idle_abort", "connecting_relay_relay_connected", "awaiting_message2_recv_message2", "awaiting_user_verdict_user_accept", "awaiting_user_verdict_user_reject", "awaiting_peer_verdict_recv_accept_to_initiator", "awaiting_peer_verdict_recv_reject_to_initiator", "connecting_relay_abort", "awaiting_message2_abort", "awaiting_user_verdict_abort", "awaiting_peer_verdict_abort"}
	if int(x) < len(names) {
		return names[x]
	}
	return "?"
}

// InitiatorVars are the Initiator machine's variables.
type InitiatorVars struct {
	// responder static key from the token
	InitiatorTokenStatic Sym
	// psk from the token
	InitiatorTokenPsk Sym
	// the initiator user's verdict
	InitiatorVerdict Sym
	// the responder's verdict as the initiator received it
	InitiatorPeerVerdict Sym
}

func InitiatorInitialVars() InitiatorVars {
	return InitiatorVars{
		InitiatorTokenStatic: SymNone,
		InitiatorTokenPsk:    SymNone,
		InitiatorVerdict:     SymNone,
		InitiatorPeerVerdict: SymNone,
	}
}

// InitiatorInput is the facts about an event that the machine's guards read.
type InitiatorInput struct {
}

type InitiatorCmdKind uint8

const (
	InitiatorCmdDecodeToken   InitiatorCmdKind = iota // decode_token
	InitiatorCmdWriteMessage1                         // write_message1
	InitiatorCmdReadMessage2                          // read_message2
	InitiatorCmdStoreRecord                           // store_record
)

func (x InitiatorCmdKind) String() string {
	names := [...]string{"decode_token", "write_message1", "read_message2", "store_record"}
	if int(x) < len(names) {
		return names[x]
	}
	return "?"
}

// InitiatorCmd is a command the executor must carry out after a step.
type InitiatorCmd struct {
	Kind InitiatorCmdKind
}

// InitiatorStep is the result of one step: where the machine goes and what the
// executor must do.
type InitiatorStep struct {
	Next       InitiatorState
	Vars       InitiatorVars
	Transition InitiatorTransition
	Cmds       []InitiatorCmd
	Sends      []Msg
	Logged     bool
	LogLevel   LogLevel
	Log        string
}

// InitiatorFx supplies the effects and externs the definition names.
type InitiatorFx interface {
}

// InitiatorStepOf is one step of the Initiator machine. Everything but the effects and
// externs is decided here.
func InitiatorStepOf(state InitiatorState, v InitiatorVars, event InitiatorEvent, msg InitiatorInput, fx InitiatorFx) InitiatorStep {
	step := InitiatorStep{Next: state, Vars: v}
	switch event {
	case InitiatorEvTokenAccepted:
		if state == InitiatorIdle {
			step.Transition = InitiatorTrIdleTokenAccepted
			step.Next = InitiatorConnectingRelay
			step.Vars.InitiatorTokenStatic = SymResponderStatic
			step.Vars.InitiatorTokenPsk = SymPsk
			step.Cmds = append(step.Cmds, InitiatorCmd{Kind: InitiatorCmdDecodeToken})
			return step
		}
	case InitiatorEvAbort:
		if state == InitiatorIdle {
			step.Transition = InitiatorTrIdleAbort
			step.Next = InitiatorAborted
			return step
		}
		if state == InitiatorConnectingRelay {
			step.Transition = InitiatorTrConnectingRelayAbort
			step.Next = InitiatorAborted
			return step
		}
		if state == InitiatorAwaitingMessage2 {
			step.Transition = InitiatorTrAwaitingMessage2Abort
			step.Next = InitiatorAborted
			return step
		}
		if state == InitiatorAwaitingUserVerdict {
			step.Transition = InitiatorTrAwaitingUserVerdictAbort
			step.Next = InitiatorAborted
			return step
		}
		if state == InitiatorAwaitingPeerVerdict {
			step.Transition = InitiatorTrAwaitingPeerVerdictAbort
			step.Next = InitiatorAborted
			return step
		}
	case InitiatorEvRelayConnected:
		if state == InitiatorConnectingRelay {
			step.Transition = InitiatorTrConnectingRelayRelayConnected
			step.Next = InitiatorAwaitingMessage2
			step.Cmds = append(step.Cmds, InitiatorCmd{Kind: InitiatorCmdWriteMessage1})
			step.Sends = append(step.Sends, Msg{Type: MsgMessage1})
			return step
		}
	case InitiatorEvUserAccept:
		if state == InitiatorAwaitingUserVerdict {
			step.Transition = InitiatorTrAwaitingUserVerdictUserAccept
			step.Next = InitiatorAwaitingPeerVerdict
			step.Vars.InitiatorVerdict = SymAccept
			step.Sends = append(step.Sends, Msg{Type: MsgAcceptToResponder})
			return step
		}
	case InitiatorEvUserReject:
		if state == InitiatorAwaitingUserVerdict {
			step.Transition = InitiatorTrAwaitingUserVerdictUserReject
			step.Next = InitiatorRejected
			step.Vars.InitiatorVerdict = SymReject
			step.Sends = append(step.Sends, Msg{Type: MsgRejectToResponder})
			return step
		}
	case InitiatorEvRecvMessage2:
		if state == InitiatorAwaitingMessage2 {
			step.Transition = InitiatorTrAwaitingMessage2RecvMessage2
			step.Next = InitiatorAwaitingUserVerdict
			step.Cmds = append(step.Cmds, InitiatorCmd{Kind: InitiatorCmdReadMessage2})
			step.Sends = append(step.Sends, Msg{Type: MsgConfirm})
			return step
		}
	case InitiatorEvRecvAcceptToInitiator:
		if state == InitiatorAwaitingPeerVerdict {
			step.Transition = InitiatorTrAwaitingPeerVerdictRecvAcceptToInitiator
			step.Next = InitiatorPaired
			step.Vars.InitiatorPeerVerdict = SymAccept
			step.Cmds = append(step.Cmds, InitiatorCmd{Kind: InitiatorCmdStoreRecord})
			return step
		}
	case InitiatorEvRecvRejectToInitiator:
		if state == InitiatorAwaitingPeerVerdict {
			step.Transition = InitiatorTrAwaitingPeerVerdictRecvRejectToInitiator
			step.Next = InitiatorRejected
			step.Vars.InitiatorPeerVerdict = SymReject
			return step
		}
	}
	return step
}

// InitiatorTraced is an Fx for a recorded step: it passes every call through
// and keeps what it returned. An effect the step did not consult stays
// "-", an extern zero.
type InitiatorTraced struct {
	Fx         InitiatorFx
	Ran, Calls []string
}

func traceInitiatorVars(r *strings.Builder, v InitiatorVars) {
	r.WriteString("[")
	r.WriteString("initiator_token_static |-> ")
	r.WriteString(strconv.Quote(v.InitiatorTokenStatic.String()))
	r.WriteString(", initiator_token_psk |-> ")
	r.WriteString(strconv.Quote(v.InitiatorTokenPsk.String()))
	r.WriteString(", initiator_verdict |-> ")
	r.WriteString(strconv.Quote(v.InitiatorVerdict.String()))
	r.WriteString(", initiator_peer_verdict |-> ")
	r.WriteString(strconv.Quote(v.InitiatorPeerVerdict.String()))
	r.WriteString("]")
}

// InitiatorTraceRecord is one step as a TLA+ record: what went in, what the
// effects and externs returned, and what came out.
func InitiatorTraceRecord(state InitiatorState, v InitiatorVars, event InitiatorEvent, msg InitiatorInput, fx *InitiatorTraced, step InitiatorStep) string {
	r := &strings.Builder{}
	r.WriteString(`[state |-> "` + state.String() + `", v |-> `)
	traceInitiatorVars(r, v)
	r.WriteString(`, event |-> "` + event.String() + `", msg |-> [`)
	_ = msg
	r.WriteString(`key \in {} |-> key`)
	r.WriteString("], fx |-> [")
	_ = fx
	r.WriteString(`key \in {} |-> key`)
	r.WriteString(`], next |-> "` + step.Next.String() + `", vars |-> `)
	traceInitiatorVars(r, step.Vars)
	r.WriteString(", cmds |-> <<")
	for i, c := range step.Cmds {
		if i > 0 {
			r.WriteString(", ")
		}
		r.WriteString(strconv.Quote(c.Kind.String()))
	}
	r.WriteString(">>, sends |-> <<")
	for i, s := range step.Sends {
		if i > 0 {
			r.WriteString(", ")
		}
		s.trace(r)
	}

	r.WriteString(">>, ran |-> <<" + strings.Join(fx.Ran, ", ") + ">>, calls |-> <<" + strings.Join(fx.Calls, ", ") + ">>, args |-> <<")
	var args []string

	r.WriteString(strings.Join(args, ", ") + ">>, log |-> <<")
	if step.Logged {
		r.WriteString(strconv.Itoa(int(step.LogLevel)) + ", " + strconv.Quote(traceHex(step.Log)))
	}
	r.WriteString(`>>, transition |-> "` + step.Transition.String() + `"]`)
	return r.String()
}

// InitiatorFromMessage gives the event and facts a received message is to the
// Initiator machine. It is false for a message that is not sent to it.
func InitiatorFromMessage(m Msg) (InitiatorEvent, InitiatorInput, bool) {
	var in InitiatorInput
	switch m.Type {
	case MsgMessage2:
		return InitiatorEvRecvMessage2, in, true
	case MsgAcceptToInitiator:
		return InitiatorEvRecvAcceptToInitiator, in, true
	case MsgRejectToInitiator:
		return InitiatorEvRecvRejectToInitiator, in, true
	}
	return 0, in, false
}
