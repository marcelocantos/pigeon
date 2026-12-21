// Code generated from pathswitch.yaml by machgen. DO NOT EDIT.

// Package pathswitch holds the PathSwitch machines.
package pathswitch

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

func add_int(a, b int32) int32 {
	const lo = -2147483648
	const hi = 2147483647
	if b > 0 && a > hi-b {
		return hi
	}
	if b < 0 && a < lo-b {
		return lo
	}
	return a + b
}

// Sym is a value compared only for equality.
type Sym uint8

const (
	SymLan Sym = iota
	SymReady
	SymRelay
	SymNone
	SymPending
	SymActive
	SymIdle
)

func (x Sym) String() string {
	names := [...]string{"lan", "ready", "relay", "none", "pending", "active", "idle"}
	if int(x) < len(names) {
		return names[x]
	}
	return "?"
}

// MsgType says which message a record is.
type MsgType uint8

const (
	MsgNone         MsgType = iota
	MsgLanOffer             // Backend to Client: LAN address + challenge + cert hash (sent via relay)
	MsgLanVerify            // Client to Backend: challenge response + instance ID (sent via LAN)
	MsgLanConfirm           // Backend to Client: LAN verified, path is live (sent via LAN)
	MsgPathPing             // Backend to Client: health check on active direct path
	MsgPathPong             // Client to Backend: health check response
	MsgRelayResume          // Client to Relay: client reconnects relay stream after direct path failure
	MsgRelayResumed         // Relay to Client: relay confirms stream is re-bridged
)

