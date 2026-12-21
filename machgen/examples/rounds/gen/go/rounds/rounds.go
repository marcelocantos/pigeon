// Code generated from rounds.yaml by machgen. DO NOT EDIT.

// Package rounds: A round bound to the schema version its rows need (sqlpipe
// T155, section 3), with a reconnect, a retry timer and the fall back to the
// protocol version before versions were named.
package rounds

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

func add_u32(a, b uint32) uint32 {
	const lo = 0
	const hi = 4294967295
	if a > hi-b {
		return hi
	}
	return a + b
}

func add_round(a, b uint64) uint64 {
	const lo = 0
	const hi = 18446744073709551615
	if a > hi-b {
		return hi
	}
	return a + b
}

// Timer belongs to the serial executor. Keep the token in the callback.
type Timer struct{ current *bool }

func (t *Timer) Arm() *bool { t.current = new(bool); return t.current }
func (t *Timer) Cancel()    { t.current = nil }
func (t *Timer) Fire(token *bool) bool {
	if token == nil || token != t.current {
		return false
	}
	t.Cancel()
	return true
}

// MsgType says which message a record is.
type MsgType uint8

const (
	MsgNone           MsgType = iota
	MsgRoundRequest           // Asker to Answerer: start a round; at version 10 it names the schema version the rows need
	MsgRoundAnswer            // Answerer to Asker: the rows that bring the asker to the answerer's state
	MsgVersionRefusal         // Answerer to Asker: the answerer has another schema version, and names it
	MsgUnsupported            // Answerer to Asker: the answerer does not speak the protocol version the request was written at
)

func (x MsgType) String() string {
	names := [...]string{"none", "round_request", "round_answer", "version_refusal", "unsupported"}
	if int(x) < len(names) {
		return names[x]
	}
	return "?"
}

// Msg is a message: one record with every field any message has. The
// fields a message does not define, or that its version does not carry,
// are zero.
type Msg struct {
	Type    MsgType
	Proto   uint8
	Round   uint64
	Version uint32
	Refused uint8
}

func (m Msg) trace(r *strings.Builder) {
	r.WriteString(`[type |-> "` + m.Type.String() + `"`)
	r.WriteString(", proto |-> ")
	r.WriteString(strconv.FormatInt(int64(m.Proto), 10))
	r.WriteString(", round |-> ")
	r.WriteString(strconv.FormatUint(uint64(m.Round), 10))
	r.WriteString(", version |-> ")
	r.WriteString(strconv.FormatUint(uint64(m.Version), 10))
	r.WriteString(", refused |-> ")
	r.WriteString(strconv.FormatInt(int64(m.Refused), 10))
	r.WriteString("]")
}

func putLE(out []byte, v uint64, width int) []byte {
	for i := 0; i < width; i++ {
		out = append(out, byte(v>>(8*i)))
	}
	return out
}

func getLE(d []byte, at *int, width int) (uint64, bool) {
	if len(d)-*at < width {
		return 0, false
	}
	var v uint64
	for i := 0; i < width; i++ {
		v |= uint64(d[*at+i]) << (8 * i)
	}
	*at += width
	return v, true
}

// NewerOffer recognises the stable envelope before decoding a future body.
func NewerOffer(d []byte, tag byte) bool { return len(d) >= 2 && d[0] == tag && d[1] > 10 }

// Encode gives the bytes of a message at the version it names. It is
// false when the message does not exist at that version.
func Encode(m Msg) ([]byte, bool) {
	if m.Proto < 9 || m.Proto > 10 {
		return nil, false
	}
	var out []byte
	switch m.Type {
	case MsgRoundRequest:
		out = append(out, 1)
		out = append(out, byte(m.Proto))
		out = putLE(out, uint64(m.Round), 8)
		if m.Proto >= 10 {
			out = putLE(out, uint64(m.Version), 4)
		}
		return out, true
	case MsgRoundAnswer:
		out = append(out, 2)
		out = append(out, byte(m.Proto))
		out = putLE(out, uint64(m.Round), 8)
		if m.Proto >= 10 {
			out = putLE(out, uint64(m.Version), 4)
		}
		return out, true
	case MsgVersionRefusal:
		if m.Proto < 10 {
			return nil, false
		}
		out = append(out, 3)
		out = append(out, byte(m.Proto))
		out = putLE(out, uint64(m.Round), 8)
		out = putLE(out, uint64(m.Version), 4)
		return out, true
	case MsgUnsupported:
		out = append(out, 4)
		out = append(out, byte(m.Proto))
		out = putLE(out, uint64(m.Refused), 1)
		return out, true
	}
	return nil, false
}

