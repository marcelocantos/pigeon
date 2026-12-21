// Generated from pairingceremony.yaml by machgen. Do not edit: change the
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

namespace pairingceremony {

using Seq = std::int64_t;
using RoundId = std::uint64_t;
enum class LogLevel : std::uint8_t { Debug, Info, Warn, Error };
enum class Sym : std::uint8_t { psk, pairing_secret, is_true, accept, reject, responder_static, none, is_false };
inline const char* sym_name(Sym s) {
    switch (s) {
    case Sym::psk: return "psk";
    case Sym::pairing_secret: return "pairing_secret";
    case Sym::is_true: return "is_true";
    case Sym::accept: return "accept";
    case Sym::reject: return "reject";
    case Sym::responder_static: return "responder_static";
    case Sym::none: return "none";
    case Sym::is_false: return "is_false";
    }
    return "?";
}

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
inline void trace_sym(std::string& r, Sym s) { r += '"'; r += sym_name(s); r += '"'; }
} // namespace detail

/// Which message a record is.
enum class MsgType : std::uint8_t {
    none,
    message1,  ///< Initiator to Responder: Noise message 1 "-> e, es, s, ss" whose payload is the relay's admission challenge R: initiator ephemeral (cleartext), encrypted initiator static key and encrypted R; exactly 128 bytes
    message2,  ///< Responder to Initiator: Noise message 2 "<- e, ee, se, psk": responder ephemeral (cleartext) and the encrypted 32-byte pairing secret; exactly 80 bytes
    confirm,  ///< Initiator to Responder: confirm record: the first primary-stream record from the initiator, data type, empty plaintext; exactly 17 bytes (section 7)
    accept_to_initiator,  ///< Responder to Initiator: verdict record 0x01 (accept): the responder's first primary-stream record (counter 0)
    reject_to_initiator,  ///< Responder to Initiator: verdict record 0x00 (reject): the responder's first primary-stream record (counter 0)
    accept_to_responder,  ///< Initiator to Responder: verdict record 0x01 (accept): the initiator's second primary-stream record (counter 1)
    reject_to_responder,  ///< Initiator to Responder: verdict record 0x00 (reject): the initiator's second primary-stream record (counter 1)
};

inline const char* msg_name(MsgType t) {
    switch (t) {
    case MsgType::none: return "none";
    case MsgType::message1: return "message1";
    case MsgType::message2: return "message2";
    case MsgType::confirm: return "confirm";
    case MsgType::accept_to_initiator: return "accept_to_initiator";
    case MsgType::reject_to_initiator: return "reject_to_initiator";
    case MsgType::accept_to_responder: return "accept_to_responder";
    case MsgType::reject_to_responder: return "reject_to_responder";
    }
    return "?";
}

/// A message: one record with every field any message has. The fields a
/// message does not define, or that its version does not carry, are zero.
struct Msg {
    MsgType type = MsgType::none;
    bool operator==(const Msg&) const = default;
};

inline void trace_msg(std::string& r, const Msg& m) {
    r += "[type |-> \""; r += msg_name(m.type); r += "\"";
    r += "]";
}

