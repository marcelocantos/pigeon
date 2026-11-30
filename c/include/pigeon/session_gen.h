// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Code generated from protocol/*.yaml. DO NOT EDIT.

#ifndef PIGEON_SESSION_GEN_H
#define PIGEON_SESSION_GEN_H

#include <stdbool.h>
#include <stdint.h>

// Session backend states.
typedef enum {
	PIGEON_BACKEND_PAIRED = 0,
	PIGEON_BACKEND_LOOKUP_RECORD,
	PIGEON_BACKEND_AWAIT_CONFIRM,
	PIGEON_BACKEND_SESSION_ACTIVE,
	PIGEON_BACKEND_RELAY_CONNECTED,
	PIGEON_BACKEND_CANDIDATES_ADVERTISED,
	PIGEON_BACKEND_ALT_ACTIVE,
	PIGEON_BACKEND_RELAY_BACKOFF,
	PIGEON_BACKEND_ALT_DEGRADED,
	PIGEON_BACKEND_STATE_COUNT
} pigeon_backend_state;

// Session client states.
typedef enum {
	PIGEON_CLIENT_PAIRED = 0,
	PIGEON_CLIENT_RECONNECT,
	PIGEON_CLIENT_AWAIT_MESSAGE2,
	PIGEON_CLIENT_SESSION_ACTIVE,
	PIGEON_CLIENT_RELAY_CONNECTED,
	PIGEON_CLIENT_PAIR_DIALING,
	PIGEON_CLIENT_PAIR_CHECKING,
	PIGEON_CLIENT_ALT_ACTIVE,
	PIGEON_CLIENT_RELAY_FALLBACK,
	PIGEON_CLIENT_STATE_COUNT
} pigeon_client_state;

// Session relay states.
typedef enum {
	PIGEON_RELAY_IDLE = 0,
	PIGEON_RELAY_BACKEND_REGISTERED,
	PIGEON_RELAY_BRIDGED,
	PIGEON_RELAY_STATE_COUNT
} pigeon_relay_state;

// Session message types.
typedef enum {
	PIGEON_SESSION_MSG_SESSION_MESSAGE1 = 0,
	PIGEON_SESSION_MSG_SESSION_MESSAGE2,
	PIGEON_SESSION_MSG_SESSION_CONFIRM,
	PIGEON_SESSION_MSG_CANDIDATES,
	PIGEON_SESSION_MSG_PAIR_CHECK,
	PIGEON_SESSION_MSG_PAIR_CHECK_ACK,
	PIGEON_SESSION_MSG_PATH_PING,
	PIGEON_SESSION_MSG_PATH_PONG,
	PIGEON_SESSION_MSG_COUNT
} session_msg_type;

// Session guards.
typedef enum {
	PIGEON_SESSION_GUARD_RECORD_KNOWN = 0,
	PIGEON_SESSION_GUARD_RECORD_UNKNOWN,
	PIGEON_SESSION_GUARD_CONFIRM_VALID,
	PIGEON_SESSION_GUARD_CONFIRM_INVALID,
	PIGEON_SESSION_GUARD_CHALLENGE_VALID,
	PIGEON_SESSION_GUARD_CHALLENGE_INVALID,
	PIGEON_SESSION_GUARD_ALT_ENABLED,
	PIGEON_SESSION_GUARD_ALT_DISABLED,
	PIGEON_SESSION_GUARD_LOCAL_CANDIDATES_AVAILABLE,
	PIGEON_SESSION_GUARD_UNDER_MAX_FAILURES,
	PIGEON_SESSION_GUARD_AT_MAX_FAILURES,
	PIGEON_SESSION_GUARD_COUNT
} session_guard_id;

// Session actions.
typedef enum {
	PIGEON_SESSION_ACTION_WRITE_MESSAGE2 = 0,
	PIGEON_SESSION_ACTION_ACTIVATE_LAN,
	PIGEON_SESSION_ACTION_FALLBACK_TO_RELAY,
	PIGEON_SESSION_ACTION_RESET_FAILURES,
	PIGEON_SESSION_ACTION_DIAL_CANDIDATE,
	PIGEON_SESSION_ACTION_BRIDGE_STREAMS,
	PIGEON_SESSION_ACTION_UNBRIDGE,
	PIGEON_SESSION_ACTION_COUNT
} session_action_id;