func boolBit(v bool) uint64 {
	if v {
		return 1
	}
	return 0
}

// Decode gives the message some bytes are. It is false for an unknown
// tag or version, a short message, and bytes after the last field.
func Decode(d []byte) (Msg, bool) {
	var m Msg
	if len(d) < 2 {
		return m, false
	}
	at := 2
	m.Proto = d[1]
	if m.Proto < 9 || m.Proto > 10 {
		return m, false
	}
	switch d[0] {
	case 1:
		m.Type = MsgRoundRequest
		{
			x, ok := getLE(d, &at, 8)
			if !ok {
				return m, false
			}
			m.Round = uint64(x)
		}
		if m.Proto >= 10 {
			x, ok := getLE(d, &at, 4)
			if !ok {
				return m, false
			}
			m.Version = uint32(x)
		}
	case 2:
		m.Type = MsgRoundAnswer
		{
			x, ok := getLE(d, &at, 8)
			if !ok {
				return m, false
			}
			m.Round = uint64(x)
		}
		if m.Proto >= 10 {
			x, ok := getLE(d, &at, 4)
			if !ok {
				return m, false
			}
			m.Version = uint32(x)
		}
	case 3:
		m.Type = MsgVersionRefusal
		if m.Proto < 10 {
			return m, false
		}
		{
			x, ok := getLE(d, &at, 8)
			if !ok {
				return m, false
			}
			m.Round = uint64(x)
		}
		{
			x, ok := getLE(d, &at, 4)
			if !ok {
				return m, false
			}
			m.Version = uint32(x)
		}
	case 4:
		m.Type = MsgUnsupported
		{
			x, ok := getLE(d, &at, 1)
			if !ok {
				return m, false
			}
			m.Refused = uint8(x)
		}
	default:
		return m, false
	}
	if at != len(d) {
		return m, false
	}
	return m, true
}

// ── Asker ──

// One schema's channel on the side that receives its rows. It never touches
// the database: apply_rows and ask_system_channel are commands the executor
// carries out.
type AskerState uint8

const (
	AskerIdle AskerState = iota
	AskerAsking
	AskerWaiting
	AskerLive
	AskerHeld
)

func (x AskerState) String() string {
	names := [...]string{"Idle", "Asking", "Waiting", "Live", "Held"}
	if int(x) < len(names) {
		return names[x]
	}
	return "?"
}

const AskerInitialState = AskerIdle

type AskerEvent uint8

const (
	AskerEvLinkUp             AskerEvent = iota // the link is up: first contact, or a reconnect
	AskerEvDefinitionArrived                    // the system channel brought a definition and the tables are now at msg.version
	AskerEvRecvRoundAnswer                      // the rows that bring the asker to the answerer's state
	AskerEvRecvVersionRefusal                   // the answerer has another schema version, and names it
	AskerEvRecvUnsupported                      // the answerer does not speak the protocol version the request was written at
	AskerEvRetryFired                           // timer retry ran out
)

func (x AskerEvent) String() string {
	names := [...]string{"link_up", "definition_arrived", "recv_round_answer", "recv_version_refusal", "recv_unsupported", "retry_fired"}
	if int(x) < len(names) {
		return names[x]
	}
	return "?"
}

// AskerTransition says which transition a step took. None means the event
// had no transition and was dropped.
type AskerTransition uint8

