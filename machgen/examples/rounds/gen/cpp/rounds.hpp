// Generated from rounds.yaml by machgen. Do not edit: change the
// description and regenerate.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <limits>
#include <optional>
#include <string>
#include <vector>

namespace rounds {

using Seq = std::int64_t;
using RoundId = std::uint64_t;
enum class LogLevel : std::uint8_t { Debug, Info, Warn, Error };
inline std::uint32_t add_u32(std::uint32_t a, std::uint32_t b) {
    constexpr auto hi = std::numeric_limits<std::uint32_t>::max();
    constexpr auto lo = std::numeric_limits<std::uint32_t>::lowest();
    if (a > hi - b) { return hi; }
    return a + b;
}

inline RoundId add_round(RoundId a, RoundId b) {
    constexpr auto hi = std::numeric_limits<RoundId>::max();
    constexpr auto lo = std::numeric_limits<RoundId>::lowest();
    if (a > hi - b) { return hi; }
    return a + b;
}

// One token per arm. Only the current callback may deliver the event.
struct Timer {
    using Token = std::shared_ptr<const bool>;
    Token current;
    Token arm() { return current = std::make_shared<const bool>(true); }
    void cancel() { current.reset(); }
    bool fire(const Token& token) {
        if (!current || current != token) return false;
        cancel();
        return true;
    }
};


namespace detail {
inline std::string trace_hex(const char* s) {
    const char* digits = "0123456789abcdef";
    std::string out(1, '"');
    if (s) for (; *s; ++s) {
        auto c = static_cast<unsigned char>(*s);
        out += digits[c >> 4];
        out += digits[c & 15];
    }
    return out + '"';
}
/// Set to record every step as a TLA+ record (a test seam).
inline void (*machine_trace)(const char* machine, const std::string& record) = nullptr;
inline void trace_int(std::string& r, std::int64_t v) { r += std::to_string(v); }
inline void trace_bool(std::string& r, bool v) { r += v ? "TRUE" : "FALSE"; }
inline void trace_round(std::string& r, RoundId id) { r += std::to_string(id); }
} // namespace detail

/// Which message a record is.
enum class MsgType : std::uint8_t {
    none,
    round_request,  ///< Asker to Answerer: start a round; at version 10 it names the schema version the rows need
    round_answer,  ///< Answerer to Asker: the rows that bring the asker to the answerer's state
    version_refusal,  ///< Answerer to Asker: the answerer has another schema version, and names it
    unsupported,  ///< Answerer to Asker: the answerer does not speak the protocol version the request was written at
};

inline const char* msg_name(MsgType t) {
    switch (t) {
    case MsgType::none: return "none";
    case MsgType::round_request: return "round_request";
    case MsgType::round_answer: return "round_answer";
    case MsgType::version_refusal: return "version_refusal";
    case MsgType::unsupported: return "unsupported";
    }
    return "?";
}

/// A message: one record with every field any message has. The fields a
/// message does not define, or that its version does not carry, are zero.
struct Msg {
    MsgType type = MsgType::none;
    std::uint8_t proto{};
    RoundId round{};
    std::uint32_t version{};
    std::uint8_t refused{};
    bool operator==(const Msg&) const = default;
};

inline void trace_msg(std::string& r, const Msg& m) {
    r += "[type |-> \""; r += msg_name(m.type); r += "\"";
    r += ", proto |-> "; detail::trace_int(r, static_cast<std::int64_t>(m.proto));
    r += ", round |-> "; detail::trace_round(r, m.round);
    r += ", version |-> "; detail::trace_int(r, static_cast<std::int64_t>(m.version));
    r += ", refused |-> "; detail::trace_int(r, static_cast<std::int64_t>(m.refused));
    r += "]";
}

namespace detail {
inline void put_le(std::vector<std::uint8_t>& out, std::uint64_t v, int width) {
    for (int i = 0; i < width; ++i) out.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
}
inline bool get_le(const std::uint8_t* d, std::size_t n, std::size_t& at, int width, std::uint64_t& v) {
    if (n - at < static_cast<std::size_t>(width)) return false;
    v = 0;
    for (int i = 0; i < width; ++i) v |= static_cast<std::uint64_t>(d[at + i]) << (8 * i);
    at += width;
    return true;
}
} // namespace detail

// Read the stable envelope before decoding a future body.
inline bool newer_offer(const std::uint8_t* d, std::size_t n, std::uint8_t tag) { return n >= 2 && d[0] == tag && d[1] > 10; }

/// The bytes of a message at the version it names. False when the
/// message does not exist at that version.
inline bool encode(const Msg& m, std::vector<std::uint8_t>& out) {
    out.clear();
    if (m.proto < 9 || m.proto > 10) return false;
    switch (m.type) {
    case MsgType::round_request:
        out.push_back(1);
        out.push_back(static_cast<std::uint8_t>(m.proto));
        detail::put_le(out, static_cast<std::uint64_t>(m.round), 8);
        if (m.proto >= 10) detail::put_le(out, static_cast<std::uint64_t>(m.version), 4);
        return true;
    case MsgType::round_answer:
        out.push_back(2);
        out.push_back(static_cast<std::uint8_t>(m.proto));
        detail::put_le(out, static_cast<std::uint64_t>(m.round), 8);
        if (m.proto >= 10) detail::put_le(out, static_cast<std::uint64_t>(m.version), 4);
        return true;
    case MsgType::version_refusal:
        if (m.proto < 10) return false;
        out.push_back(3);
        out.push_back(static_cast<std::uint8_t>(m.proto));
        detail::put_le(out, static_cast<std::uint64_t>(m.round), 8);
        detail::put_le(out, static_cast<std::uint64_t>(m.version), 4);
        return true;
    case MsgType::unsupported:
        out.push_back(4);
        out.push_back(static_cast<std::uint8_t>(m.proto));
        detail::put_le(out, static_cast<std::uint64_t>(m.refused), 1);
        return true;
    default:
        return false;
    }
}

/// The message some bytes are, or nothing: an unknown tag or version, a
/// short message, or bytes after its last field.
inline std::optional<Msg> decode(const std::uint8_t* d, std::size_t n) {
    if (n < 2) return std::nullopt;
    Msg m;
    std::size_t at = 2;
    std::uint64_t x = 0;
    (void)x;
    m.proto = d[1];
    if (m.proto < 9 || m.proto > 10) return std::nullopt;
    switch (d[0]) {
    case 1:
        m.type = MsgType::round_request;
        {
            if (!detail::get_le(d, n, at, 8, x)) return std::nullopt;
            m.round = static_cast<RoundId>(x);
        }
        if (m.proto >= 10) {
            if (!detail::get_le(d, n, at, 4, x)) return std::nullopt;
            m.version = static_cast<std::uint32_t>(x);
        }
        break;
    case 2:
        m.type = MsgType::round_answer;
        {
            if (!detail::get_le(d, n, at, 8, x)) return std::nullopt;
            m.round = static_cast<RoundId>(x);
        }
        if (m.proto >= 10) {
            if (!detail::get_le(d, n, at, 4, x)) return std::nullopt;
            m.version = static_cast<std::uint32_t>(x);
        }
        break;
    case 3:
        m.type = MsgType::version_refusal;
        if (m.proto < 10) return std::nullopt;
        {
            if (!detail::get_le(d, n, at, 8, x)) return std::nullopt;
            m.round = static_cast<RoundId>(x);
        }
        {
            if (!detail::get_le(d, n, at, 4, x)) return std::nullopt;
            m.version = static_cast<std::uint32_t>(x);
        }
        break;
    case 4:
        m.type = MsgType::unsupported;
        {
            if (!detail::get_le(d, n, at, 1, x)) return std::nullopt;
            m.refused = static_cast<std::uint8_t>(x);
        }
        break;
    default:
        return std::nullopt;
    }
    if (at != n) return std::nullopt;
    return m;
}

namespace machine {

// Asker session machine. Generated from machines/asker.yaml.

enum class AskerState : std::uint8_t { Idle, Asking, Waiting, Live, Held };

inline constexpr auto asker_initial_state = AskerState::Idle;

enum class AskerEvent : std::uint8_t {
    link_up,  ///< the link is up: first contact, or a reconnect
    definition_arrived,  ///< the system channel brought a definition and the tables are now at msg.version
    recv_round_answer,  ///< the rows that bring the asker to the answerer's state
    recv_version_refusal,  ///< the answerer has another schema version, and names it
    recv_unsupported,  ///< the answerer does not speak the protocol version the request was written at
    retry_fired,  ///< timer retry ran out
};

/// Which transition a step took. `none` means the event had no
/// transition and was dropped.
enum class AskerTransition : std::uint8_t {
    none,
    retry_fired_unarmed,
    link_started,
    definition_old,
    definition_adopted,
    answer_stale,
    answer_applied,
    answer_unexpected,
    refusal_stale,
    refusal_wait,
    refusal_unexpected,
    unsupported_stale,
    unsupported_fall_back,
    unsupported_at_base,
    unsupported_unexpected,
    retry_round,
    retry_not_asking,
};

inline const char* transition_name(AskerTransition t) {
    switch (t) {
    case AskerTransition::none: return "none";
    case AskerTransition::retry_fired_unarmed: return "retry_fired_unarmed";
    case AskerTransition::link_started: return "link_started";
    case AskerTransition::definition_old: return "definition_old";
    case AskerTransition::definition_adopted: return "definition_adopted";
    case AskerTransition::answer_stale: return "answer_stale";
    case AskerTransition::answer_applied: return "answer_applied";
    case AskerTransition::answer_unexpected: return "answer_unexpected";
    case AskerTransition::refusal_stale: return "refusal_stale";
    case AskerTransition::refusal_wait: return "refusal_wait";
    case AskerTransition::refusal_unexpected: return "refusal_unexpected";
    case AskerTransition::unsupported_stale: return "unsupported_stale";
    case AskerTransition::unsupported_fall_back: return "unsupported_fall_back";
    case AskerTransition::unsupported_at_base: return "unsupported_at_base";
    case AskerTransition::unsupported_unexpected: return "unsupported_unexpected";
    case AskerTransition::retry_round: return "retry_round";
    case AskerTransition::retry_not_asking: return "retry_not_asking";
    }
    return "?";
}

/// The Asker machine's variables.
struct AskerVars {
    /// the schema version this side's tables are at (0: no definition yet)
    std::uint32_t have = 0;
    /// the schema version the rows held were read under
    std::uint32_t rows = 0;
    /// the round in progress, or the last one
    RoundId round = 0;
    /// an answer to `round` is still wanted
    bool round_open = false;
    /// the protocol version this side is offering
    std::uint8_t wire_version = 10;
    /// timer retry is running. An answer is wanted and has not come.
    bool retry_armed = false;
};

/// Facts about an event that the Asker machine's guards read.
struct AskerInput {
    std::uint32_t version{};  ///< the schema version a definition brings, or a message names
    std::uint8_t proto{};  ///< the version the message was written at
    bool has_round{};  ///< the wire message carried round
    RoundId round{};  ///< the round this answers
    bool has_version{};  ///< the wire message carried version
    bool has_refused{};  ///< the wire message carried refused
    std::uint8_t refused{};  ///< the protocol version it refuses
};

enum class AskerCmdKind : std::uint8_t {
    apply_rows,  ///< apply the rows the answer carries
    ask_system_channel,  ///< start a round on the system channel, to fetch the definition
    arm_retry,  ///< start timer retry (again, if it is running)
    disarm_retry,  ///< stop timer retry
};

/// A command the executor must carry out after a step.
struct AskerCmd {
    AskerCmdKind kind;
};

/// The result of one step: where the machine goes and what the executor
/// must do. Nothing is committed until the executor has run `cmds`.
struct AskerStep {
    AskerState next{};
    AskerVars vars;
    AskerTransition transition = AskerTransition::none;
    std::vector<AskerCmd> cmds;
    std::vector<Msg> sends;
    LogLevel log_level = LogLevel::Debug;
    const char* log = nullptr;
};

/// One step of the Asker machine. `fx` supplies the effects and externs the
/// definition names; everything else is decided here.
template <class Fx>
AskerStep asker_step(AskerState state, const AskerVars& v, AskerEvent event,
                     const AskerInput& msg, Fx& fx) {
    using S = AskerState;
    AskerStep step;
    step.next = state;
    step.vars = v;
    (void)msg; (void)fx;
    std::optional<RoundId> saved_fresh_round;
    auto read_fresh_round = [&]() { if (!saved_fresh_round) saved_fresh_round = fx.fresh_round(); return *saved_fresh_round; };
    switch (event) {
    case AskerEvent::link_up:
        {
            step.transition = AskerTransition::link_started;
            step.next = S::Asking;
            step.vars.round = read_fresh_round();
            step.vars.round_open = true;
            step.vars.retry_armed = true;
            step.cmds.push_back({AskerCmdKind::arm_retry});
            step.sends.push_back(Msg{MsgType::round_request, static_cast<std::uint8_t>(v.wire_version), static_cast<RoundId>(step.vars.round), static_cast<std::uint32_t>((v.wire_version >= 10) ? v.have : 0), static_cast<std::uint8_t>(0)});
            return step;
        }
        break;
    case AskerEvent::definition_arrived:
        if (msg.version <= v.have) {
            step.transition = AskerTransition::definition_old;
            return step;
        }
        {
            step.transition = AskerTransition::definition_adopted;
            step.next = S::Asking;
            step.vars.have = msg.version;
            step.vars.round = read_fresh_round();
            step.vars.round_open = true;
            step.vars.retry_armed = true;
            step.cmds.push_back({AskerCmdKind::arm_retry});
            step.sends.push_back(Msg{MsgType::round_request, static_cast<std::uint8_t>(v.wire_version), static_cast<RoundId>(step.vars.round), static_cast<std::uint32_t>((v.wire_version >= 10) ? step.vars.have : 0), static_cast<std::uint8_t>(0)});
            return step;
        }
        break;
    case AskerEvent::recv_round_answer:
        if (((msg.round != v.round) || !(v.round_open))) {
            step.transition = AskerTransition::answer_stale;
            return step;
        }
        if (state == S::Asking) {
            step.transition = AskerTransition::answer_applied;
            step.next = S::Live;
            step.vars.rows = msg.version;
            step.vars.round_open = false;
            step.vars.retry_armed = false;
            step.cmds.push_back({AskerCmdKind::apply_rows});
            step.cmds.push_back({AskerCmdKind::disarm_retry});
            return step;
        }
        {
            step.transition = AskerTransition::answer_unexpected;
            return step;
        }
        break;
    case AskerEvent::recv_version_refusal:
        if (((msg.round != v.round) || !(v.round_open))) {
            step.transition = AskerTransition::refusal_stale;
            return step;
        }
        if (state == S::Asking) {
            step.transition = AskerTransition::refusal_wait;
            step.next = S::Waiting;
            step.vars.round_open = false;
            step.vars.retry_armed = false;
            step.cmds.push_back({AskerCmdKind::ask_system_channel});
            step.cmds.push_back({AskerCmdKind::disarm_retry});
            return step;
        }
        {
            step.transition = AskerTransition::refusal_unexpected;
            return step;
        }
        break;
    case AskerEvent::recv_unsupported:
        if (msg.refused != v.wire_version) {
            step.transition = AskerTransition::unsupported_stale;
            return step;
        }
        if ((state == S::Asking) && (v.wire_version > 9)) {
            step.transition = AskerTransition::unsupported_fall_back;
            step.next = S::Asking;
            step.vars.wire_version = 9;
            step.vars.round = read_fresh_round();
            step.vars.round_open = true;
            step.vars.retry_armed = true;
            step.cmds.push_back({AskerCmdKind::arm_retry});
            step.sends.push_back(Msg{MsgType::round_request, static_cast<std::uint8_t>(step.vars.wire_version), static_cast<RoundId>(step.vars.round), static_cast<std::uint32_t>((step.vars.wire_version >= 10) ? v.have : 0), static_cast<std::uint8_t>(0)});
            return step;
        }
        if (state == S::Asking) {
            step.transition = AskerTransition::unsupported_at_base;
            step.next = S::Held;
            step.vars.round_open = false;
            step.vars.retry_armed = false;
            step.cmds.push_back({AskerCmdKind::disarm_retry});
            return step;
        }
        {
            step.transition = AskerTransition::unsupported_unexpected;
            return step;
        }
        break;
    case AskerEvent::retry_fired:
        if (!(v.retry_armed)) {
            step.transition = AskerTransition::retry_fired_unarmed;
            return step;
        }
        if (state == S::Asking) {
            step.transition = AskerTransition::retry_round;
            step.next = S::Asking;
            step.vars.round = read_fresh_round();
            step.vars.round_open = true;
            step.vars.retry_armed = true;
            step.cmds.push_back({AskerCmdKind::arm_retry});
            step.sends.push_back(Msg{MsgType::round_request, static_cast<std::uint8_t>(v.wire_version), static_cast<RoundId>(step.vars.round), static_cast<std::uint32_t>((v.wire_version >= 10) ? v.have : 0), static_cast<std::uint8_t>(0)});
            return step;
        }
        {
            step.transition = AskerTransition::retry_not_asking;
            step.vars.retry_armed = false;
            return step;
        }
        break;
    }
    return step;
}

inline const char* asker_state_name(AskerState s) {
    switch (s) {
    case AskerState::Idle: return "Idle";
    case AskerState::Asking: return "Asking";
    case AskerState::Waiting: return "Waiting";
    case AskerState::Live: return "Live";
    case AskerState::Held: return "Held";
    }
    return "?";
}

inline const char* event_name(AskerEvent e) {
    switch (e) {
    case AskerEvent::link_up: return "link_up";
    case AskerEvent::definition_arrived: return "definition_arrived";
    case AskerEvent::recv_round_answer: return "recv_round_answer";
    case AskerEvent::recv_version_refusal: return "recv_version_refusal";
    case AskerEvent::recv_unsupported: return "recv_unsupported";
    case AskerEvent::retry_fired: return "retry_fired";
    }
    return "?";
}

inline const char* cmd_name(AskerCmdKind k) {
    switch (k) {
    case AskerCmdKind::apply_rows: return "apply_rows";
    case AskerCmdKind::ask_system_channel: return "ask_system_channel";
    case AskerCmdKind::arm_retry: return "arm_retry";
    case AskerCmdKind::disarm_retry: return "disarm_retry";
    }
    return "?";
}

/// `fx` for a recorded step: passes every call through and keeps what it
/// returned. An effect the step did not consult stays "-", an extern 0.
template <class Fx>
struct AskerTraced {
    Fx& fx;
    std::string ran{}, calls{};
    RoundId fresh_round_seen{};
    RoundId fresh_round() { if (!calls.empty()) calls += ", "; calls += "\"fresh_round\""; return fresh_round_seen = fx.fresh_round(); }
};

inline void asker_trace_vars(std::string& r, const AskerVars& v) {
    r += "[";
    r += "have |-> "; detail::trace_int(r, static_cast<std::int64_t>(v.have));
    r += ", rows |-> "; detail::trace_int(r, static_cast<std::int64_t>(v.rows));
    r += ", round |-> "; detail::trace_round(r, v.round);
    r += ", round_open |-> "; detail::trace_bool(r, v.round_open);
    r += ", wire_version |-> "; detail::trace_int(r, static_cast<std::int64_t>(v.wire_version));
    r += ", retry_armed |-> "; detail::trace_bool(r, v.retry_armed);
    r += "]";
}

/// One step as a TLA+ record: what went in, what the effects and externs
/// returned, and what came out.
template <class Fx>
std::string asker_trace_record(AskerState state, const AskerVars& v, AskerEvent event,
        const AskerInput& msg, const AskerTraced<Fx>& fx, const AskerStep& step) {
    std::string r = "[state |-> \"";
    r += asker_state_name(state);
    r += "\", v |-> "; asker_trace_vars(r, v);
    r += ", event |-> \""; r += event_name(event);
    r += "\", msg |-> [";
    r += "version |-> "; detail::trace_int(r, static_cast<std::int64_t>(msg.version));
    r += ", proto |-> "; detail::trace_int(r, static_cast<std::int64_t>(msg.proto));
    r += ", has_round |-> "; detail::trace_bool(r, msg.has_round);
    r += ", round |-> "; detail::trace_round(r, msg.round);
    r += ", has_version |-> "; detail::trace_bool(r, msg.has_version);
    r += ", has_refused |-> "; detail::trace_bool(r, msg.has_refused);
    r += ", refused |-> "; detail::trace_int(r, static_cast<std::int64_t>(msg.refused));
    r += "], fx |-> [";
    r += "fresh_round |-> "; detail::trace_round(r, fx.fresh_round_seen);
    r += "], next |-> \""; r += asker_state_name(step.next);
    r += "\", vars |-> "; asker_trace_vars(r, step.vars);
    r += ", cmds |-> <<";
    for (std::size_t i = 0; i < step.cmds.size(); ++i) {
        r += i ? ", \"" : "\""; r += cmd_name(step.cmds[i].kind); r += "\"";
    }
    r += ">>, sends |-> <<";
    for (std::size_t i = 0; i < step.sends.size(); ++i) {
        if (i) r += ", ";
        trace_msg(r, step.sends[i]);
    }

    r += ">>, ran |-> <<" + fx.ran + ">>, calls |-> <<" + fx.calls + ">>, args |-> <<";

    r += ">>, log |-> <<";
    if (step.log) r += std::to_string(static_cast<int>(step.log_level)) + ", " + detail::trace_hex(step.log);
    r += ">>, transition |-> \""; r += transition_name(step.transition);
    r += "\"]";
    return r;
}

/// asker_step, recorded when a trace sink is set (a test seam).
template <class Fx>
AskerStep asker_step_traced(AskerState state, const AskerVars& v, AskerEvent event,
        const AskerInput& msg, Fx& fx) {
    if (!detail::machine_trace) return asker_step(state, v, event, msg, fx);
    AskerTraced<Fx> traced{fx};
    auto step = asker_step(state, v, event, msg, traced);
    detail::machine_trace("Asker", asker_trace_record(state, v, event, msg, traced, step));
    return step;
}

/// The event and facts a received message is to the Asker machine. False
/// for a message that is not sent to it.
inline bool asker_from_message(const Msg& m, AskerEvent& event, AskerInput& in) {
    in = {};
    switch (m.type) {
    case MsgType::round_answer:
        event = AskerEvent::recv_round_answer;
        in.proto = m.proto;
        in.has_round = true;
        if (in.has_round)         in.round = m.round;
        in.has_version = m.proto >= 10;
        if (in.has_version)         in.version = m.version;
        return true;
    case MsgType::version_refusal:
        event = AskerEvent::recv_version_refusal;
        in.proto = m.proto;
        in.has_round = true;
        if (in.has_round)         in.round = m.round;
        in.has_version = true;
        if (in.has_version)         in.version = m.version;
        return true;
    case MsgType::unsupported:
        event = AskerEvent::recv_unsupported;
        in.proto = m.proto;
        in.has_refused = true;
        if (in.has_refused)         in.refused = m.refused;
        return true;
    default:
        return false;
    }
}

// Answerer session machine. Generated from machines/answerer.yaml.

enum class AnswererState : std::uint8_t { Serving };

inline constexpr auto answerer_initial_state = AnswererState::Serving;

enum class AnswererEvent : std::uint8_t {
    schema_changed,  ///< the application changed the schema
    recv_round_request,  ///< start a round; at version 10 it names the schema version the rows need
};

/// Which transition a step took. `none` means the event had no
/// transition and was dropped.
enum class AnswererTransition : std::uint8_t {
    none,
    schema_moved,
    request_too_new,
    request_at_another_version,
    request_answered,
};

inline const char* transition_name(AnswererTransition t) {
    switch (t) {
    case AnswererTransition::none: return "none";
    case AnswererTransition::schema_moved: return "schema_moved";
    case AnswererTransition::request_too_new: return "request_too_new";
    case AnswererTransition::request_at_another_version: return "request_at_another_version";
    case AnswererTransition::request_answered: return "request_answered";
    }
    return "?";
}

/// The Answerer machine's variables.
struct AnswererVars {
    /// the schema version of its tables
    std::uint32_t version = 1;
    /// the newest protocol version this peer speaks
    std::uint8_t max_proto = 10;
};

/// Facts about an event that the Answerer machine's guards read.
struct AnswererInput {
    std::uint8_t proto{};  ///< the version the message was written at
    bool has_round{};  ///< the wire message carried round
    RoundId round{};  ///< the round this starts
    bool has_version{};  ///< the wire message carried version
    std::uint32_t version{};  ///< the schema version the asker's tables are at
};

enum class AnswererCmdKind : std::uint8_t {
};

/// A command the executor must carry out after a step.
struct AnswererCmd {
    AnswererCmdKind kind;
};

/// The result of one step: where the machine goes and what the executor
/// must do. Nothing is committed until the executor has run `cmds`.
struct AnswererStep {
    AnswererState next{};
    AnswererVars vars;
    AnswererTransition transition = AnswererTransition::none;
    std::vector<AnswererCmd> cmds;
    std::vector<Msg> sends;
    LogLevel log_level = LogLevel::Debug;
    const char* log = nullptr;
};

/// One step of the Answerer machine. `fx` supplies the effects and externs the
/// definition names; everything else is decided here.
template <class Fx>
AnswererStep answerer_step(AnswererState state, const AnswererVars& v, AnswererEvent event,
                           const AnswererInput& msg, Fx& fx) {
    using S = AnswererState;
    AnswererStep step;
    step.next = state;
    step.vars = v;
    (void)msg; (void)fx;
    switch (event) {
    case AnswererEvent::schema_changed:
        {
            step.transition = AnswererTransition::schema_moved;
            step.vars.version = add_u32(v.version, 1);
            return step;
        }
        break;
    case AnswererEvent::recv_round_request:
        if (msg.proto > v.max_proto) {
            step.transition = AnswererTransition::request_too_new;
            step.sends.push_back(Msg{MsgType::unsupported, static_cast<std::uint8_t>(v.max_proto), static_cast<RoundId>(0), static_cast<std::uint32_t>(0), static_cast<std::uint8_t>(msg.proto)});
            return step;
        }
        if ((msg.proto >= 10) && (msg.version != v.version)) {
            step.transition = AnswererTransition::request_at_another_version;
            step.sends.push_back(Msg{MsgType::version_refusal, static_cast<std::uint8_t>(msg.proto), static_cast<RoundId>(msg.round), static_cast<std::uint32_t>(v.version), static_cast<std::uint8_t>(0)});
            return step;
        }
        {
            step.transition = AnswererTransition::request_answered;
            step.sends.push_back(Msg{MsgType::round_answer, static_cast<std::uint8_t>(msg.proto), static_cast<RoundId>(msg.round), static_cast<std::uint32_t>((msg.proto >= 10) ? v.version : 0), static_cast<std::uint8_t>(0)});
            return step;
        }
        break;
    }
    return step;
}

inline const char* answerer_state_name(AnswererState s) {
    switch (s) {
    case AnswererState::Serving: return "Serving";
    }
    return "?";
}

inline const char* event_name(AnswererEvent e) {
    switch (e) {
    case AnswererEvent::schema_changed: return "schema_changed";
    case AnswererEvent::recv_round_request: return "recv_round_request";
    }
    return "?";
}

inline const char* cmd_name(AnswererCmdKind k) {
    switch (k) {
    }
    return "?";
}

/// `fx` for a recorded step: passes every call through and keeps what it
/// returned. An effect the step did not consult stays "-", an extern 0.
template <class Fx>
struct AnswererTraced {
    Fx& fx;
    std::string ran{}, calls{};
};

inline void answerer_trace_vars(std::string& r, const AnswererVars& v) {
    r += "[";
    r += "version |-> "; detail::trace_int(r, static_cast<std::int64_t>(v.version));
    r += ", max_proto |-> "; detail::trace_int(r, static_cast<std::int64_t>(v.max_proto));
    r += "]";
}

/// One step as a TLA+ record: what went in, what the effects and externs
/// returned, and what came out.
template <class Fx>
std::string answerer_trace_record(AnswererState state, const AnswererVars& v, AnswererEvent event,
        const AnswererInput& msg, const AnswererTraced<Fx>& fx, const AnswererStep& step) {
    std::string r = "[state |-> \"";
    r += answerer_state_name(state);
    r += "\", v |-> "; answerer_trace_vars(r, v);
    r += ", event |-> \""; r += event_name(event);
    r += "\", msg |-> [";
    r += "proto |-> "; detail::trace_int(r, static_cast<std::int64_t>(msg.proto));
    r += ", has_round |-> "; detail::trace_bool(r, msg.has_round);
    r += ", round |-> "; detail::trace_round(r, msg.round);
    r += ", has_version |-> "; detail::trace_bool(r, msg.has_version);
    r += ", version |-> "; detail::trace_int(r, static_cast<std::int64_t>(msg.version));
    r += "], fx |-> [";
    (void)fx;
    r += "key \\in {} |-> key";
    r += "], next |-> \""; r += answerer_state_name(step.next);
    r += "\", vars |-> "; answerer_trace_vars(r, step.vars);
    r += ", cmds |-> <<";
    for (std::size_t i = 0; i < step.cmds.size(); ++i) {
        r += i ? ", \"" : "\""; r += cmd_name(step.cmds[i].kind); r += "\"";
    }
    r += ">>, sends |-> <<";
    for (std::size_t i = 0; i < step.sends.size(); ++i) {
        if (i) r += ", ";
        trace_msg(r, step.sends[i]);
    }

    r += ">>, ran |-> <<" + fx.ran + ">>, calls |-> <<" + fx.calls + ">>, args |-> <<";

    r += ">>, log |-> <<";
    if (step.log) r += std::to_string(static_cast<int>(step.log_level)) + ", " + detail::trace_hex(step.log);
    r += ">>, transition |-> \""; r += transition_name(step.transition);
    r += "\"]";
    return r;
}

/// answerer_step, recorded when a trace sink is set (a test seam).
template <class Fx>
AnswererStep answerer_step_traced(AnswererState state, const AnswererVars& v, AnswererEvent event,
        const AnswererInput& msg, Fx& fx) {
    if (!detail::machine_trace) return answerer_step(state, v, event, msg, fx);
    AnswererTraced<Fx> traced{fx};
    auto step = answerer_step(state, v, event, msg, traced);
    detail::machine_trace("Answerer", answerer_trace_record(state, v, event, msg, traced, step));
    return step;
}

/// The event and facts a received message is to the Answerer machine. False
/// for a message that is not sent to it.
inline bool answerer_from_message(const Msg& m, AnswererEvent& event, AnswererInput& in) {
    in = {};
    switch (m.type) {
    case MsgType::round_request:
        event = AnswererEvent::recv_round_request;
        in.proto = m.proto;
        in.has_round = true;
        if (in.has_round)         in.round = m.round;
        in.has_version = m.proto >= 10;
        if (in.has_version)         in.version = m.version;
        return true;
    default:
        return false;
    }
}

} // namespace machine

} // namespace rounds