func (x MsgType) String() string {
	names := [...]string{"none", "lan_offer", "lan_verify", "lan_confirm", "path_ping", "path_pong", "relay_resume", "relay_resumed"}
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

// ── Backend ──

type BackendState uint8

const (
	BackendRelayConnected BackendState = iota
	BackendLANOffered
	BackendLANActive
	BackendRelayBackoff
	BackendLANDegraded
)

func (x BackendState) String() string {
	names := [...]string{"RelayConnected", "LANOffered", "LANActive", "RelayBackoff", "LANDegraded"}
	if int(x) < len(names) {
		return names[x]
	}
	return "?"
}

const BackendInitialState = BackendRelayConnected

type BackendEvent uint8

const (
	BackendEvLanServerReady   BackendEvent = iota // lan_server_ready
	BackendEvOfferTimeout                         // offer_timeout
	BackendEvPingTick                             // ping_tick
	BackendEvPingTimeout                          // ping_timeout
	BackendEvBackoffExpired                       // backoff_expired
	BackendEvLanServerChanged                     // lan_server_changed
	BackendEvReadvertiseTick                      // readvertise_tick
	BackendEvRecvLanVerify                        // challenge response + instance ID (sent via LAN)
	BackendEvRecvPathPong                         // health check response
)

func (x BackendEvent) String() string {
	names := [...]string{"lan_server_ready", "offer_timeout", "ping_tick", "ping_timeout", "backoff_expired", "lan_server_changed", "readvertise_tick", "recv_lan_verify", "recv_path_pong"}
	if int(x) < len(names) {
		return names[x]
	}
	return "?"
}

// BackendTransition says which transition a step took. None means the event
// had no transition and was dropped.
type BackendTransition uint8

const (
	BackendTrNone BackendTransition = iota
	BackendTrRelayConnectedLanServerReady
	BackendTrLanofferedRecvLanVerifyChallengeValid
	BackendTrLanofferedRecvLanVerifyChallengeInvalid
	BackendTrLanofferedOfferTimeout
	BackendTrLanactivePingTick
	BackendTrLanactivePingTimeout
	BackendTrLandegradedPingTick
	BackendTrLandegradedRecvPathPong
	BackendTrLandegradedPingTimeoutUnderMaxFailures
	BackendTrLandegradedPingTimeoutAtMaxFailures
	BackendTrRelayBackoffBackoffExpired
	BackendTrRelayBackoffLanServerChanged
	BackendTrRelayConnectedReadvertiseTickLanServerAvailable
)

func (x BackendTransition) String() string {
	names := [...]string{"none", "relay_connected_lan_server_ready", "lanoffered_recv_lan_verify_challenge_valid", "lanoffered_recv_lan_verify_challenge_invalid", "lanoffered_offer_timeout", "lanactive_ping_tick", "lanactive_ping_timeout", "landegraded_ping_tick", "landegraded_recv_path_pong", "landegraded_ping_timeout_under_max_failures", "landegraded_ping_timeout_at_max_failures", "relay_backoff_backoff_expired", "relay_backoff_lan_server_changed", "relay_connected_readvertise_tick_lan_server_available"}
	if int(x) < len(names) {
		return names[x]
	}
	return "?"
}

// BackendVars are the Backend machine's variables.
type BackendVars struct {
	// consecutive failed pings on the direct path
	PingFailures int32
	// current exponential backoff level (0 = no backoff)
	BackoffLevel int32
	// backend: "relay" or "lan", which path carries application traffic
	BActivePath Sym
	// backend: which path the datagram dispatcher reads from ("relay", "lan")
	BDispatcherPath Sym
	// which path the backend health monitor pings ("lan", "none")
	MonitorTarget Sym
	// backend LANReady notification state ("pending" = not yet, "ready" =
	// closed/signalled)
	BLanSignal Sym
}

func BackendInitialVars() BackendVars {
	return BackendVars{
		PingFailures:    0,
		BackoffLevel:    0,
		BActivePath:     SymRelay,
		BDispatcherPath: SymRelay,
		MonitorTarget:   SymNone,
		BLanSignal:      SymPending,
	}
}

// BackendInput is the facts about an event that the machine's guards read.
type BackendInput struct {
	ChallengeValid     bool // guard challenge_valid: offer_challenge = challenge_bytes
	ChallengeInvalid   bool // guard challenge_invalid: offer_challenge /= challenge_bytes
	LanServerAvailable bool // guard lan_server_available: lan_server_addr /= "none"
}

type BackendCmdKind uint8

const (
	BackendCmdActivateLan     BackendCmdKind = iota // activate_lan
	BackendCmdResetFailures                         // reset_failures
	BackendCmdFallbackToRelay                       // fallback_to_relay
)

func (x BackendCmdKind) String() string {
	names := [...]string{"activate_lan", "reset_failures", "fallback_to_relay"}
	if int(x) < len(names) {
		return names[x]
	}
	return "?"
}

// BackendCmd is a command the executor must carry out after a step.
type BackendCmd struct {
	Kind BackendCmdKind
}

// BackendStep is the result of one step: where the machine goes and what the
// executor must do.
type BackendStep struct {
	Next       BackendState
	Vars       BackendVars
	Transition BackendTransition
	Cmds       []BackendCmd
	Sends      []Msg
	Logged     bool
	LogLevel   LogLevel
	Log        string
}

// BackendFx supplies the effects and externs the definition names.
type BackendFx interface {
}

// BackendStepOf is one step of the Backend machine. Everything but the effects and
// externs is decided here.
func BackendStepOf(state BackendState, v BackendVars, event BackendEvent, msg BackendInput, fx BackendFx) BackendStep {
	step := BackendStep{Next: state, Vars: v}
	switch event {
	case BackendEvLanServerReady:
		if state == BackendRelayConnected {
			step.Transition = BackendTrRelayConnectedLanServerReady
			step.Next = BackendLANOffered
			step.Sends = append(step.Sends, Msg{Type: MsgLanOffer})
			return step
		}
	case BackendEvOfferTimeout:
		if state == BackendLANOffered {
			step.Transition = BackendTrLanofferedOfferTimeout
			step.Next = BackendRelayBackoff
			step.Vars.BackoffLevel = func() int32 {
				if add_int(v.BackoffLevel, 1) < 5 {
					return add_int(v.BackoffLevel, 1)
				}
				return 5
			}()
			return step
		}
	case BackendEvPingTick:
		if state == BackendLANActive {
			step.Transition = BackendTrLanactivePingTick
			step.Next = BackendLANActive
			step.Sends = append(step.Sends, Msg{Type: MsgPathPing})
			return step
		}
		if state == BackendLANDegraded {
			step.Transition = BackendTrLandegradedPingTick
			step.Next = BackendLANDegraded
			step.Sends = append(step.Sends, Msg{Type: MsgPathPing})
			return step
		}
	case BackendEvPingTimeout:
		if state == BackendLANActive {
			step.Transition = BackendTrLanactivePingTimeout
			step.Next = BackendLANDegraded
			step.Vars.PingFailures = 1
			return step
		}
		if (state == BackendLANDegraded) && (add_int(v.PingFailures, 1) < 3) {
			step.Transition = BackendTrLandegradedPingTimeoutUnderMaxFailures
			step.Next = BackendLANDegraded
			step.Vars.PingFailures = add_int(v.PingFailures, 1)
			return step
		}
		if (state == BackendLANDegraded) && (add_int(v.PingFailures, 1) >= 3) {
			step.Transition = BackendTrLandegradedPingTimeoutAtMaxFailures
			step.Next = BackendRelayBackoff
			step.Vars.BackoffLevel = func() int32 {
				if add_int(v.BackoffLevel, 1) < 5 {
					return add_int(v.BackoffLevel, 1)
				}
				return 5
			}()
			step.Vars.BActivePath = SymRelay
			step.Vars.MonitorTarget = SymNone
			step.Vars.BDispatcherPath = SymRelay
			step.Vars.BLanSignal = SymPending
			step.Vars.PingFailures = 0
			step.Cmds = append(step.Cmds, BackendCmd{Kind: BackendCmdFallbackToRelay})
			return step
		}
	case BackendEvBackoffExpired:
		if state == BackendRelayBackoff {
			step.Transition = BackendTrRelayBackoffBackoffExpired
			step.Next = BackendLANOffered
			step.Sends = append(step.Sends, Msg{Type: MsgLanOffer})
			return step
		}
	case BackendEvLanServerChanged:
		if state == BackendRelayBackoff {
			step.Transition = BackendTrRelayBackoffLanServerChanged
			step.Next = BackendLANOffered
			step.Vars.BackoffLevel = 0
			step.Sends = append(step.Sends, Msg{Type: MsgLanOffer})
			return step
		}
	case BackendEvReadvertiseTick:
		if (state == BackendRelayConnected) && (msg.LanServerAvailable) {
			step.Transition = BackendTrRelayConnectedReadvertiseTickLanServerAvailable
			step.Next = BackendLANOffered
			step.Sends = append(step.Sends, Msg{Type: MsgLanOffer})
			return step
		}
	case BackendEvRecvLanVerify:
		if (state == BackendLANOffered) && (msg.ChallengeValid) {
			step.Transition = BackendTrLanofferedRecvLanVerifyChallengeValid
			step.Next = BackendLANActive
			step.Vars.PingFailures = 0
			step.Vars.BackoffLevel = 0
			step.Vars.BActivePath = SymLan
			step.Vars.MonitorTarget = SymLan
			step.Vars.BDispatcherPath = SymLan
			step.Vars.BLanSignal = SymReady
			step.Cmds = append(step.Cmds, BackendCmd{Kind: BackendCmdActivateLan})
			step.Sends = append(step.Sends, Msg{Type: MsgLanConfirm})
			return step
		}
		if (state == BackendLANOffered) && (msg.ChallengeInvalid) {
			step.Transition = BackendTrLanofferedRecvLanVerifyChallengeInvalid
			step.Next = BackendRelayConnected
			return step
		}
	case BackendEvRecvPathPong:
		if state == BackendLANDegraded {
			step.Transition = BackendTrLandegradedRecvPathPong
			step.Next = BackendLANActive
			step.Vars.PingFailures = 0
			step.Cmds = append(step.Cmds, BackendCmd{Kind: BackendCmdResetFailures})
			return step
		}
	}
	return step
}

// BackendTraced is an Fx for a recorded step: it passes every call through
// and keeps what it returned. An effect the step did not consult stays
// "-", an extern zero.
type BackendTraced struct {
	Fx         BackendFx
	Ran, Calls []string
}

func traceBackendVars(r *strings.Builder, v BackendVars) {
	r.WriteString("[")
	r.WriteString("ping_failures |-> ")
	r.WriteString(strconv.FormatInt(int64(v.PingFailures), 10))
	r.WriteString(", backoff_level |-> ")
	r.WriteString(strconv.FormatInt(int64(v.BackoffLevel), 10))
	r.WriteString(", b_active_path |-> ")
	r.WriteString(strconv.Quote(v.BActivePath.String()))
	r.WriteString(", b_dispatcher_path |-> ")
	r.WriteString(strconv.Quote(v.BDispatcherPath.String()))
	r.WriteString(", monitor_target |-> ")
	r.WriteString(strconv.Quote(v.MonitorTarget.String()))
	r.WriteString(", b_lan_signal |-> ")
	r.WriteString(strconv.Quote(v.BLanSignal.String()))
	r.WriteString("]")
}

// BackendTraceRecord is one step as a TLA+ record: what went in, what the
// effects and externs returned, and what came out.
func BackendTraceRecord(state BackendState, v BackendVars, event BackendEvent, msg BackendInput, fx *BackendTraced, step BackendStep) string {
	r := &strings.Builder{}
	r.WriteString(`[state |-> "` + state.String() + `", v |-> `)
	traceBackendVars(r, v)
	r.WriteString(`, event |-> "` + event.String() + `", msg |-> [`)
	r.WriteString("challenge_valid |-> ")
	traceBool(r, msg.ChallengeValid)
	r.WriteString(", challenge_invalid |-> ")
	traceBool(r, msg.ChallengeInvalid)
	r.WriteString(", lan_server_available |-> ")
	traceBool(r, msg.LanServerAvailable)
	r.WriteString("], fx |-> [")
	_ = fx
	r.WriteString(`key \in {} |-> key`)
	r.WriteString(`], next |-> "` + step.Next.String() + `", vars |-> `)
	traceBackendVars(r, step.Vars)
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

// BackendFromMessage gives the event and facts a received message is to the
// Backend machine. It is false for a message that is not sent to it.
func BackendFromMessage(m Msg) (BackendEvent, BackendInput, bool) {
	var in BackendInput
	switch m.Type {
	case MsgLanVerify:
		return BackendEvRecvLanVerify, in, true
	case MsgPathPong:
		return BackendEvRecvPathPong, in, true
	}
	return 0, in, false
}

// ── Client ──

type ClientState uint8

const (
	ClientRelayConnected ClientState = iota
	ClientLANConnecting
	ClientLANVerifying
	ClientLANActive
	ClientRelayFallback
)

func (x ClientState) String() string {
	names := [...]string{"RelayConnected", "LANConnecting", "LANVerifying", "LANActive", "RelayFallback"}
	if int(x) < len(names) {
		return names[x]
	}
	return "?"
}

const ClientInitialState = ClientRelayConnected

type ClientEvent uint8

const (
	ClientEvLanDialOk        ClientEvent = iota // lan_dial_ok
	ClientEvLanDialFailed                       // lan_dial_failed
	ClientEvVerifyTimeout                       // verify_timeout
	ClientEvLanError                            // lan_error
	ClientEvRelayOk                             // relay_ok
	ClientEvRecvLanOffer                        // LAN address + challenge + cert hash (sent via relay)
	ClientEvRecvLanConfirm                      // LAN verified, path is live (sent via LAN)
	ClientEvRecvPathPing                        // health check on active direct path
	ClientEvRecvRelayResumed                    // relay confirms stream is re-bridged
)

func (x ClientEvent) String() string {
	names := [...]string{"lan_dial_ok", "lan_dial_failed", "verify_timeout", "lan_error", "relay_ok", "recv_lan_offer", "recv_lan_confirm", "recv_path_ping", "recv_relay_resumed"}
	if int(x) < len(names) {
		return names[x]
	}
	return "?"
}

// ClientTransition says which transition a step took. None means the event
// had no transition and was dropped.
type ClientTransition uint8

const (
	ClientTrNone ClientTransition = iota
	ClientTrRelayConnectedRecvLanOfferLanEnabled
	ClientTrRelayConnectedRecvLanOfferLanDisabled
	ClientTrLanconnectingLanDialOk
	ClientTrLanconnectingLanDialFailed
	ClientTrLanverifyingRecvLanConfirm
	ClientTrLanverifyingVerifyTimeout
	ClientTrLanactiveRecvPathPing
	ClientTrLanactiveLanError
	ClientTrRelayFallbackRelayOk
	ClientTrLanactiveRecvLanOfferLanEnabled
)

func (x ClientTransition) String() string {
	names := [...]string{"none", "relay_connected_recv_lan_offer_lan_enabled", "relay_connected_recv_lan_offer_lan_disabled", "lanconnecting_lan_dial_ok", "lanconnecting_lan_dial_failed", "lanverifying_recv_lan_confirm", "lanverifying_verify_timeout", "lanactive_recv_path_ping", "lanactive_lan_error", "relay_fallback_relay_ok", "lanactive_recv_lan_offer_lan_enabled"}
	if int(x) < len(names) {
		return names[x]
	}
	return "?"
}

// ClientVars are the Client machine's variables.
type ClientVars struct {
	// client: "relay" or "lan", which path carries application traffic
	CActivePath Sym
	// client: which path the datagram dispatcher reads from ("relay", "lan")
	CDispatcherPath Sym
	// client LANReady notification state ("pending" = not yet, "ready" =
	// closed/signalled)
	CLanSignal Sym
}

func ClientInitialVars() ClientVars {
	return ClientVars{
		CActivePath:     SymRelay,
		CDispatcherPath: SymRelay,
		CLanSignal:      SymPending,
	}
}

// ClientInput is the facts about an event that the machine's guards read.
type ClientInput struct {
	LanEnabled  bool // guard lan_enabled: TRUE
	LanDisabled bool // guard lan_disabled: FALSE
}

type ClientCmdKind uint8

const (
	ClientCmdDialLan         ClientCmdKind = iota // dial_lan
	ClientCmdActivateLan                          // activate_lan
	ClientCmdFallbackToRelay                      // fallback_to_relay
)

func (x ClientCmdKind) String() string {
	names := [...]string{"dial_lan", "activate_lan", "fallback_to_relay"}
	if int(x) < len(names) {
		return names[x]
	}
	return "?"
}

// ClientCmd is a command the executor must carry out after a step.
type ClientCmd struct {
	Kind ClientCmdKind
}

// ClientStep is the result of one step: where the machine goes and what the
// executor must do.
type ClientStep struct {
	Next       ClientState
	Vars       ClientVars
	Transition ClientTransition
	Cmds       []ClientCmd
	Sends      []Msg
	Logged     bool
	LogLevel   LogLevel
	Log        string
}

// ClientFx supplies the effects and externs the definition names.
type ClientFx interface {
}

// ClientStepOf is one step of the Client machine. Everything but the effects and
// externs is decided here.
func ClientStepOf(state ClientState, v ClientVars, event ClientEvent, msg ClientInput, fx ClientFx) ClientStep {
	step := ClientStep{Next: state, Vars: v}
	switch event {
	case ClientEvLanDialOk:
		if state == ClientLANConnecting {
			step.Transition = ClientTrLanconnectingLanDialOk
			step.Next = ClientLANVerifying
			step.Sends = append(step.Sends, Msg{Type: MsgLanVerify})
			return step
		}
	case ClientEvLanDialFailed:
		if state == ClientLANConnecting {
			step.Transition = ClientTrLanconnectingLanDialFailed
			step.Next = ClientRelayConnected
			return step
		}
	case ClientEvVerifyTimeout:
		if state == ClientLANVerifying {
			step.Transition = ClientTrLanverifyingVerifyTimeout
			step.Next = ClientRelayConnected
			step.Vars.CDispatcherPath = SymRelay
			return step
		}
	case ClientEvLanError:
		if state == ClientLANActive {
			step.Transition = ClientTrLanactiveLanError
			step.Next = ClientRelayFallback
			step.Vars.CActivePath = SymRelay
			step.Vars.CDispatcherPath = SymRelay
			step.Vars.CLanSignal = SymPending
			step.Cmds = append(step.Cmds, ClientCmd{Kind: ClientCmdFallbackToRelay})
			return step
		}
	case ClientEvRelayOk:
		if state == ClientRelayFallback {
			step.Transition = ClientTrRelayFallbackRelayOk
			step.Next = ClientRelayConnected
			return step
		}
	case ClientEvRecvLanOffer:
		if (state == ClientRelayConnected) && (msg.LanEnabled) {
			step.Transition = ClientTrRelayConnectedRecvLanOfferLanEnabled
			step.Next = ClientLANConnecting
			step.Cmds = append(step.Cmds, ClientCmd{Kind: ClientCmdDialLan})
			return step
		}
		if (state == ClientRelayConnected) && (msg.LanDisabled) {
			step.Transition = ClientTrRelayConnectedRecvLanOfferLanDisabled
			step.Next = ClientRelayConnected
			return step
		}
		if (state == ClientLANActive) && (msg.LanEnabled) {
			step.Transition = ClientTrLanactiveRecvLanOfferLanEnabled
			step.Next = ClientLANConnecting
			step.Cmds = append(step.Cmds, ClientCmd{Kind: ClientCmdDialLan})
			return step
		}
	case ClientEvRecvLanConfirm:
		if state == ClientLANVerifying {
			step.Transition = ClientTrLanverifyingRecvLanConfirm
			step.Next = ClientLANActive
			step.Vars.CActivePath = SymLan
			step.Vars.CDispatcherPath = SymLan
			step.Vars.CLanSignal = SymReady
			step.Cmds = append(step.Cmds, ClientCmd{Kind: ClientCmdActivateLan})
			return step
		}
	case ClientEvRecvPathPing:
		if state == ClientLANActive {
			step.Transition = ClientTrLanactiveRecvPathPing
			step.Next = ClientLANActive
			step.Sends = append(step.Sends, Msg{Type: MsgPathPong})
			return step
		}
	case ClientEvRecvRelayResumed:
	}
	return step
}

// ClientTraced is an Fx for a recorded step: it passes every call through
// and keeps what it returned. An effect the step did not consult stays
// "-", an extern zero.
type ClientTraced struct {
	Fx         ClientFx
	Ran, Calls []string
}

func traceClientVars(r *strings.Builder, v ClientVars) {
	r.WriteString("[")
	r.WriteString("c_active_path |-> ")
	r.WriteString(strconv.Quote(v.CActivePath.String()))
	r.WriteString(", c_dispatcher_path |-> ")
	r.WriteString(strconv.Quote(v.CDispatcherPath.String()))
	r.WriteString(", c_lan_signal |-> ")
	r.WriteString(strconv.Quote(v.CLanSignal.String()))
	r.WriteString("]")
}

// ClientTraceRecord is one step as a TLA+ record: what went in, what the
// effects and externs returned, and what came out.
func ClientTraceRecord(state ClientState, v ClientVars, event ClientEvent, msg ClientInput, fx *ClientTraced, step ClientStep) string {
	r := &strings.Builder{}
	r.WriteString(`[state |-> "` + state.String() + `", v |-> `)
	traceClientVars(r, v)
	r.WriteString(`, event |-> "` + event.String() + `", msg |-> [`)
	r.WriteString("lan_enabled |-> ")
	traceBool(r, msg.LanEnabled)
	r.WriteString(", lan_disabled |-> ")
	traceBool(r, msg.LanDisabled)
	r.WriteString("], fx |-> [")
	_ = fx
	r.WriteString(`key \in {} |-> key`)
	r.WriteString(`], next |-> "` + step.Next.String() + `", vars |-> `)
	traceClientVars(r, step.Vars)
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

// ClientFromMessage gives the event and facts a received message is to the
// Client machine. It is false for a message that is not sent to it.
func ClientFromMessage(m Msg) (ClientEvent, ClientInput, bool) {
	var in ClientInput
	switch m.Type {
	case MsgLanOffer:
		return ClientEvRecvLanOffer, in, true
	case MsgLanConfirm:
		return ClientEvRecvLanConfirm, in, true
	case MsgPathPing:
		return ClientEvRecvPathPing, in, true
	case MsgRelayResumed:
		return ClientEvRecvRelayResumed, in, true
	}
	return 0, in, false
}

// ── Relay ──

type RelayState uint8

const (
	RelayIdle RelayState = iota
	RelayBackendRegistered
	RelayBridged
)

func (x RelayState) String() string {
	names := [...]string{"Idle", "BackendRegistered", "Bridged"}
	if int(x) < len(names) {
		return names[x]
	}
	return "?"
}

const RelayInitialState = RelayIdle

type RelayEvent uint8

const (
	RelayEvBackendRegister   RelayEvent = iota // backend_register
	RelayEvClientConnect                       // client_connect
	RelayEvClientDisconnect                    // client_disconnect
	RelayEvBackendDisconnect                   // backend_disconnect
	RelayEvRecvRelayResume                     // client reconnects relay stream after direct path failure
)

func (x RelayEvent) String() string {
	names := [...]string{"backend_register", "client_connect", "client_disconnect", "backend_disconnect", "recv_relay_resume"}
	if int(x) < len(names) {
		return names[x]
	}
	return "?"
}

// RelayTransition says which transition a step took. None means the event
// had no transition and was dropped.
type RelayTransition uint8

const (
	RelayTrNone RelayTransition = iota
	RelayTrIdleBackendRegister
	RelayTrBackendRegisteredClientConnect
	RelayTrBridgedClientDisconnect
	RelayTrBridgedRecvRelayResume
	RelayTrBackendRegisteredBackendDisconnect
)

func (x RelayTransition) String() string {
	names := [...]string{"none", "idle_backend_register", "backend_registered_client_connect", "bridged_client_disconnect", "bridged_recv_relay_resume", "backend_registered_backend_disconnect"}
	if int(x) < len(names) {
		return names[x]
	}
	return "?"
}

// RelayVars are the Relay machine's variables.
type RelayVars struct {
	// relay bridge state ("active" = bridging, "idle" = backend registered but
	// no client)
	RelayBridge Sym
}

func RelayInitialVars() RelayVars {
	return RelayVars{
		RelayBridge: SymIdle,
	}
}

// RelayInput is the facts about an event that the machine's guards read.
type RelayInput struct {
}

type RelayCmdKind uint8

const (
	RelayCmdBridgeStreams   RelayCmdKind = iota // bridge_streams
	RelayCmdUnbridge                            // unbridge
	RelayCmdRebridgeStreams                     // rebridge_streams
)

func (x RelayCmdKind) String() string {
	names := [...]string{"bridge_streams", "unbridge", "rebridge_streams"}
	if int(x) < len(names) {
		return names[x]
	}
	return "?"
}

// RelayCmd is a command the executor must carry out after a step.
type RelayCmd struct {
	Kind RelayCmdKind
}

// RelayStep is the result of one step: where the machine goes and what the
// executor must do.
type RelayStep struct {
	Next       RelayState
	Vars       RelayVars
	Transition RelayTransition
	Cmds       []RelayCmd
	Sends      []Msg
	Logged     bool
	LogLevel   LogLevel
	Log        string
}

// RelayFx supplies the effects and externs the definition names.
type RelayFx interface {
}

// RelayStepOf is one step of the Relay machine. Everything but the effects and
// externs is decided here.
func RelayStepOf(state RelayState, v RelayVars, event RelayEvent, msg RelayInput, fx RelayFx) RelayStep {
	step := RelayStep{Next: state, Vars: v}
	switch event {
	case RelayEvBackendRegister:
		if state == RelayIdle {
			step.Transition = RelayTrIdleBackendRegister
			step.Next = RelayBackendRegistered
			return step
		}
	case RelayEvClientConnect:
		if state == RelayBackendRegistered {
			step.Transition = RelayTrBackendRegisteredClientConnect
			step.Next = RelayBridged
			step.Vars.RelayBridge = SymActive
			step.Cmds = append(step.Cmds, RelayCmd{Kind: RelayCmdBridgeStreams})
			return step
		}
	case RelayEvClientDisconnect:
		if state == RelayBridged {
			step.Transition = RelayTrBridgedClientDisconnect
			step.Next = RelayBackendRegistered
			step.Vars.RelayBridge = SymIdle
			step.Cmds = append(step.Cmds, RelayCmd{Kind: RelayCmdUnbridge})
			return step
		}
	case RelayEvBackendDisconnect:
		if state == RelayBackendRegistered {
			step.Transition = RelayTrBackendRegisteredBackendDisconnect
			step.Next = RelayIdle
			return step
		}
	case RelayEvRecvRelayResume:
		if state == RelayBridged {
			step.Transition = RelayTrBridgedRecvRelayResume
			step.Next = RelayBridged
			step.Cmds = append(step.Cmds, RelayCmd{Kind: RelayCmdRebridgeStreams})
			step.Sends = append(step.Sends, Msg{Type: MsgRelayResumed})
			return step
		}
	}
	return step
}

// RelayTraced is an Fx for a recorded step: it passes every call through
// and keeps what it returned. An effect the step did not consult stays
// "-", an extern zero.
type RelayTraced struct {
	Fx         RelayFx
	Ran, Calls []string
}

func traceRelayVars(r *strings.Builder, v RelayVars) {
	r.WriteString("[")
	r.WriteString("relay_bridge |-> ")
	r.WriteString(strconv.Quote(v.RelayBridge.String()))
	r.WriteString("]")
}

// RelayTraceRecord is one step as a TLA+ record: what went in, what the
// effects and externs returned, and what came out.
func RelayTraceRecord(state RelayState, v RelayVars, event RelayEvent, msg RelayInput, fx *RelayTraced, step RelayStep) string {
	r := &strings.Builder{}
	r.WriteString(`[state |-> "` + state.String() + `", v |-> `)
	traceRelayVars(r, v)
	r.WriteString(`, event |-> "` + event.String() + `", msg |-> [`)
	_ = msg
	r.WriteString(`key \in {} |-> key`)
	r.WriteString("], fx |-> [")
	_ = fx
	r.WriteString(`key \in {} |-> key`)
	r.WriteString(`], next |-> "` + step.Next.String() + `", vars |-> `)
	traceRelayVars(r, step.Vars)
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

// RelayFromMessage gives the event and facts a received message is to the
// Relay machine. It is false for a message that is not sent to it.
func RelayFromMessage(m Msg) (RelayEvent, RelayInput, bool) {
	var in RelayInput
	switch m.Type {
	case MsgRelayResume:
		return RelayEvRecvRelayResume, in, true
	}
	return 0, in, false
}