const (
	AskerTrNone AskerTransition = iota
	AskerTrRetryFiredUnarmed
	AskerTrLinkStarted
	AskerTrDefinitionOld
	AskerTrDefinitionAdopted
	AskerTrAnswerStale
	AskerTrAnswerApplied
	AskerTrAnswerUnexpected
	AskerTrRefusalStale
	AskerTrRefusalWait
	AskerTrRefusalUnexpected
	AskerTrUnsupportedStale
	AskerTrUnsupportedFallBack
	AskerTrUnsupportedAtBase
	AskerTrUnsupportedUnexpected
	AskerTrRetryRound
	AskerTrRetryNotAsking
)

func (x AskerTransition) String() string {
	names := [...]string{"none", "retry_fired_unarmed", "link_started", "definition_old", "definition_adopted", "answer_stale", "answer_applied", "answer_unexpected", "refusal_stale", "refusal_wait", "refusal_unexpected", "unsupported_stale", "unsupported_fall_back", "unsupported_at_base", "unsupported_unexpected", "retry_round", "retry_not_asking"}
	if int(x) < len(names) {
		return names[x]
	}
	return "?"
}

// AskerVars are the Asker machine's variables.
type AskerVars struct {
	// the schema version this side's tables are at (0: no definition yet)
	Have uint32
	// the schema version the rows held were read under
	Rows uint32
	// the round in progress, or the last one
	Round uint64
	// an answer to `round` is still wanted
	RoundOpen bool
	// the protocol version this side is offering
	WireVersion uint8
	// timer retry is running. An answer is wanted and has not come.
	RetryArmed bool
}

func AskerInitialVars() AskerVars {
	return AskerVars{
		Have:        0,
		Rows:        0,
		Round:       0,
		RoundOpen:   false,
		WireVersion: 10,
		RetryArmed:  false,
	}
}

// AskerInput is the facts about an event that the machine's guards read.
type AskerInput struct {
	Version    uint32 // the schema version a definition brings, or a message names
	Proto      uint8  // the version the message was written at
	HasRound   bool   // the wire message carried round
	Round      uint64 // the round this answers
	HasVersion bool   // the wire message carried version
	HasRefused bool   // the wire message carried refused
	Refused    uint8  // the protocol version it refuses
}

type AskerCmdKind uint8

const (
	AskerCmdApplyRows        AskerCmdKind = iota // apply the rows the answer carries
	AskerCmdAskSystemChannel                     // start a round on the system channel, to fetch the definition
	AskerCmdArmRetry                             // start timer retry (again, if it is running)
	AskerCmdDisarmRetry                          // stop timer retry
)

func (x AskerCmdKind) String() string {
	names := [...]string{"apply_rows", "ask_system_channel", "arm_retry", "disarm_retry"}
	if int(x) < len(names) {
		return names[x]
	}
	return "?"
}

// AskerCmd is a command the executor must carry out after a step.
type AskerCmd struct {
	Kind AskerCmdKind
}

// AskerStep is the result of one step: where the machine goes and what the
// executor must do.
type AskerStep struct {
	Next       AskerState
	Vars       AskerVars
	Transition AskerTransition
	Cmds       []AskerCmd
	Sends      []Msg
	Logged     bool
	LogLevel   LogLevel
	Log        string
}

// AskerFx supplies the effects and externs the definition names.
type AskerFx interface {
	FreshRound() uint64
}

