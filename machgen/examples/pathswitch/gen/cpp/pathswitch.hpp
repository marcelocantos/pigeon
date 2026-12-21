// Generated from pathswitch.yaml by machgen. Do not edit: change the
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

namespace pathswitch {

using Seq = std::int64_t;
using RoundId = std::uint64_t;
enum class LogLevel : std::uint8_t { Debug, Info, Warn, Error };
inline std::int32_t add_int(std::int32_t a, std::int32_t b) {
    constexpr auto hi = std::numeric_limits<std::int32_t>::max();
    constexpr auto lo = std::numeric_limits<std::int32_t>::lowest();
    if (b > 0 && a > hi - b) { return hi; }
    if (b < 0 && a < lo - b) { return lo; }
    return a + b;
}

enum class Sym : std::uint8_t { lan, ready, relay, none, pending, active, idle };
inline const char* sym_name(Sym s) {
    switch (s) {
    case Sym::lan: return "lan";
    case Sym::ready: return "ready";
    case Sym::relay: return "relay";
    case Sym::none: return "none";
    case Sym::pending: return "pending";
    case Sym::active: return "active";
    case Sym::idle: return "idle";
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
    lan_offer,  ///< Backend to Client: LAN address + challenge + cert hash (sent via relay)
    lan_verify,  ///< Client to Backend: challenge response + instance ID (sent via LAN)
    lan_confirm,  ///< Backend to Client: LAN verified, path is live (sent via LAN)
    path_ping,  ///< Backend to Client: health check on active direct path
    path_pong,  ///< Client to Backend: health check response
    relay_resume,  ///< Client to Relay: client reconnects relay stream after direct path failure
    relay_resumed,  ///< Relay to Client: relay confirms stream is re-bridged
};

inline const char* msg_name(MsgType t) {
    switch (t) {
    case MsgType::none: return "none";
    case MsgType::lan_offer: return "lan_offer";
    case MsgType::lan_verify: return "lan_verify";
    case MsgType::lan_confirm: return "lan_confirm";
    case MsgType::path_ping: return "path_ping";
    case MsgType::path_pong: return "path_pong";
    case MsgType::relay_resume: return "relay_resume";
    case MsgType::relay_resumed: return "relay_resumed";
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

// Backend session machine. Generated from machines/backend.yaml.

enum class BackendState : std::uint8_t { RelayConnected, LANOffered, LANActive, RelayBackoff, LANDegraded };

inline constexpr auto backend_initial_state = BackendState::RelayConnected;

enum class BackendEvent : std::uint8_t {
    lan_server_ready,  ///< lan_server_ready
    offer_timeout,  ///< offer_timeout
    ping_tick,  ///< ping_tick
    ping_timeout,  ///< ping_timeout
    backoff_expired,  ///< backoff_expired
    lan_server_changed,  ///< lan_server_changed
    readvertise_tick,  ///< readvertise_tick
    recv_lan_verify,  ///< challenge response + instance ID (sent via LAN)
    recv_path_pong,  ///< health check response
};

/// Which transition a step took. `none` means the event had no
/// transition and was dropped.
enum class BackendTransition : std::uint8_t {
    none,
    relay_connected_lan_server_ready,
    lanoffered_recv_lan_verify_challenge_valid,
    lanoffered_recv_lan_verify_challenge_invalid,
    lanoffered_offer_timeout,
    lanactive_ping_tick,
    lanactive_ping_timeout,
    landegraded_ping_tick,
    landegraded_recv_path_pong,
    landegraded_ping_timeout_under_max_failures,
    landegraded_ping_timeout_at_max_failures,
    relay_backoff_backoff_expired,
    relay_backoff_lan_server_changed,
    relay_connected_readvertise_tick_lan_server_available,
};

inline const char* transition_name(BackendTransition t) {
    switch (t) {
    case BackendTransition::none: return "none";
    case BackendTransition::relay_connected_lan_server_ready: return "relay_connected_lan_server_ready";
    case BackendTransition::lanoffered_recv_lan_verify_challenge_valid: return "lanoffered_recv_lan_verify_challenge_valid";
    case BackendTransition::lanoffered_recv_lan_verify_challenge_invalid: return "lanoffered_recv_lan_verify_challenge_invalid";
    case BackendTransition::lanoffered_offer_timeout: return "lanoffered_offer_timeout";
    case BackendTransition::lanactive_ping_tick: return "lanactive_ping_tick";
    case BackendTransition::lanactive_ping_timeout: return "lanactive_ping_timeout";
    case BackendTransition::landegraded_ping_tick: return "landegraded_ping_tick";
    case BackendTransition::landegraded_recv_path_pong: return "landegraded_recv_path_pong";
    case BackendTransition::landegraded_ping_timeout_under_max_failures: return "landegraded_ping_timeout_under_max_failures";
    case BackendTransition::landegraded_ping_timeout_at_max_failures: return "landegraded_ping_timeout_at_max_failures";
    case BackendTransition::relay_backoff_backoff_expired: return "relay_backoff_backoff_expired";
    case BackendTransition::relay_backoff_lan_server_changed: return "relay_backoff_lan_server_changed";
    case BackendTransition::relay_connected_readvertise_tick_lan_server_available: return "relay_connected_readvertise_tick_lan_server_available";
    }
    return "?";
}

/// The Backend machine's variables.
struct BackendVars {
    /// consecutive failed pings on the direct path
    std::int32_t ping_failures = 0;
    /// current exponential backoff level (0 = no backoff)
    std::int32_t backoff_level = 0;
    /// backend: "relay" or "lan", which path carries application traffic
    Sym b_active_path = Sym::relay;
    /// backend: which path the datagram dispatcher reads from ("relay",
    /// "lan")
    Sym b_dispatcher_path = Sym::relay;
    /// which path the backend health monitor pings ("lan", "none")
    Sym monitor_target = Sym::none;
    /// backend LANReady notification state ("pending" = not yet, "ready" =
    /// closed/signalled)
    Sym b_lan_signal = Sym::pending;
};

/// Facts about an event that the Backend machine's guards read.
struct BackendInput {
    bool challenge_valid{};  ///< guard challenge_valid: offer_challenge = challenge_bytes
    bool challenge_invalid{};  ///< guard challenge_invalid: offer_challenge /= challenge_bytes
    bool lan_server_available{};  ///< guard lan_server_available: lan_server_addr /= "none"
};

enum class BackendCmdKind : std::uint8_t {
    activate_lan,  ///< activate_lan
    reset_failures,  ///< reset_failures
    fallback_to_relay,  ///< fallback_to_relay
};

/// A command the executor must carry out after a step.
struct BackendCmd {
    BackendCmdKind kind;
};

/// The result of one step: where the machine goes and what the executor
/// must do. Nothing is committed until the executor has run `cmds`.
struct BackendStep {
    BackendState next{};
    BackendVars vars;
    BackendTransition transition = BackendTransition::none;
    std::vector<BackendCmd> cmds;
    std::vector<Msg> sends;
    LogLevel log_level = LogLevel::Debug;
    const char* log = nullptr;
};

/// One step of the Backend machine. `fx` supplies the effects and externs the
/// definition names; everything else is decided here.
template <class Fx>
BackendStep backend_step(BackendState state, const BackendVars& v, BackendEvent event,
                         const BackendInput& msg, Fx& fx) {
    using S = BackendState;
    BackendStep step;
    step.next = state;
    step.vars = v;
    (void)msg; (void)fx;
    switch (event) {
    case BackendEvent::lan_server_ready:
        if (state == S::RelayConnected) {
            step.transition = BackendTransition::relay_connected_lan_server_ready;
            step.next = S::LANOffered;
            step.sends.push_back(Msg{MsgType::lan_offer});
            return step;
        }
        break;
    case BackendEvent::offer_timeout:
        if (state == S::LANOffered) {
            step.transition = BackendTransition::lanoffered_offer_timeout;
            step.next = S::RelayBackoff;
            step.vars.backoff_level = ((add_int(v.backoff_level, 1) < 5) ? add_int(v.backoff_level, 1) : 5);
            return step;
        }
        break;
    case BackendEvent::ping_tick:
        if (state == S::LANActive) {
            step.transition = BackendTransition::lanactive_ping_tick;
            step.next = S::LANActive;
            step.sends.push_back(Msg{MsgType::path_ping});
            return step;
        }
        if (state == S::LANDegraded) {
            step.transition = BackendTransition::landegraded_ping_tick;
            step.next = S::LANDegraded;
            step.sends.push_back(Msg{MsgType::path_ping});
            return step;
        }
        break;
    case BackendEvent::ping_timeout:
        if (state == S::LANActive) {
            step.transition = BackendTransition::lanactive_ping_timeout;
            step.next = S::LANDegraded;
            step.vars.ping_failures = 1;
            return step;
        }
        if ((state == S::LANDegraded) && (add_int(v.ping_failures, 1) < 3)) {
            step.transition = BackendTransition::landegraded_ping_timeout_under_max_failures;
            step.next = S::LANDegraded;
            step.vars.ping_failures = add_int(v.ping_failures, 1);
            return step;
        }
        if ((state == S::LANDegraded) && (add_int(v.ping_failures, 1) >= 3)) {
            step.transition = BackendTransition::landegraded_ping_timeout_at_max_failures;
            step.next = S::RelayBackoff;
            step.vars.backoff_level = ((add_int(v.backoff_level, 1) < 5) ? add_int(v.backoff_level, 1) : 5);
            step.vars.b_active_path = Sym::relay;
            step.vars.monitor_target = Sym::none;
            step.vars.b_dispatcher_path = Sym::relay;
            step.vars.b_lan_signal = Sym::pending;
            step.vars.ping_failures = 0;
            step.cmds.push_back({BackendCmdKind::fallback_to_relay});
            return step;
        }
        break;
    case BackendEvent::backoff_expired:
        if (state == S::RelayBackoff) {
            step.transition = BackendTransition::relay_backoff_backoff_expired;
            step.next = S::LANOffered;
            step.sends.push_back(Msg{MsgType::lan_offer});
            return step;
        }
        break;
    case BackendEvent::lan_server_changed:
        if (state == S::RelayBackoff) {
            step.transition = BackendTransition::relay_backoff_lan_server_changed;
            step.next = S::LANOffered;
            step.vars.backoff_level = 0;
            step.sends.push_back(Msg{MsgType::lan_offer});
            return step;
        }
        break;
    case BackendEvent::readvertise_tick:
        if ((state == S::RelayConnected) && msg.lan_server_available) {
            step.transition = BackendTransition::relay_connected_readvertise_tick_lan_server_available;
            step.next = S::LANOffered;
            step.sends.push_back(Msg{MsgType::lan_offer});
            return step;
        }
        break;
    case BackendEvent::recv_lan_verify:
        if ((state == S::LANOffered) && msg.challenge_valid) {
            step.transition = BackendTransition::lanoffered_recv_lan_verify_challenge_valid;
            step.next = S::LANActive;
            step.vars.ping_failures = 0;
            step.vars.backoff_level = 0;
            step.vars.b_active_path = Sym::lan;
            step.vars.monitor_target = Sym::lan;
            step.vars.b_dispatcher_path = Sym::lan;
            step.vars.b_lan_signal = Sym::ready;
            step.cmds.push_back({BackendCmdKind::activate_lan});
            step.sends.push_back(Msg{MsgType::lan_confirm});
            return step;
        }
        if ((state == S::LANOffered) && msg.challenge_invalid) {
            step.transition = BackendTransition::lanoffered_recv_lan_verify_challenge_invalid;
            step.next = S::RelayConnected;
            return step;
        }
        break;
    case BackendEvent::recv_path_pong:
        if (state == S::LANDegraded) {
            step.transition = BackendTransition::landegraded_recv_path_pong;
            step.next = S::LANActive;
            step.vars.ping_failures = 0;
            step.cmds.push_back({BackendCmdKind::reset_failures});
            return step;
        }
        break;
    }
    return step;
}

inline const char* backend_state_name(BackendState s) {
    switch (s) {
    case BackendState::RelayConnected: return "RelayConnected";
    case BackendState::LANOffered: return "LANOffered";
    case BackendState::LANActive: return "LANActive";
    case BackendState::RelayBackoff: return "RelayBackoff";
    case BackendState::LANDegraded: return "LANDegraded";
    }
    return "?";
}

inline const char* event_name(BackendEvent e) {
    switch (e) {
    case BackendEvent::lan_server_ready: return "lan_server_ready";
    case BackendEvent::offer_timeout: return "offer_timeout";
    case BackendEvent::ping_tick: return "ping_tick";
    case BackendEvent::ping_timeout: return "ping_timeout";
    case BackendEvent::backoff_expired: return "backoff_expired";
    case BackendEvent::lan_server_changed: return "lan_server_changed";
    case BackendEvent::readvertise_tick: return "readvertise_tick";
    case BackendEvent::recv_lan_verify: return "recv_lan_verify";
    case BackendEvent::recv_path_pong: return "recv_path_pong";
    }
    return "?";
}

inline const char* cmd_name(BackendCmdKind k) {
    switch (k) {
    case BackendCmdKind::activate_lan: return "activate_lan";
    case BackendCmdKind::reset_failures: return "reset_failures";
    case BackendCmdKind::fallback_to_relay: return "fallback_to_relay";
    }
    return "?";
}

/// `fx` for a recorded step: passes every call through and keeps what it
/// returned. An effect the step did not consult stays "-", an extern 0.
template <class Fx>
struct BackendTraced {
    Fx& fx;
    std::string ran{}, calls{};
};

inline void backend_trace_vars(std::string& r, const BackendVars& v) {
    r += "[";
    r += "ping_failures |-> "; detail::trace_int(r, static_cast<std::int64_t>(v.ping_failures));
    r += ", backoff_level |-> "; detail::trace_int(r, static_cast<std::int64_t>(v.backoff_level));
    r += ", b_active_path |-> "; detail::trace_sym(r, v.b_active_path);
    r += ", b_dispatcher_path |-> "; detail::trace_sym(r, v.b_dispatcher_path);
    r += ", monitor_target |-> "; detail::trace_sym(r, v.monitor_target);
    r += ", b_lan_signal |-> "; detail::trace_sym(r, v.b_lan_signal);
    r += "]";
}

/// One step as a TLA+ record: what went in, what the effects and externs
/// returned, and what came out.
template <class Fx>
std::string backend_trace_record(BackendState state, const BackendVars& v, BackendEvent event,
        const BackendInput& msg, const BackendTraced<Fx>& fx, const BackendStep& step) {
    std::string r = "[state |-> \"";
    r += backend_state_name(state);
    r += "\", v |-> "; backend_trace_vars(r, v);
    r += ", event |-> \""; r += event_name(event);
    r += "\", msg |-> [";
    r += "challenge_valid |-> "; detail::trace_bool(r, msg.challenge_valid);
    r += ", challenge_invalid |-> "; detail::trace_bool(r, msg.challenge_invalid);
    r += ", lan_server_available |-> "; detail::trace_bool(r, msg.lan_server_available);
    r += "], fx |-> [";
    (void)fx;
    r += "key \\in {} |-> key";
    r += "], next |-> \""; r += backend_state_name(step.next);
    r += "\", vars |-> "; backend_trace_vars(r, step.vars);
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

/// backend_step, recorded when a trace sink is set (a test seam).
template <class Fx>
BackendStep backend_step_traced(BackendState state, const BackendVars& v, BackendEvent event,
        const BackendInput& msg, Fx& fx) {
    if (!detail::machine_trace) return backend_step(state, v, event, msg, fx);
    BackendTraced<Fx> traced{fx};
    auto step = backend_step(state, v, event, msg, traced);
    detail::machine_trace("Backend", backend_trace_record(state, v, event, msg, traced, step));
    return step;
}

/// The event and facts a received message is to the Backend machine. False
/// for a message that is not sent to it.
inline bool backend_from_message(const Msg& m, BackendEvent& event, BackendInput& in) {
    in = {};
    switch (m.type) {
    case MsgType::lan_verify:
        event = BackendEvent::recv_lan_verify;
        return true;
    case MsgType::path_pong:
        event = BackendEvent::recv_path_pong;
        return true;
    default:
        return false;
    }
}

// Client session machine. Generated from machines/client.yaml.

enum class ClientState : std::uint8_t { RelayConnected, LANConnecting, LANVerifying, LANActive, RelayFallback };

inline constexpr auto client_initial_state = ClientState::RelayConnected;

enum class ClientEvent : std::uint8_t {
    lan_dial_ok,  ///< lan_dial_ok
    lan_dial_failed,  ///< lan_dial_failed
    verify_timeout,  ///< verify_timeout
    lan_error,  ///< lan_error
    relay_ok,  ///< relay_ok
    recv_lan_offer,  ///< LAN address + challenge + cert hash (sent via relay)
    recv_lan_confirm,  ///< LAN verified, path is live (sent via LAN)
    recv_path_ping,  ///< health check on active direct path
    recv_relay_resumed,  ///< relay confirms stream is re-bridged
};

/// Which transition a step took. `none` means the event had no
/// transition and was dropped.
enum class ClientTransition : std::uint8_t {
    none,
    relay_connected_recv_lan_offer_lan_enabled,
    relay_connected_recv_lan_offer_lan_disabled,
    lanconnecting_lan_dial_ok,
    lanconnecting_lan_dial_failed,
    lanverifying_recv_lan_confirm,
    lanverifying_verify_timeout,
    lanactive_recv_path_ping,
    lanactive_lan_error,
    relay_fallback_relay_ok,
    lanactive_recv_lan_offer_lan_enabled,
};

inline const char* transition_name(ClientTransition t) {
    switch (t) {
    case ClientTransition::none: return "none";
    case ClientTransition::relay_connected_recv_lan_offer_lan_enabled: return "relay_connected_recv_lan_offer_lan_enabled";
    case ClientTransition::relay_connected_recv_lan_offer_lan_disabled: return "relay_connected_recv_lan_offer_lan_disabled";
    case ClientTransition::lanconnecting_lan_dial_ok: return "lanconnecting_lan_dial_ok";
    case ClientTransition::lanconnecting_lan_dial_failed: return "lanconnecting_lan_dial_failed";
    case ClientTransition::lanverifying_recv_lan_confirm: return "lanverifying_recv_lan_confirm";
    case ClientTransition::lanverifying_verify_timeout: return "lanverifying_verify_timeout";
    case ClientTransition::lanactive_recv_path_ping: return "lanactive_recv_path_ping";
    case ClientTransition::lanactive_lan_error: return "lanactive_lan_error";
    case ClientTransition::relay_fallback_relay_ok: return "relay_fallback_relay_ok";
    case ClientTransition::lanactive_recv_lan_offer_lan_enabled: return "lanactive_recv_lan_offer_lan_enabled";
    }
    return "?";
}

/// The Client machine's variables.
struct ClientVars {
    /// client: "relay" or "lan", which path carries application traffic
    Sym c_active_path = Sym::relay;
    /// client: which path the datagram dispatcher reads from ("relay",
    /// "lan")
    Sym c_dispatcher_path = Sym::relay;
    /// client LANReady notification state ("pending" = not yet, "ready" =
    /// closed/signalled)
    Sym c_lan_signal = Sym::pending;
};

/// Facts about an event that the Client machine's guards read.
struct ClientInput {
    bool lan_enabled{};  ///< guard lan_enabled: TRUE
    bool lan_disabled{};  ///< guard lan_disabled: FALSE
};

enum class ClientCmdKind : std::uint8_t {
    dial_lan,  ///< dial_lan
    activate_lan,  ///< activate_lan
    fallback_to_relay,  ///< fallback_to_relay
};

/// A command the executor must carry out after a step.
struct ClientCmd {
    ClientCmdKind kind;
};

/// The result of one step: where the machine goes and what the executor
/// must do. Nothing is committed until the executor has run `cmds`.
struct ClientStep {
    ClientState next{};
    ClientVars vars;
    ClientTransition transition = ClientTransition::none;
    std::vector<ClientCmd> cmds;
    std::vector<Msg> sends;
    LogLevel log_level = LogLevel::Debug;
    const char* log = nullptr;
};

/// One step of the Client machine. `fx` supplies the effects and externs the
/// definition names; everything else is decided here.
template <class Fx>
ClientStep client_step(ClientState state, const ClientVars& v, ClientEvent event,
                       const ClientInput& msg, Fx& fx) {
    using S = ClientState;
    ClientStep step;
    step.next = state;
    step.vars = v;
    (void)msg; (void)fx;
    switch (event) {
    case ClientEvent::lan_dial_ok:
        if (state == S::LANConnecting) {
            step.transition = ClientTransition::lanconnecting_lan_dial_ok;
            step.next = S::LANVerifying;
            step.sends.push_back(Msg{MsgType::lan_verify});
            return step;
        }
        break;
    case ClientEvent::lan_dial_failed:
        if (state == S::LANConnecting) {
            step.transition = ClientTransition::lanconnecting_lan_dial_failed;
            step.next = S::RelayConnected;
            return step;
        }
        break;
    case ClientEvent::verify_timeout:
        if (state == S::LANVerifying) {
            step.transition = ClientTransition::lanverifying_verify_timeout;
            step.next = S::RelayConnected;
            step.vars.c_dispatcher_path = Sym::relay;
            return step;
        }
        break;
    case ClientEvent::lan_error:
        if (state == S::LANActive) {
            step.transition = ClientTransition::lanactive_lan_error;
            step.next = S::RelayFallback;
            step.vars.c_active_path = Sym::relay;
            step.vars.c_dispatcher_path = Sym::relay;
            step.vars.c_lan_signal = Sym::pending;
            step.cmds.push_back({ClientCmdKind::fallback_to_relay});
            return step;
        }
        break;
    case ClientEvent::relay_ok:
        if (state == S::RelayFallback) {
            step.transition = ClientTransition::relay_fallback_relay_ok;
            step.next = S::RelayConnected;
            return step;
        }
        break;
    case ClientEvent::recv_lan_offer:
        if ((state == S::RelayConnected) && msg.lan_enabled) {
            step.transition = ClientTransition::relay_connected_recv_lan_offer_lan_enabled;
            step.next = S::LANConnecting;
            step.cmds.push_back({ClientCmdKind::dial_lan});
            return step;
        }
        if ((state == S::RelayConnected) && msg.lan_disabled) {
            step.transition = ClientTransition::relay_connected_recv_lan_offer_lan_disabled;
            step.next = S::RelayConnected;
            return step;
        }
        if ((state == S::LANActive) && msg.lan_enabled) {
            step.transition = ClientTransition::lanactive_recv_lan_offer_lan_enabled;
            step.next = S::LANConnecting;
            step.cmds.push_back({ClientCmdKind::dial_lan});
            return step;
        }
        break;
    case ClientEvent::recv_lan_confirm:
        if (state == S::LANVerifying) {
            step.transition = ClientTransition::lanverifying_recv_lan_confirm;
            step.next = S::LANActive;
            step.vars.c_active_path = Sym::lan;
            step.vars.c_dispatcher_path = Sym::lan;
            step.vars.c_lan_signal = Sym::ready;
            step.cmds.push_back({ClientCmdKind::activate_lan});
            return step;
        }
        break;
    case ClientEvent::recv_path_ping:
        if (state == S::LANActive) {
            step.transition = ClientTransition::lanactive_recv_path_ping;
            step.next = S::LANActive;
            step.sends.push_back(Msg{MsgType::path_pong});
            return step;
        }
        break;
    case ClientEvent::recv_relay_resumed:
        break;
    }
    return step;
}

inline const char* client_state_name(ClientState s) {
    switch (s) {
    case ClientState::RelayConnected: return "RelayConnected";
    case ClientState::LANConnecting: return "LANConnecting";
    case ClientState::LANVerifying: return "LANVerifying";
    case ClientState::LANActive: return "LANActive";
    case ClientState::RelayFallback: return "RelayFallback";
    }
    return "?";
}

inline const char* event_name(ClientEvent e) {
    switch (e) {
    case ClientEvent::lan_dial_ok: return "lan_dial_ok";
    case ClientEvent::lan_dial_failed: return "lan_dial_failed";
    case ClientEvent::verify_timeout: return "verify_timeout";
    case ClientEvent::lan_error: return "lan_error";
    case ClientEvent::relay_ok: return "relay_ok";
    case ClientEvent::recv_lan_offer: return "recv_lan_offer";
    case ClientEvent::recv_lan_confirm: return "recv_lan_confirm";
    case ClientEvent::recv_path_ping: return "recv_path_ping";
    case ClientEvent::recv_relay_resumed: return "recv_relay_resumed";
    }
    return "?";
}

inline const char* cmd_name(ClientCmdKind k) {
    switch (k) {
    case ClientCmdKind::dial_lan: return "dial_lan";
    case ClientCmdKind::activate_lan: return "activate_lan";
    case ClientCmdKind::fallback_to_relay: return "fallback_to_relay";
    }
    return "?";
}

/// `fx` for a recorded step: passes every call through and keeps what it
/// returned. An effect the step did not consult stays "-", an extern 0.
template <class Fx>
struct ClientTraced {
    Fx& fx;
    std::string ran{}, calls{};
};

inline void client_trace_vars(std::string& r, const ClientVars& v) {
    r += "[";
    r += "c_active_path |-> "; detail::trace_sym(r, v.c_active_path);
    r += ", c_dispatcher_path |-> "; detail::trace_sym(r, v.c_dispatcher_path);
    r += ", c_lan_signal |-> "; detail::trace_sym(r, v.c_lan_signal);
    r += "]";
}

/// One step as a TLA+ record: what went in, what the effects and externs
/// returned, and what came out.
template <class Fx>
std::string client_trace_record(ClientState state, const ClientVars& v, ClientEvent event,
        const ClientInput& msg, const ClientTraced<Fx>& fx, const ClientStep& step) {
    std::string r = "[state |-> \"";
    r += client_state_name(state);
    r += "\", v |-> "; client_trace_vars(r, v);
    r += ", event |-> \""; r += event_name(event);
    r += "\", msg |-> [";
    r += "lan_enabled |-> "; detail::trace_bool(r, msg.lan_enabled);
    r += ", lan_disabled |-> "; detail::trace_bool(r, msg.lan_disabled);
    r += "], fx |-> [";
    (void)fx;
    r += "key \\in {} |-> key";
    r += "], next |-> \""; r += client_state_name(step.next);
    r += "\", vars |-> "; client_trace_vars(r, step.vars);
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

/// client_step, recorded when a trace sink is set (a test seam).
template <class Fx>
ClientStep client_step_traced(ClientState state, const ClientVars& v, ClientEvent event,
        const ClientInput& msg, Fx& fx) {
    if (!detail::machine_trace) return client_step(state, v, event, msg, fx);
    ClientTraced<Fx> traced{fx};
    auto step = client_step(state, v, event, msg, traced);
    detail::machine_trace("Client", client_trace_record(state, v, event, msg, traced, step));
    return step;
}

/// The event and facts a received message is to the Client machine. False
/// for a message that is not sent to it.
inline bool client_from_message(const Msg& m, ClientEvent& event, ClientInput& in) {
    in = {};
    switch (m.type) {
    case MsgType::lan_offer:
        event = ClientEvent::recv_lan_offer;
        return true;
    case MsgType::lan_confirm:
        event = ClientEvent::recv_lan_confirm;
        return true;
    case MsgType::path_ping:
        event = ClientEvent::recv_path_ping;
        return true;
    case MsgType::relay_resumed:
        event = ClientEvent::recv_relay_resumed;
        return true;
    default:
        return false;
    }
}

// Relay session machine. Generated from machines/relay.yaml.

enum class RelayState : std::uint8_t { Idle, BackendRegistered, Bridged };

inline constexpr auto relay_initial_state = RelayState::Idle;

enum class RelayEvent : std::uint8_t {
    backend_register,  ///< backend_register
    client_connect,  ///< client_connect
    client_disconnect,  ///< client_disconnect
    backend_disconnect,  ///< backend_disconnect
    recv_relay_resume,  ///< client reconnects relay stream after direct path failure
};

/// Which transition a step took. `none` means the event had no
/// transition and was dropped.
enum class RelayTransition : std::uint8_t {
    none,
    idle_backend_register,
    backend_registered_client_connect,
    bridged_client_disconnect,
    bridged_recv_relay_resume,
    backend_registered_backend_disconnect,
};

inline const char* transition_name(RelayTransition t) {
    switch (t) {
    case RelayTransition::none: return "none";
    case RelayTransition::idle_backend_register: return "idle_backend_register";
    case RelayTransition::backend_registered_client_connect: return "backend_registered_client_connect";
    case RelayTransition::bridged_client_disconnect: return "bridged_client_disconnect";
    case RelayTransition::bridged_recv_relay_resume: return "bridged_recv_relay_resume";
    case RelayTransition::backend_registered_backend_disconnect: return "backend_registered_backend_disconnect";
    }
    return "?";
}

/// The Relay machine's variables.
struct RelayVars {
    /// relay bridge state ("active" = bridging, "idle" = backend registered
    /// but no client)
    Sym relay_bridge = Sym::idle;
};

/// Facts about an event that the Relay machine's guards read.
struct RelayInput {
};

enum class RelayCmdKind : std::uint8_t {
    bridge_streams,  ///< bridge_streams
    unbridge,  ///< unbridge
    rebridge_streams,  ///< rebridge_streams
};

/// A command the executor must carry out after a step.
struct RelayCmd {
    RelayCmdKind kind;
};

/// The result of one step: where the machine goes and what the executor
/// must do. Nothing is committed until the executor has run `cmds`.
struct RelayStep {
    RelayState next{};
    RelayVars vars;
    RelayTransition transition = RelayTransition::none;
    std::vector<RelayCmd> cmds;
    std::vector<Msg> sends;
    LogLevel log_level = LogLevel::Debug;
    const char* log = nullptr;
};

/// One step of the Relay machine. `fx` supplies the effects and externs the
/// definition names; everything else is decided here.
template <class Fx>
RelayStep relay_step(RelayState state, const RelayVars& v, RelayEvent event,
                     const RelayInput& msg, Fx& fx) {
    using S = RelayState;
    RelayStep step;
    step.next = state;
    step.vars = v;
    (void)msg; (void)fx;
    switch (event) {
    case RelayEvent::backend_register:
        if (state == S::Idle) {
            step.transition = RelayTransition::idle_backend_register;
            step.next = S::BackendRegistered;
            return step;
        }
        break;
    case RelayEvent::client_connect:
        if (state == S::BackendRegistered) {
            step.transition = RelayTransition::backend_registered_client_connect;
            step.next = S::Bridged;
            step.vars.relay_bridge = Sym::active;
            step.cmds.push_back({RelayCmdKind::bridge_streams});
            return step;
        }
        break;
    case RelayEvent::client_disconnect:
        if (state == S::Bridged) {
            step.transition = RelayTransition::bridged_client_disconnect;
            step.next = S::BackendRegistered;
            step.vars.relay_bridge = Sym::idle;
            step.cmds.push_back({RelayCmdKind::unbridge});
            return step;
        }
        break;
    case RelayEvent::backend_disconnect:
        if (state == S::BackendRegistered) {
            step.transition = RelayTransition::backend_registered_backend_disconnect;
            step.next = S::Idle;
            return step;
        }
        break;
    case RelayEvent::recv_relay_resume:
        if (state == S::Bridged) {
            step.transition = RelayTransition::bridged_recv_relay_resume;
            step.next = S::Bridged;
            step.cmds.push_back({RelayCmdKind::rebridge_streams});
            step.sends.push_back(Msg{MsgType::relay_resumed});
            return step;
        }
        break;
    }
    return step;
}

inline const char* relay_state_name(RelayState s) {
    switch (s) {
    case RelayState::Idle: return "Idle";
    case RelayState::BackendRegistered: return "BackendRegistered";
    case RelayState::Bridged: return "Bridged";
    }
    return "?";
}

inline const char* event_name(RelayEvent e) {
    switch (e) {
    case RelayEvent::backend_register: return "backend_register";
    case RelayEvent::client_connect: return "client_connect";
    case RelayEvent::client_disconnect: return "client_disconnect";
    case RelayEvent::backend_disconnect: return "backend_disconnect";
    case RelayEvent::recv_relay_resume: return "recv_relay_resume";
    }
    return "?";
}

inline const char* cmd_name(RelayCmdKind k) {
    switch (k) {
    case RelayCmdKind::bridge_streams: return "bridge_streams";
    case RelayCmdKind::unbridge: return "unbridge";
    case RelayCmdKind::rebridge_streams: return "rebridge_streams";
    }
    return "?";
}

/// `fx` for a recorded step: passes every call through and keeps what it
/// returned. An effect the step did not consult stays "-", an extern 0.
template <class Fx>
struct RelayTraced {
    Fx& fx;
    std::string ran{}, calls{};
};

inline void relay_trace_vars(std::string& r, const RelayVars& v) {
    r += "[";
    r += "relay_bridge |-> "; detail::trace_sym(r, v.relay_bridge);
    r += "]";
}

/// One step as a TLA+ record: what went in, what the effects and externs
/// returned, and what came out.
template <class Fx>
std::string relay_trace_record(RelayState state, const RelayVars& v, RelayEvent event,
        const RelayInput& msg, const RelayTraced<Fx>& fx, const RelayStep& step) {
    std::string r = "[state |-> \"";
    r += relay_state_name(state);
    r += "\", v |-> "; relay_trace_vars(r, v);
    r += ", event |-> \""; r += event_name(event);
    r += "\", msg |-> [";
    (void)msg;
    r += "key \\in {} |-> key";
    r += "], fx |-> [";
    (void)fx;
    r += "key \\in {} |-> key";
    r += "], next |-> \""; r += relay_state_name(step.next);
    r += "\", vars |-> "; relay_trace_vars(r, step.vars);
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

/// relay_step, recorded when a trace sink is set (a test seam).
template <class Fx>
RelayStep relay_step_traced(RelayState state, const RelayVars& v, RelayEvent event,
        const RelayInput& msg, Fx& fx) {
    if (!detail::machine_trace) return relay_step(state, v, event, msg, fx);
    RelayTraced<Fx> traced{fx};
    auto step = relay_step(state, v, event, msg, traced);
    detail::machine_trace("Relay", relay_trace_record(state, v, event, msg, traced, step));
    return step;
}

/// The event and facts a received message is to the Relay machine. False
/// for a message that is not sent to it.
inline bool relay_from_message(const Msg& m, RelayEvent& event, RelayInput& in) {
    in = {};
    switch (m.type) {
    case MsgType::relay_resume:
        event = RelayEvent::recv_relay_resume;
        return true;
    default:
        return false;
    }
}

} // namespace machine

} // namespace pathswitch