namespace machine {

// Responder session machine. Generated from machines/responder.yaml.

enum class ResponderState : std::uint8_t { Idle, RegisteringRelay, WaitingForMessage1, AwaitingConfirm, AwaitingUserVerdict, AwaitingPeerVerdict, Rejected, Paired, Aborted };

inline constexpr auto responder_initial_state = ResponderState::Idle;

enum class ResponderEvent : std::uint8_t {
    pair_begin,  ///< pair_begin
    relay_registered,  ///< relay_registered
    user_accept,  ///< user_accept
    user_reject,  ///< user_reject
    abort,  ///< abort
    recv_message1,  ///< Noise message 1 "-> e, es, s, ss" whose payload is the relay's admission challenge R: initiator ephemeral (cleartext), encrypted initiator static key and encrypted R; exactly 128 bytes
    recv_confirm,  ///< confirm record: the first primary-stream record from the initiator, data type, empty plaintext; exactly 17 bytes (section 7)
    recv_accept_to_responder,  ///< verdict record 0x01 (accept): the initiator's second primary-stream record (counter 1)
    recv_reject_to_responder,  ///< verdict record 0x00 (reject): the initiator's second primary-stream record (counter 1)
};

/// Which transition a step took. `none` means the event had no
/// transition and was dropped.
enum class ResponderTransition : std::uint8_t {
    none,
    idle_pair_begin,
    registering_relay_relay_registered,
    waiting_for_message1_recv_message1,
    awaiting_confirm_recv_confirm,
    awaiting_user_verdict_user_accept,
    awaiting_user_verdict_user_reject,
    awaiting_peer_verdict_recv_accept_to_responder,
    awaiting_peer_verdict_recv_reject_to_responder,
    registering_relay_abort,
    waiting_for_message1_abort,
    awaiting_confirm_abort,
    awaiting_user_verdict_abort,
    awaiting_peer_verdict_abort,
};

inline const char* transition_name(ResponderTransition t) {
    switch (t) {
    case ResponderTransition::none: return "none";
    case ResponderTransition::idle_pair_begin: return "idle_pair_begin";
    case ResponderTransition::registering_relay_relay_registered: return "registering_relay_relay_registered";
    case ResponderTransition::waiting_for_message1_recv_message1: return "waiting_for_message1_recv_message1";
    case ResponderTransition::awaiting_confirm_recv_confirm: return "awaiting_confirm_recv_confirm";
    case ResponderTransition::awaiting_user_verdict_user_accept: return "awaiting_user_verdict_user_accept";
    case ResponderTransition::awaiting_user_verdict_user_reject: return "awaiting_user_verdict_user_reject";
    case ResponderTransition::awaiting_peer_verdict_recv_accept_to_responder: return "awaiting_peer_verdict_recv_accept_to_responder";
    case ResponderTransition::awaiting_peer_verdict_recv_reject_to_responder: return "awaiting_peer_verdict_recv_reject_to_responder";
    case ResponderTransition::registering_relay_abort: return "registering_relay_abort";
    case ResponderTransition::waiting_for_message1_abort: return "waiting_for_message1_abort";
    case ResponderTransition::awaiting_confirm_abort: return "awaiting_confirm_abort";
    case ResponderTransition::awaiting_user_verdict_abort: return "awaiting_user_verdict_abort";
    case ResponderTransition::awaiting_peer_verdict_abort: return "awaiting_peer_verdict_abort";
    }
    return "?";
}

/// The Responder machine's variables.
struct ResponderVars {
    /// one-time psk the responder minted into the token
    Sym responder_token_psk = Sym::none;
    /// has a confirm record verified (consuming the psk)?
    Sym responder_psk_consumed = Sym::is_false;
    /// pairing secret the responder sent in message 2
    Sym responder_secret = Sym::none;
    /// the responder user's verdict
    Sym responder_verdict = Sym::none;
    /// the initiator's verdict as the responder received it
    Sym responder_peer_verdict = Sym::none;
};

/// Facts about an event that the Responder machine's guards read.
struct ResponderInput {
};

enum class ResponderCmdKind : std::uint8_t {
    register_relay,  ///< register_relay
    mint_token,  ///< mint_token
    write_message2,  ///< write_message2
    verify_confirm,  ///< verify_confirm
    store_record,  ///< store_record
};

/// A command the executor must carry out after a step.
struct ResponderCmd {
    ResponderCmdKind kind;
};

/// The result of one step: where the machine goes and what the executor
/// must do. Nothing is committed until the executor has run `cmds`.
struct ResponderStep {
    ResponderState next{};
    ResponderVars vars;
    ResponderTransition transition = ResponderTransition::none;
    std::vector<ResponderCmd> cmds;
    std::vector<Msg> sends;
    LogLevel log_level = LogLevel::Debug;
    const char* log = nullptr;
};

/// One step of the Responder machine. `fx` supplies the effects and externs the
/// definition names; everything else is decided here.
template <class Fx>
ResponderStep responder_step(ResponderState state, const ResponderVars& v, ResponderEvent event,
                             const ResponderInput& msg, Fx& fx) {
    using S = ResponderState;
    ResponderStep step;
    step.next = state;
    step.vars = v;
    (void)msg; (void)fx;
    switch (event) {
    case ResponderEvent::pair_begin:
        if (state == S::Idle) {
            step.transition = ResponderTransition::idle_pair_begin;
            step.next = S::RegisteringRelay;
            step.cmds.push_back({ResponderCmdKind::register_relay});
            return step;
        }
        break;
    case ResponderEvent::relay_registered:
        if (state == S::RegisteringRelay) {
            step.transition = ResponderTransition::registering_relay_relay_registered;
            step.next = S::WaitingForMessage1;
            step.vars.responder_token_psk = Sym::psk;
            step.cmds.push_back({ResponderCmdKind::mint_token});
            return step;
        }
        break;
    case ResponderEvent::user_accept:
        if (state == S::AwaitingUserVerdict) {
            step.transition = ResponderTransition::awaiting_user_verdict_user_accept;
            step.next = S::AwaitingPeerVerdict;
            step.vars.responder_verdict = Sym::accept;
            step.sends.push_back(Msg{MsgType::accept_to_initiator});
            return step;
        }
        break;
    case ResponderEvent::user_reject:
        if (state == S::AwaitingUserVerdict) {
            step.transition = ResponderTransition::awaiting_user_verdict_user_reject;
            step.next = S::Rejected;
            step.vars.responder_verdict = Sym::reject;
            step.sends.push_back(Msg{MsgType::reject_to_initiator});
            return step;
        }
        break;
    case ResponderEvent::abort:
        if (state == S::RegisteringRelay) {
            step.transition = ResponderTransition::registering_relay_abort;
            step.next = S::Aborted;
            return step;
        }
        if (state == S::WaitingForMessage1) {
            step.transition = ResponderTransition::waiting_for_message1_abort;
            step.next = S::Aborted;
            return step;
        }
        if (state == S::AwaitingConfirm) {
            step.transition = ResponderTransition::awaiting_confirm_abort;
            step.next = S::Aborted;
            return step;
        }
        if (state == S::AwaitingUserVerdict) {
            step.transition = ResponderTransition::awaiting_user_verdict_abort;
            step.next = S::Aborted;
            return step;
        }
        if (state == S::AwaitingPeerVerdict) {
            step.transition = ResponderTransition::awaiting_peer_verdict_abort;
            step.next = S::Aborted;
            return step;
        }
        break;
    case ResponderEvent::recv_message1:
        if (state == S::WaitingForMessage1) {
            step.transition = ResponderTransition::waiting_for_message1_recv_message1;
            step.next = S::AwaitingConfirm;
            step.vars.responder_secret = Sym::pairing_secret;
            step.cmds.push_back({ResponderCmdKind::write_message2});
            step.sends.push_back(Msg{MsgType::message2});
            return step;
        }
        break;
    case ResponderEvent::recv_confirm:
        if (state == S::AwaitingConfirm) {
            step.transition = ResponderTransition::awaiting_confirm_recv_confirm;
            step.next = S::AwaitingUserVerdict;
            step.vars.responder_psk_consumed = Sym::is_true;
            step.cmds.push_back({ResponderCmdKind::verify_confirm});
            return step;
        }
        break;
    case ResponderEvent::recv_accept_to_responder:
        if (state == S::AwaitingPeerVerdict) {
            step.transition = ResponderTransition::awaiting_peer_verdict_recv_accept_to_responder;
            step.next = S::Paired;
            step.vars.responder_peer_verdict = Sym::accept;
            step.cmds.push_back({ResponderCmdKind::store_record});
            return step;
        }
        break;
    case ResponderEvent::recv_reject_to_responder:
        if (state == S::AwaitingPeerVerdict) {
            step.transition = ResponderTransition::awaiting_peer_verdict_recv_reject_to_responder;
            step.next = S::Rejected;
            step.vars.responder_peer_verdict = Sym::reject;
            return step;
        }
        break;
    }
    return step;
}

inline const char* responder_state_name(ResponderState s) {
    switch (s) {
    case ResponderState::Idle: return "Idle";
    case ResponderState::RegisteringRelay: return "RegisteringRelay";
    case ResponderState::WaitingForMessage1: return "WaitingForMessage1";
    case ResponderState::AwaitingConfirm: return "AwaitingConfirm";
    case ResponderState::AwaitingUserVerdict: return "AwaitingUserVerdict";
    case ResponderState::AwaitingPeerVerdict: return "AwaitingPeerVerdict";
    case ResponderState::Rejected: return "Rejected";
    case ResponderState::Paired: return "Paired";
    case ResponderState::Aborted: return "Aborted";
    }
    return "?";
}

inline const char* event_name(ResponderEvent e) {
    switch (e) {
    case ResponderEvent::pair_begin: return "pair_begin";
    case ResponderEvent::relay_registered: return "relay_registered";
    case ResponderEvent::user_accept: return "user_accept";
    case ResponderEvent::user_reject: return "user_reject";
    case ResponderEvent::abort: return "abort";
    case ResponderEvent::recv_message1: return "recv_message1";
    case ResponderEvent::recv_confirm: return "recv_confirm";
    case ResponderEvent::recv_accept_to_responder: return "recv_accept_to_responder";
    case ResponderEvent::recv_reject_to_responder: return "recv_reject_to_responder";
    }
    return "?";
}

inline const char* cmd_name(ResponderCmdKind k) {
    switch (k) {
    case ResponderCmdKind::register_relay: return "register_relay";
    case ResponderCmdKind::mint_token: return "mint_token";
    case ResponderCmdKind::write_message2: return "write_message2";
    case ResponderCmdKind::verify_confirm: return "verify_confirm";
    case ResponderCmdKind::store_record: return "store_record";
    }
    return "?";
}

/// `fx` for a recorded step: passes every call through and keeps what it
/// returned. An effect the step did not consult stays "-", an extern 0.
template <class Fx>
struct ResponderTraced {
    Fx& fx;
    std::string ran{}, calls{};
};

inline void responder_trace_vars(std::string& r, const ResponderVars& v) {
    r += "[";
    r += "responder_token_psk |-> "; detail::trace_sym(r, v.responder_token_psk);
    r += ", responder_psk_consumed |-> "; detail::trace_sym(r, v.responder_psk_consumed);
    r += ", responder_secret |-> "; detail::trace_sym(r, v.responder_secret);
    r += ", responder_verdict |-> "; detail::trace_sym(r, v.responder_verdict);
    r += ", responder_peer_verdict |-> "; detail::trace_sym(r, v.responder_peer_verdict);
    r += "]";
}

/// One step as a TLA+ record: what went in, what the effects and externs
/// returned, and what came out.
template <class Fx>
std::string responder_trace_record(ResponderState state, const ResponderVars& v, ResponderEvent event,
        const ResponderInput& msg, const ResponderTraced<Fx>& fx, const ResponderStep& step) {
    std::string r = "[state |-> \"";
    r += responder_state_name(state);
    r += "\", v |-> "; responder_trace_vars(r, v);
    r += ", event |-> \""; r += event_name(event);
    r += "\", msg |-> [";
    (void)msg;
    r += "key \\in {} |-> key";
    r += "], fx |-> [";
    (void)fx;
    r += "key \\in {} |-> key";
    r += "], next |-> \""; r += responder_state_name(step.next);
    r += "\", vars |-> "; responder_trace_vars(r, step.vars);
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

/// responder_step, recorded when a trace sink is set (a test seam).
template <class Fx>
ResponderStep responder_step_traced(ResponderState state, const ResponderVars& v, ResponderEvent event,
        const ResponderInput& msg, Fx& fx) {
    if (!detail::machine_trace) return responder_step(state, v, event, msg, fx);
    ResponderTraced<Fx> traced{fx};
    auto step = responder_step(state, v, event, msg, traced);
    detail::machine_trace("Responder", responder_trace_record(state, v, event, msg, traced, step));
    return step;
}

/// The event and facts a received message is to the Responder machine. False
/// for a message that is not sent to it.
inline bool responder_from_message(const Msg& m, ResponderEvent& event, ResponderInput& in) {
    in = {};
    switch (m.type) {
    case MsgType::message1:
        event = ResponderEvent::recv_message1;
        return true;
    case MsgType::confirm:
        event = ResponderEvent::recv_confirm;
        return true;
    case MsgType::accept_to_responder:
        event = ResponderEvent::recv_accept_to_responder;
        return true;
    case MsgType::reject_to_responder:
        event = ResponderEvent::recv_reject_to_responder;
        return true;
    default:
        return false;
    }
}

// Initiator session machine. Generated from machines/initiator.yaml.

enum class InitiatorState : std::uint8_t { Idle, ConnectingRelay, Aborted, AwaitingMessage2, AwaitingUserVerdict, AwaitingPeerVerdict, Rejected, Paired };

inline constexpr auto initiator_initial_state = InitiatorState::Idle;

enum class InitiatorEvent : std::uint8_t {
    token_accepted,  ///< token_accepted
    abort,  ///< abort
    relay_connected,  ///< relay_connected
    user_accept,  ///< user_accept
    user_reject,  ///< user_reject
    recv_message2,  ///< Noise message 2 "<- e, ee, se, psk": responder ephemeral (cleartext) and the encrypted 32-byte pairing secret; exactly 80 bytes
    recv_accept_to_initiator,  ///< verdict record 0x01 (accept): the responder's first primary-stream record (counter 0)
    recv_reject_to_initiator,  ///< verdict record 0x00 (reject): the responder's first primary-stream record (counter 0)
};

/// Which transition a step took. `none` means the event had no
/// transition and was dropped.
enum class InitiatorTransition : std::uint8_t {
    none,
    idle_token_accepted,
    idle_abort,
    connecting_relay_relay_connected,
    awaiting_message2_recv_message2,
    awaiting_user_verdict_user_accept,
    awaiting_user_verdict_user_reject,
    awaiting_peer_verdict_recv_accept_to_initiator,
    awaiting_peer_verdict_recv_reject_to_initiator,
    connecting_relay_abort,
    awaiting_message2_abort,
    awaiting_user_verdict_abort,
    awaiting_peer_verdict_abort,
};

inline const char* transition_name(InitiatorTransition t) {
    switch (t) {
    case InitiatorTransition::none: return "none";
    case InitiatorTransition::idle_token_accepted: return "idle_token_accepted";
    case InitiatorTransition::idle_abort: return "idle_abort";
    case InitiatorTransition::connecting_relay_relay_connected: return "connecting_relay_relay_connected";
    case InitiatorTransition::awaiting_message2_recv_message2: return "awaiting_message2_recv_message2";
    case InitiatorTransition::awaiting_user_verdict_user_accept: return "awaiting_user_verdict_user_accept";
    case InitiatorTransition::awaiting_user_verdict_user_reject: return "awaiting_user_verdict_user_reject";
    case InitiatorTransition::awaiting_peer_verdict_recv_accept_to_initiator: return "awaiting_peer_verdict_recv_accept_to_initiator";
    case InitiatorTransition::awaiting_peer_verdict_recv_reject_to_initiator: return "awaiting_peer_verdict_recv_reject_to_initiator";
    case InitiatorTransition::connecting_relay_abort: return "connecting_relay_abort";
    case InitiatorTransition::awaiting_message2_abort: return "awaiting_message2_abort";
    case InitiatorTransition::awaiting_user_verdict_abort: return "awaiting_user_verdict_abort";
    case InitiatorTransition::awaiting_peer_verdict_abort: return "awaiting_peer_verdict_abort";
    }
    return "?";
}

/// The Initiator machine's variables.
struct InitiatorVars {
    /// responder static key from the token
    Sym initiator_token_static = Sym::none;
    /// psk from the token
    Sym initiator_token_psk = Sym::none;
    /// the initiator user's verdict
    Sym initiator_verdict = Sym::none;
    /// the responder's verdict as the initiator received it
    Sym initiator_peer_verdict = Sym::none;
};

/// Facts about an event that the Initiator machine's guards read.
struct InitiatorInput {
};

enum class InitiatorCmdKind : std::uint8_t {
    decode_token,  ///< decode_token
    write_message1,  ///< write_message1
    read_message2,  ///< read_message2
    store_record,  ///< store_record
};

/// A command the executor must carry out after a step.
struct InitiatorCmd {
    InitiatorCmdKind kind;
};

/// The result of one step: where the machine goes and what the executor
/// must do. Nothing is committed until the executor has run `cmds`.
struct InitiatorStep {
    InitiatorState next{};
    InitiatorVars vars;
    InitiatorTransition transition = InitiatorTransition::none;
    std::vector<InitiatorCmd> cmds;
    std::vector<Msg> sends;
    LogLevel log_level = LogLevel::Debug;
    const char* log = nullptr;
};

/// One step of the Initiator machine. `fx` supplies the effects and externs the
/// definition names; everything else is decided here.
template <class Fx>
InitiatorStep initiator_step(InitiatorState state, const InitiatorVars& v, InitiatorEvent event,
                             const InitiatorInput& msg, Fx& fx) {
    using S = InitiatorState;
    InitiatorStep step;
    step.next = state;
    step.vars = v;
    (void)msg; (void)fx;
    switch (event) {
    case InitiatorEvent::token_accepted:
        if (state == S::Idle) {
            step.transition = InitiatorTransition::idle_token_accepted;
            step.next = S::ConnectingRelay;
            step.vars.initiator_token_static = Sym::responder_static;
            step.vars.initiator_token_psk = Sym::psk;
            step.cmds.push_back({InitiatorCmdKind::decode_token});
            return step;
        }
        break;
    case InitiatorEvent::abort:
        if (state == S::Idle) {
            step.transition = InitiatorTransition::idle_abort;
            step.next = S::Aborted;
            return step;
        }
        if (state == S::ConnectingRelay) {
            step.transition = InitiatorTransition::connecting_relay_abort;
            step.next = S::Aborted;
            return step;
        }
        if (state == S::AwaitingMessage2) {
            step.transition = InitiatorTransition::awaiting_message2_abort;
            step.next = S::Aborted;
            return step;
        }
        if (state == S::AwaitingUserVerdict) {
            step.transition = InitiatorTransition::awaiting_user_verdict_abort;
            step.next = S::Aborted;
            return step;
        }
        if (state == S::AwaitingPeerVerdict) {
            step.transition = InitiatorTransition::awaiting_peer_verdict_abort;
            step.next = S::Aborted;
            return step;
        }
        break;
    case InitiatorEvent::relay_connected:
        if (state == S::ConnectingRelay) {
            step.transition = InitiatorTransition::connecting_relay_relay_connected;
            step.next = S::AwaitingMessage2;
            step.cmds.push_back({InitiatorCmdKind::write_message1});
            step.sends.push_back(Msg{MsgType::message1});
            return step;
        }
        break;
    case InitiatorEvent::user_accept:
        if (state == S::AwaitingUserVerdict) {
            step.transition = InitiatorTransition::awaiting_user_verdict_user_accept;
            step.next = S::AwaitingPeerVerdict;
            step.vars.initiator_verdict = Sym::accept;
            step.sends.push_back(Msg{MsgType::accept_to_responder});
            return step;
        }
        break;
    case InitiatorEvent::user_reject:
        if (state == S::AwaitingUserVerdict) {
            step.transition = InitiatorTransition::awaiting_user_verdict_user_reject;
            step.next = S::Rejected;
            step.vars.initiator_verdict = Sym::reject;
            step.sends.push_back(Msg{MsgType::reject_to_responder});
            return step;
        }
        break;
    case InitiatorEvent::recv_message2:
        if (state == S::AwaitingMessage2) {
            step.transition = InitiatorTransition::awaiting_message2_recv_message2;
            step.next = S::AwaitingUserVerdict;
            step.cmds.push_back({InitiatorCmdKind::read_message2});
            step.sends.push_back(Msg{MsgType::confirm});
            return step;
        }
        break;
    case InitiatorEvent::recv_accept_to_initiator:
        if (state == S::AwaitingPeerVerdict) {
            step.transition = InitiatorTransition::awaiting_peer_verdict_recv_accept_to_initiator;
            step.next = S::Paired;
            step.vars.initiator_peer_verdict = Sym::accept;
            step.cmds.push_back({InitiatorCmdKind::store_record});
            return step;
        }
        break;
    case InitiatorEvent::recv_reject_to_initiator:
        if (state == S::AwaitingPeerVerdict) {
            step.transition = InitiatorTransition::awaiting_peer_verdict_recv_reject_to_initiator;
            step.next = S::Rejected;
            step.vars.initiator_peer_verdict = Sym::reject;
            return step;
        }
        break;
    }
    return step;
}

inline const char* initiator_state_name(InitiatorState s) {
    switch (s) {
    case InitiatorState::Idle: return "Idle";
    case InitiatorState::ConnectingRelay: return "ConnectingRelay";
    case InitiatorState::Aborted: return "Aborted";
    case InitiatorState::AwaitingMessage2: return "AwaitingMessage2";
    case InitiatorState::AwaitingUserVerdict: return "AwaitingUserVerdict";
    case InitiatorState::AwaitingPeerVerdict: return "AwaitingPeerVerdict";
    case InitiatorState::Rejected: return "Rejected";
    case InitiatorState::Paired: return "Paired";
    }
    return "?";
}

inline const char* event_name(InitiatorEvent e) {
    switch (e) {
    case InitiatorEvent::token_accepted: return "token_accepted";
    case InitiatorEvent::abort: return "abort";
    case InitiatorEvent::relay_connected: return "relay_connected";
    case InitiatorEvent::user_accept: return "user_accept";
    case InitiatorEvent::user_reject: return "user_reject";
    case InitiatorEvent::recv_message2: return "recv_message2";
    case InitiatorEvent::recv_accept_to_initiator: return "recv_accept_to_initiator";
    case InitiatorEvent::recv_reject_to_initiator: return "recv_reject_to_initiator";
    }
    return "?";
}

inline const char* cmd_name(InitiatorCmdKind k) {
    switch (k) {
    case InitiatorCmdKind::decode_token: return "decode_token";
    case InitiatorCmdKind::write_message1: return "write_message1";
    case InitiatorCmdKind::read_message2: return "read_message2";
    case InitiatorCmdKind::store_record: return "store_record";
    }
    return "?";
}

/// `fx` for a recorded step: passes every call through and keeps what it
/// returned. An effect the step did not consult stays "-", an extern 0.
template <class Fx>
struct InitiatorTraced {
    Fx& fx;
    std::string ran{}, calls{};
};

inline void initiator_trace_vars(std::string& r, const InitiatorVars& v) {
    r += "[";
    r += "initiator_token_static |-> "; detail::trace_sym(r, v.initiator_token_static);
    r += ", initiator_token_psk |-> "; detail::trace_sym(r, v.initiator_token_psk);
    r += ", initiator_verdict |-> "; detail::trace_sym(r, v.initiator_verdict);
    r += ", initiator_peer_verdict |-> "; detail::trace_sym(r, v.initiator_peer_verdict);
    r += "]";
}

/// One step as a TLA+ record: what went in, what the effects and externs
/// returned, and what came out.
template <class Fx>
std::string initiator_trace_record(InitiatorState state, const InitiatorVars& v, InitiatorEvent event,
        const InitiatorInput& msg, const InitiatorTraced<Fx>& fx, const InitiatorStep& step) {
    std::string r = "[state |-> \"";
    r += initiator_state_name(state);
    r += "\", v |-> "; initiator_trace_vars(r, v);
    r += ", event |-> \""; r += event_name(event);
    r += "\", msg |-> [";
    (void)msg;
    r += "key \\in {} |-> key";
    r += "], fx |-> [";
    (void)fx;
    r += "key \\in {} |-> key";
    r += "], next |-> \""; r += initiator_state_name(step.next);
    r += "\", vars |-> "; initiator_trace_vars(r, step.vars);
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

/// initiator_step, recorded when a trace sink is set (a test seam).
template <class Fx>
InitiatorStep initiator_step_traced(InitiatorState state, const InitiatorVars& v, InitiatorEvent event,
        const InitiatorInput& msg, Fx& fx) {
    if (!detail::machine_trace) return initiator_step(state, v, event, msg, fx);
    InitiatorTraced<Fx> traced{fx};
    auto step = initiator_step(state, v, event, msg, traced);
    detail::machine_trace("Initiator", initiator_trace_record(state, v, event, msg, traced, step));
    return step;
}

/// The event and facts a received message is to the Initiator machine. False
/// for a message that is not sent to it.
inline bool initiator_from_message(const Msg& m, InitiatorEvent& event, InitiatorInput& in) {
    in = {};
    switch (m.type) {
    case MsgType::message2:
        event = InitiatorEvent::recv_message2;
        return true;
    case MsgType::accept_to_initiator:
        event = InitiatorEvent::recv_accept_to_initiator;
        return true;
    case MsgType::reject_to_initiator:
        event = InitiatorEvent::recv_reject_to_initiator;
        return true;
    default:
        return false;
    }
}

} // namespace machine

} // namespace pairingceremony