// AskerStepOf is one step of the Asker machine. Everything but the effects and
// externs is decided here.
func AskerStepOf(state AskerState, v AskerVars, event AskerEvent, msg AskerInput, fx AskerFx) AskerStep {
	step := AskerStep{Next: state, Vars: v}
	var savedFreshRound uint64
	var haveFreshRound bool
	readFreshRound := func() uint64 {
		if !haveFreshRound {
			savedFreshRound = fx.FreshRound()
			haveFreshRound = true
		}
		return savedFreshRound
	}
	_ = readFreshRound
	switch event {
	case AskerEvLinkUp:
		{
			step.Transition = AskerTrLinkStarted
			step.Next = AskerAsking
			step.Vars.Round = readFreshRound()
			step.Vars.RoundOpen = true
			step.Vars.RetryArmed = true
			step.Cmds = append(step.Cmds, AskerCmd{Kind: AskerCmdArmRetry})
			step.Sends = append(step.Sends, Msg{Type: MsgRoundRequest, Proto: v.WireVersion, Round: step.Vars.Round, Version: func() uint32 {
				if v.WireVersion >= 10 {
					return v.Have
				}
				return 0
			}(), Refused: 0})
			return step
		}
	case AskerEvDefinitionArrived:
		if msg.Version <= v.Have {
			step.Transition = AskerTrDefinitionOld
			return step
		}
		{
			step.Transition = AskerTrDefinitionAdopted
			step.Next = AskerAsking
			step.Vars.Have = msg.Version
			step.Vars.Round = readFreshRound()
			step.Vars.RoundOpen = true
			step.Vars.RetryArmed = true
			step.Cmds = append(step.Cmds, AskerCmd{Kind: AskerCmdArmRetry})
			step.Sends = append(step.Sends, Msg{Type: MsgRoundRequest, Proto: v.WireVersion, Round: step.Vars.Round, Version: func() uint32 {
				if v.WireVersion >= 10 {
					return step.Vars.Have
				}
				return 0
			}(), Refused: 0})
			return step
		}
	case AskerEvRecvRoundAnswer:
		if (msg.Round != v.Round) || !(v.RoundOpen) {
			step.Transition = AskerTrAnswerStale
			return step
		}
		if state == AskerAsking {
			step.Transition = AskerTrAnswerApplied
			step.Next = AskerLive
			step.Vars.Rows = msg.Version
			step.Vars.RoundOpen = false
			step.Vars.RetryArmed = false
			step.Cmds = append(step.Cmds, AskerCmd{Kind: AskerCmdApplyRows})
			step.Cmds = append(step.Cmds, AskerCmd{Kind: AskerCmdDisarmRetry})
			return step
		}
		{
			step.Transition = AskerTrAnswerUnexpected
			return step
		}
	case AskerEvRecvVersionRefusal:
		if (msg.Round != v.Round) || !(v.RoundOpen) {
			step.Transition = AskerTrRefusalStale
			return step
		}
		if state == AskerAsking {
			step.Transition = AskerTrRefusalWait
			step.Next = AskerWaiting
			step.Vars.RoundOpen = false
			step.Vars.RetryArmed = false
			step.Cmds = append(step.Cmds, AskerCmd{Kind: AskerCmdAskSystemChannel})
			step.Cmds = append(step.Cmds, AskerCmd{Kind: AskerCmdDisarmRetry})
			return step
		}
		{
			step.Transition = AskerTrRefusalUnexpected
			return step
		}
	case AskerEvRecvUnsupported:
		if msg.Refused != v.WireVersion {
			step.Transition = AskerTrUnsupportedStale
			return step
		}
		if (state == AskerAsking) && (v.WireVersion > 9) {
			step.Transition = AskerTrUnsupportedFallBack
			step.Next = AskerAsking
			step.Vars.WireVersion = 9
			step.Vars.Round = readFreshRound()
			step.Vars.RoundOpen = true
			step.Vars.RetryArmed = true
			step.Cmds = append(step.Cmds, AskerCmd{Kind: AskerCmdArmRetry})
			step.Sends = append(step.Sends, Msg{Type: MsgRoundRequest, Proto: step.Vars.WireVersion, Round: step.Vars.Round, Version: func() uint32 {
				if step.Vars.WireVersion >= 10 {
					return v.Have
				}
				return 0
			}(), Refused: 0})
			return step
		}
		if state == AskerAsking {
			step.Transition = AskerTrUnsupportedAtBase
			step.Next = AskerHeld
			step.Vars.RoundOpen = false
			step.Vars.RetryArmed = false
			step.Cmds = append(step.Cmds, AskerCmd{Kind: AskerCmdDisarmRetry})
			return step
		}
		{
			step.Transition = AskerTrUnsupportedUnexpected
			return step
		}
	case AskerEvRetryFired:
		if !(v.RetryArmed) {
			step.Transition = AskerTrRetryFiredUnarmed
			return step
		}
		if state == AskerAsking {
			step.Transition = AskerTrRetryRound
			step.Next = AskerAsking
			step.Vars.Round = readFreshRound()
			step.Vars.RoundOpen = true
			step.Vars.RetryArmed = true
			step.Cmds = append(step.Cmds, AskerCmd{Kind: AskerCmdArmRetry})
			step.Sends = append(step.Sends, Msg{Type: MsgRoundRequest, Proto: v.WireVersion, Round: step.Vars.Round, Version: func() uint32 {
				if v.WireVersion >= 10 {
					return v.Have
				}
				return 0
			}(), Refused: 0})
			return step
		}
		{
			step.Transition = AskerTrRetryNotAsking
			step.Vars.RetryArmed = false
			return step
		}
	}
	return step
}