// Session events.
typedef enum {
	PIGEON_SESSION_EVENT_APP_SEND = 0,
	PIGEON_SESSION_EVENT_APP_RECV,
	PIGEON_SESSION_EVENT_APP_SEND_DATAGRAM,
	PIGEON_SESSION_EVENT_APP_RECV_DATAGRAM,
	PIGEON_SESSION_EVENT_APP_CLOSE,
	PIGEON_SESSION_EVENT_APP_FORCE_FALLBACK,
	PIGEON_SESSION_EVENT_RELAY_STREAM_DATA,
	PIGEON_SESSION_EVENT_RELAY_STREAM_ERROR,
	PIGEON_SESSION_EVENT_RELAY_DATAGRAM,
	PIGEON_SESSION_EVENT_ALT_STREAM_DATA,
	PIGEON_SESSION_EVENT_ALT_STREAM_ERROR,
	PIGEON_SESSION_EVENT_ALT_DATAGRAM,
	PIGEON_SESSION_EVENT_DIAL_OK,
	PIGEON_SESSION_EVENT_DIAL_FAILED,
	PIGEON_SESSION_EVENT_PAIR_CHECK_OK,
	PIGEON_SESSION_EVENT_PING_TIMEOUT,
	PIGEON_SESSION_EVENT_PING_TICK,
	PIGEON_SESSION_EVENT_BACKOFF_EXPIRED,
	PIGEON_SESSION_EVENT_CANDIDATES_TIMEOUT,
	PIGEON_SESSION_EVENT_LOOKUP,
	PIGEON_SESSION_EVENT_HANDSHAKE_DEADLINE,
	PIGEON_SESSION_EVENT_SESSION_ESTABLISHED,
	PIGEON_SESSION_EVENT_CANDIDATES_GATHERED,
	PIGEON_SESSION_EVENT_CANDIDATES_CHANGED,
	PIGEON_SESSION_EVENT_CANDIDATES_REFRESH_TICK,
	PIGEON_SESSION_EVENT_DISCONNECT,
	PIGEON_SESSION_EVENT_APP_LAUNCH,
	PIGEON_SESSION_EVENT_RELAY_CONNECTED,
	PIGEON_SESSION_EVENT_VERIFY_TIMEOUT,
	PIGEON_SESSION_EVENT_ALT_ERROR,
	PIGEON_SESSION_EVENT_RELAY_OK,
	PIGEON_SESSION_EVENT_BACKEND_REGISTER,
	PIGEON_SESSION_EVENT_CLIENT_CONNECT,
	PIGEON_SESSION_EVENT_CLIENT_DISCONNECT,
	PIGEON_SESSION_EVENT_BACKEND_DISCONNECT,
	PIGEON_SESSION_EVENT_RECV_SESSION_MESSAGE1,
	PIGEON_SESSION_EVENT_RECV_SESSION_CONFIRM,
	PIGEON_SESSION_EVENT_RECV_PAIR_CHECK,
	PIGEON_SESSION_EVENT_RECV_PATH_PONG,
	PIGEON_SESSION_EVENT_RECV_SESSION_MESSAGE2,
	PIGEON_SESSION_EVENT_RECV_CANDIDATES,
	PIGEON_SESSION_EVENT_RECV_PAIR_CHECK_ACK,
	PIGEON_SESSION_EVENT_RECV_PATH_PING,
	PIGEON_SESSION_EVENT_COUNT
} session_event_id;

// Session commands.
typedef enum {
	PIGEON_SESSION_CMD_WRITE_ACTIVE_STREAM = 0,
	PIGEON_SESSION_CMD_SEND_ACTIVE_DATAGRAM,
	PIGEON_SESSION_CMD_SEND_PATH_PING,
	PIGEON_SESSION_CMD_SEND_PATH_PONG,
	PIGEON_SESSION_CMD_SEND_CANDIDATES,
	PIGEON_SESSION_CMD_SEND_PAIR_CHECK,
	PIGEON_SESSION_CMD_SEND_PAIR_CHECK_ACK,
	PIGEON_SESSION_CMD_DIAL_CANDIDATE,
	PIGEON_SESSION_CMD_DELIVER_RECV,
	PIGEON_SESSION_CMD_DELIVER_RECV_ERROR,
	PIGEON_SESSION_CMD_DELIVER_RECV_DATAGRAM,
	PIGEON_SESSION_CMD_START_ALT_STREAM_READER,
	PIGEON_SESSION_CMD_STOP_ALT_STREAM_READER,
	PIGEON_SESSION_CMD_START_ALT_DG_READER,
	PIGEON_SESSION_CMD_STOP_ALT_DG_READER,
	PIGEON_SESSION_CMD_START_MONITOR,
	PIGEON_SESSION_CMD_STOP_MONITOR,
	PIGEON_SESSION_CMD_START_PONG_TIMEOUT,
	PIGEON_SESSION_CMD_CANCEL_PONG_TIMEOUT,
	PIGEON_SESSION_CMD_START_BACKOFF_TIMER,
	PIGEON_SESSION_CMD_CLOSE_ALT_PATH,
	PIGEON_SESSION_CMD_SIGNAL_ALT_READY,
	PIGEON_SESSION_CMD_RESET_ALT_READY,
	PIGEON_SESSION_CMD_SET_CRYPTO_DATAGRAM,
	PIGEON_SESSION_CMD_COUNT
} session_cmd_id;