// AskerTraced is an Fx for a recorded step: it passes every call through
// and keeps what it returned. An effect the step did not consult stays
// "-", an extern zero.
type AskerTraced struct {
	Fx             AskerFx
	Ran, Calls     []string
	FreshRoundSeen uint64
}

func (t *AskerTraced) FreshRound() uint64 {
	t.Calls = append(t.Calls, strconv.Quote("fresh_round"))
	t.FreshRoundSeen = t.Fx.FreshRound()
	return t.FreshRoundSeen
}

func traceAskerVars(r *strings.Builder, v AskerVars) {
	r.WriteString("[")
	r.WriteString("have |-> ")
	r.WriteString(strconv.FormatUint(uint64(v.Have), 10))
	r.WriteString(", rows |-> ")
	r.WriteString(strconv.FormatUint(uint64(v.Rows), 10))
	r.WriteString(", round |-> ")
	r.WriteString(strconv.FormatUint(uint64(v.Round), 10))
	r.WriteString(", round_open |-> ")
	traceBool(r, v.RoundOpen)
	r.WriteString(", wire_version |-> ")
	r.WriteString(strconv.FormatInt(int64(v.WireVersion), 10))
	r.WriteString(", retry_armed |-> ")
	traceBool(r, v.RetryArmed)
	r.WriteString("]")
}

// AskerTraceRecord is one step as a TLA+ record: what went in, what the
// effects and externs returned, and what came out.
func AskerTraceRecord(state AskerState, v AskerVars, event AskerEvent, msg AskerInput, fx *AskerTraced, step AskerStep) string {
	r := &strings.Builder{}
	r.WriteString(`[state |-> "` + state.String() + `", v |-> `)
	traceAskerVars(r, v)
	r.WriteString(`, event |-> "` + event.String() + `", msg |-> [`)
	r.WriteString("version |-> ")
	r.WriteString(strconv.FormatUint(uint64(msg.Version), 10))
	r.WriteString(", proto |-> ")
	r.WriteString(strconv.FormatInt(int64(msg.Proto), 10))
	r.WriteString(", has_round |-> ")
	traceBool(r, msg.HasRound)
	r.WriteString(", round |-> ")
	r.WriteString(strconv.FormatUint(uint64(msg.Round), 10))
	r.WriteString(", has_version |-> ")
	traceBool(r, msg.HasVersion)
	r.WriteString(", has_refused |-> ")
	traceBool(r, msg.HasRefused)
	r.WriteString(", refused |-> ")
	r.WriteString(strconv.FormatInt(int64(msg.Refused), 10))
	r.WriteString("], fx |-> [")
	r.WriteString("fresh_round |-> ")
	r.WriteString(strconv.FormatUint(uint64(fx.FreshRoundSeen), 10))
	r.WriteString(`], next |-> "` + step.Next.String() + `", vars |-> `)
	traceAskerVars(r, step.Vars)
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

// AskerFromMessage gives the event and facts a received message is to the
// Asker machine. It is false for a message that is not sent to it.
func AskerFromMessage(m Msg) (AskerEvent, AskerInput, bool) {
	var in AskerInput
	switch m.Type {
	case MsgRoundAnswer:
		in.Proto = m.Proto
		in.HasRound = true
		if in.HasRound {
			in.Round = m.Round
		}
		in.HasVersion = m.Proto >= 10
		if in.HasVersion {
			in.Version = m.Version
		}
		return AskerEvRecvRoundAnswer, in, true
	case MsgVersionRefusal:
		in.Proto = m.Proto
		in.HasRound = true
		if in.HasRound {
			in.Round = m.Round
		}
		in.HasVersion = true
		if in.HasVersion {
			in.Version = m.Version
		}
		return AskerEvRecvVersionRefusal, in, true
	case MsgUnsupported:
		in.Proto = m.Proto
		in.HasRefused = true
		if in.HasRefused {
			in.Refused = m.Refused
		}
		return AskerEvRecvUnsupported, in, true
	}
	return 0, in, false
}

// ── Answerer ──

// The side that has the rows. max_proto set to 9 is a peer from before
// version 10 (v0.42.0): it refuses a request written at 10, and at 9 it
// answers without looking at versions, as that release does.
type AnswererState uint8

const (
	AnswererServing AnswererState = iota
)

func (x AnswererState) String() string {
	names := [...]string{"Serving"}
	if int(x) < len(names) {
		return names[x]
	}
	return "?"
}

const AnswererInitialState = AnswererServing

type AnswererEvent uint8

const (
	AnswererEvSchemaChanged    AnswererEvent = iota // the application changed the schema
	AnswererEvRecvRoundRequest                      // start a round; at version 10 it names the schema version the rows need
)

func (x AnswererEvent) String() string {
	names := [...]string{"schema_changed", "recv_round_request"}
	if int(x) < len(names) {
		return names[x]
	}
	return "?"
}

// AnswererTransition says which transition a step took. None means the event
// had no transition and was dropped.
type AnswererTransition uint8

const (
	AnswererTrNone AnswererTransition = iota
	AnswererTrSchemaMoved
	AnswererTrRequestTooNew
	AnswererTrRequestAtAnotherVersion
	AnswererTrRequestAnswered
)

func (x AnswererTransition) String() string {
	names := [...]string{"none", "schema_moved", "request_too_new", "request_at_another_version", "request_answered"}
	if int(x) < len(names) {
		return names[x]
	}
	return "?"
}

// AnswererVars are the Answerer machine's variables.
type AnswererVars struct {
	// the schema version of its tables
	Version uint32
	// the newest protocol version this peer speaks
	MaxProto uint8
}

func AnswererInitialVars() AnswererVars {
	return AnswererVars{
		Version:  1,
		MaxProto: 10,
	}
}

// AnswererInput is the facts about an event that the machine's guards read.
type AnswererInput struct {
	Proto      uint8  // the version the message was written at
	HasRound   bool   // the wire message carried round
	Round      uint64 // the round this starts
	HasVersion bool   // the wire message carried version
	Version    uint32 // the schema version the asker's tables are at
}

type AnswererCmdKind uint8

func (x AnswererCmdKind) String() string {
	names := [...]string{}
	if int(x) < len(names) {
		return names[x]
	}
	return "?"
}

// AnswererCmd is a command the executor must carry out after a step.
type AnswererCmd struct {
	Kind AnswererCmdKind
}

// AnswererStep is the result of one step: where the machine goes and what the
// executor must do.
type AnswererStep struct {
	Next       AnswererState
	Vars       AnswererVars
	Transition AnswererTransition
	Cmds       []AnswererCmd
	Sends      []Msg
	Logged     bool
	LogLevel   LogLevel
	Log        string
}

// AnswererFx supplies the effects and externs the definition names.
type AnswererFx interface {
}

// AnswererStepOf is one step of the Answerer machine. Everything but the effects and
// externs is decided here.
func AnswererStepOf(state AnswererState, v AnswererVars, event AnswererEvent, msg AnswererInput, fx AnswererFx) AnswererStep {
	step := AnswererStep{Next: state, Vars: v}
	switch event {
	case AnswererEvSchemaChanged:
		{
			step.Transition = AnswererTrSchemaMoved
			step.Vars.Version = add_u32(v.Version, 1)
			return step
		}
	case AnswererEvRecvRoundRequest:
		if msg.Proto > v.MaxProto {
			step.Transition = AnswererTrRequestTooNew
			step.Sends = append(step.Sends, Msg{Type: MsgUnsupported, Proto: v.MaxProto, Round: 0, Version: 0, Refused: msg.Proto})
			return step
		}
		if (msg.Proto >= 10) && (msg.Version != v.Version) {
			step.Transition = AnswererTrRequestAtAnotherVersion
			step.Sends = append(step.Sends, Msg{Type: MsgVersionRefusal, Proto: msg.Proto, Round: msg.Round, Version: v.Version, Refused: 0})
			return step
		}
		{
			step.Transition = AnswererTrRequestAnswered
			step.Sends = append(step.Sends, Msg{Type: MsgRoundAnswer, Proto: msg.Proto, Round: msg.Round, Version: func() uint32 {
				if msg.Proto >= 10 {
					return v.Version
				}
				return 0
			}(), Refused: 0})
			return step
		}
	}
	return step
}

// AnswererTraced is an Fx for a recorded step: it passes every call through
// and keeps what it returned. An effect the step did not consult stays
// "-", an extern zero.
type AnswererTraced struct {
	Fx         AnswererFx
	Ran, Calls []string
}

func traceAnswererVars(r *strings.Builder, v AnswererVars) {
	r.WriteString("[")
	r.WriteString("version |-> ")
	r.WriteString(strconv.FormatUint(uint64(v.Version), 10))
	r.WriteString(", max_proto |-> ")
	r.WriteString(strconv.FormatInt(int64(v.MaxProto), 10))
	r.WriteString("]")
}

// AnswererTraceRecord is one step as a TLA+ record: what went in, what the
// effects and externs returned, and what came out.
func AnswererTraceRecord(state AnswererState, v AnswererVars, event AnswererEvent, msg AnswererInput, fx *AnswererTraced, step AnswererStep) string {
	r := &strings.Builder{}
	r.WriteString(`[state |-> "` + state.String() + `", v |-> `)
	traceAnswererVars(r, v)
	r.WriteString(`, event |-> "` + event.String() + `", msg |-> [`)
	r.WriteString("proto |-> ")
	r.WriteString(strconv.FormatInt(int64(msg.Proto), 10))
	r.WriteString(", has_round |-> ")
	traceBool(r, msg.HasRound)
	r.WriteString(", round |-> ")
	r.WriteString(strconv.FormatUint(uint64(msg.Round), 10))
	r.WriteString(", has_version |-> ")
	traceBool(r, msg.HasVersion)
	r.WriteString(", version |-> ")
	r.WriteString(strconv.FormatUint(uint64(msg.Version), 10))
	r.WriteString("], fx |-> [")
	_ = fx
	r.WriteString(`key \in {} |-> key`)
	r.WriteString(`], next |-> "` + step.Next.String() + `", vars |-> `)
	traceAnswererVars(r, step.Vars)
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

// AnswererFromMessage gives the event and facts a received message is to the
// Answerer machine. It is false for a message that is not sent to it.
func AnswererFromMessage(m Msg) (AnswererEvent, AnswererInput, bool) {
	var in AnswererInput
	switch m.Type {
	case MsgRoundRequest:
		in.Proto = m.Proto
		in.HasRound = true
		if in.HasRound {
			in.Round = m.Round
		}
		in.HasVersion = m.Proto >= 10
		if in.HasVersion {
			in.Version = m.Version
		}
		return AnswererEvRecvRoundRequest, in, true
	}
	return 0, in, false
}