// Wire constants.
#define PIGEON_WIRE_FRAG_HEADER_SIZE 8 // part header: msgID(4) + fragIdx(2) + totalFrags(2)
#define PIGEON_WIRE_MAX_DATAGRAM_PAYLOAD 1200 // max payload per QUIC datagram (bytes)
#define PIGEON_WIRE_FRAGMENT_TIMEOUT_MS 5000 /* ms */ // fragment reassembly timeout
#define PIGEON_WIRE_CAND_HOST "host" // host candidate (local interface address; what LAN-direct uses)
#define PIGEON_WIRE_CAND_SRFLX "srflx" // server-reflexive candidate (STUN-derived public address; Phase 1 STUN target)
#define PIGEON_WIRE_MAX_MESSAGE_SIZE 1048576 // max stream message size (1 MiB)
#define PIGEON_WIRE_LENGTH_PREFIX_SIZE 4 // big-endian length prefix size
#define PIGEON_WIRE_PING_INTERVAL_MS 5000 /* ms */ // health ping interval
#define PIGEON_WIRE_PONG_TIMEOUT_MS 4000 /* ms */ // pong reply timeout
#define PIGEON_WIRE_MAX_PING_FAILURES 3 // consecutive failures before fallback
#define PIGEON_WIRE_MAX_BACKOFF_LEVEL 5 // exponential backoff cap

// Guard and action callback types.
typedef bool (*pigeon_guard_fn)(void *ctx);
typedef int  (*pigeon_action_fn)(void *ctx);
typedef void (*pigeon_change_fn)(const char *var_name, void *ctx);

// Session backend state machine.
typedef struct {
	pigeon_backend_state state;
	const char * received_peer_static; // initiator static key decrypted from session_message1
	const char * received_client_eph; // initiator ephemeral from session_message1
	const char * backend_session_eph; // the backend's fresh ephemeral for this handshake (session_message2)
	const char * confirmed_session_key; // key the accepted confirm record was sealed under
	int ping_failures; // consecutive failed pings
	int backoff_level; // exponential backoff level
	const char * b_active_path; // backend active path
	const char * b_dispatcher_path; // backend datagram dispatcher binding
	const char * monitor_target; // health monitor target
	const char * alt_signal; // AltReady notification state
	pigeon_guard_fn guards[PIGEON_SESSION_GUARD_COUNT];
	pigeon_action_fn actions[PIGEON_SESSION_ACTION_COUNT];
	pigeon_change_fn on_change;
	void *userdata;
} pigeon_backend_machine;

void pigeon_backend_machine_init(pigeon_backend_machine *m);
int  pigeon_backend_handle_message(pigeon_backend_machine *m, session_msg_type msg);
int  pigeon_backend_step(pigeon_backend_machine *m, session_event_id event);

// Session client state machine.
typedef struct {
	pigeon_client_state state;
	const char * c_active_path; // client active path
	const char * c_dispatcher_path; // client datagram dispatcher binding
	const char * alt_signal; // AltReady notification state
	pigeon_guard_fn guards[PIGEON_SESSION_GUARD_COUNT];
	pigeon_action_fn actions[PIGEON_SESSION_ACTION_COUNT];
	pigeon_change_fn on_change;
	void *userdata;
} pigeon_client_machine;

void pigeon_client_machine_init(pigeon_client_machine *m);
int  pigeon_client_handle_message(pigeon_client_machine *m, session_msg_type msg);
int  pigeon_client_step(pigeon_client_machine *m, session_event_id event);

// Session relay state machine.
typedef struct {
	pigeon_relay_state state;
	const char * relay_bridge; // relay bridge state
	pigeon_guard_fn guards[PIGEON_SESSION_GUARD_COUNT];
	pigeon_action_fn actions[PIGEON_SESSION_ACTION_COUNT];
	pigeon_change_fn on_change;
	void *userdata;
} pigeon_relay_machine;

void pigeon_relay_machine_init(pigeon_relay_machine *m);
int  pigeon_relay_handle_message(pigeon_relay_machine *m, session_msg_type msg);
int  pigeon_relay_step(pigeon_relay_machine *m, session_event_id event);

#endif // PIGEON_SESSION_GEN_H
