// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Pigeon C client library — amalgamated source.
// Compile with -DPIGEON_CRYPTO_LIBSODIUM and link -lsodium.

#include "pigeon.h"
#include <string.h>

// --- Generated pairing-ceremony state machine ---




void pigeon_acceptor_machine_init(pigeon_acceptor_machine *m)
{
	memset(m, 0, sizeof(*m));
	m->state = PIGEON_ACCEPTOR_IDLE;
	m->acceptor_eph_pub = "none";
	m->acceptor_received_commit = "none";
	m->acceptor_received_eph_pub = "none";
	m->acceptor_received_identity = "none";
	m->acceptor_received_instance = "none";
	m->acceptor_commit_ok = "false";
	m->acceptor_user_confirmed = "false";
	m->acceptor_received_confirm = "false";
}

int pigeon_acceptor_handle_message(pigeon_acceptor_machine *m, pairing_ceremony_msg_type msg)
{
	if (m->state == PIGEON_ACCEPTOR_WAITING_FOR_HELLO && msg == PIGEON_PAIRINGCEREMONY_MSG_HELLO) {
		if (m->actions[PIGEON_PAIRINGCEREMONY_ACTION_STORE_COMMIT]) {
			int err = m->actions[PIGEON_PAIRINGCEREMONY_ACTION_STORE_COMMIT](m->userdata);
			if (err) return -err;
		}
		// acceptor_received_commit: recv_msg.commit (set by action)
		// acceptor_received_identity: recv_msg.identity_pub (set by action)
		// acceptor_received_instance: recv_msg.instance_id (set by action)
		m->state = PIGEON_ACCEPTOR_WAITING_FOR_REVEAL;
		return 1;
	}
	if (m->state == PIGEON_ACCEPTOR_WAITING_FOR_REVEAL && msg == PIGEON_PAIRINGCEREMONY_MSG_REVEAL) {
		if (m->actions[PIGEON_PAIRINGCEREMONY_ACTION_VERIFY_COMMIT_AND_DERIVE]) {
			int err = m->actions[PIGEON_PAIRINGCEREMONY_ACTION_VERIFY_COMMIT_AND_DERIVE](m->userdata);
			if (err) return -err;
		}
		// acceptor_received_eph_pub: recv_msg.eph_pub (set by action)
		// acceptor_commit_ok: IF CommitMatches(acceptor_received_commit, recv_msg.eph_pub) THEN "true" ELSE "false" (set by action)
		// acceptor_code: IF CommitMatches(acceptor_received_commit, recv_msg.eph_pub) THEN DeriveCode(acceptor_eph_pub, recv_msg.eph_pub) ELSE <<"none">> (set by action)
		m->state = PIGEON_ACCEPTOR_DERIVING_CODE;
		return 1;
	}
	if (m->state == PIGEON_ACCEPTOR_AWAITING_PEER_CONFIRM && msg == PIGEON_PAIRINGCEREMONY_MSG_CONFIRM_TO_ACCEPTOR) {
		if (m->actions[PIGEON_PAIRINGCEREMONY_ACTION_STORE_RECORD]) {
			int err = m->actions[PIGEON_PAIRINGCEREMONY_ACTION_STORE_RECORD](m->userdata);
			if (err) return -err;
		}
		m->acceptor_received_confirm = "true";
		if (m->on_change) m->on_change("acceptor_received_confirm", m->userdata);
		m->state = PIGEON_ACCEPTOR_PAIRED;
		return 1;
	}
	return 0;
}

int pigeon_acceptor_step(pigeon_acceptor_machine *m, pairing_ceremony_event_id event)
{
	if (m->state == PIGEON_ACCEPTOR_IDLE && event == PIGEON_PAIRINGCEREMONY_EVENT_PAIR_BEGIN) {
		if (m->actions[PIGEON_PAIRINGCEREMONY_ACTION_GEN_EPHEMERAL]) {
			int err = m->actions[PIGEON_PAIRINGCEREMONY_ACTION_GEN_EPHEMERAL](m->userdata);
			if (err) return -err;
		}
		m->acceptor_eph_pub = "acceptor_eph";
		if (m->on_change) m->on_change("acceptor_eph_pub", m->userdata);
		m->state = PIGEON_ACCEPTOR_GENERATING_EPHEMERAL;
		return 1;
	}
	if (m->state == PIGEON_ACCEPTOR_GENERATING_EPHEMERAL && event == PIGEON_PAIRINGCEREMONY_EVENT_EPHEMERAL_READY) {
		if (m->actions[PIGEON_PAIRINGCEREMONY_ACTION_REGISTER_RELAY]) {
			int err = m->actions[PIGEON_PAIRINGCEREMONY_ACTION_REGISTER_RELAY](m->userdata);
			if (err) return -err;
		}
		m->state = PIGEON_ACCEPTOR_REGISTERING_RELAY;
		return 1;
	}
	if (m->state == PIGEON_ACCEPTOR_REGISTERING_RELAY && event == PIGEON_PAIRINGCEREMONY_EVENT_RELAY_REGISTERED) {
		if (m->actions[PIGEON_PAIRINGCEREMONY_ACTION_EMIT_TOKEN]) {
			int err = m->actions[PIGEON_PAIRINGCEREMONY_ACTION_EMIT_TOKEN](m->userdata);
			if (err) return -err;
		}
		m->state = PIGEON_ACCEPTOR_WAITING_FOR_HELLO;
		return 1;
	}
	if (m->state == PIGEON_ACCEPTOR_DERIVING_CODE && event == PIGEON_PAIRINGCEREMONY_EVENT_CODE_READY) {
		m->state = PIGEON_ACCEPTOR_AWAITING_USER_CONFIRM;
		return 1;
	}
	if (m->state == PIGEON_ACCEPTOR_AWAITING_USER_CONFIRM && event == PIGEON_PAIRINGCEREMONY_EVENT_USER_CONFIRM) {
		m->acceptor_user_confirmed = "true";
		if (m->on_change) m->on_change("acceptor_user_confirmed", m->userdata);
		m->state = PIGEON_ACCEPTOR_AWAITING_PEER_CONFIRM;
		return 1;
	}
	if (m->state == PIGEON_ACCEPTOR_AWAITING_USER_CONFIRM && event == PIGEON_PAIRINGCEREMONY_EVENT_USER_CANCEL) {
		m->state = PIGEON_ACCEPTOR_ABORTED;
		return 1;
	}
	if (m->state == PIGEON_ACCEPTOR_AWAITING_PEER_CONFIRM && event == PIGEON_PAIRINGCEREMONY_EVENT_USER_CANCEL) {
		m->state = PIGEON_ACCEPTOR_ABORTED;
		return 1;
	}
	if (m->state == PIGEON_ACCEPTOR_WAITING_FOR_REVEAL && event == PIGEON_PAIRINGCEREMONY_EVENT_COMMIT_FAIL) {
		m->state = PIGEON_ACCEPTOR_ABORTED;
		return 1;
	}
	return 0;
}

void pigeon_initiator_machine_init(pigeon_initiator_machine *m)
{
	memset(m, 0, sizeof(*m));
	m->state = PIGEON_INITIATOR_IDLE;
	m->initiator_eph_pub = "none";
	m->initiator_commit = "none";
	m->received_acceptor_eph_pub = "none";
	m->received_acceptor_identity = "none";
	m->received_acceptor_instance = "none";
	m->initiator_received_eph_pub = "none";
	m->initiator_received_identity = "none";
	m->initiator_received_instance = "none";
	m->initiator_user_confirmed = "false";
	m->initiator_received_confirm = "false";
}

int pigeon_initiator_handle_message(pigeon_initiator_machine *m, pairing_ceremony_msg_type msg)
{
	if (m->state == PIGEON_INITIATOR_AWAITING_WELCOME && msg == PIGEON_PAIRINGCEREMONY_MSG_WELCOME) {
		if (m->actions[PIGEON_PAIRINGCEREMONY_ACTION_SEND_REVEAL]) {
			int err = m->actions[PIGEON_PAIRINGCEREMONY_ACTION_SEND_REVEAL](m->userdata);
			if (err) return -err;
		}
		// initiator_received_eph_pub: recv_msg.eph_pub (set by action)
		// initiator_received_identity: recv_msg.identity_pub (set by action)
		// initiator_received_instance: recv_msg.instance_id (set by action)
		m->state = PIGEON_INITIATOR_REVEALING;
		return 1;
	}
	if (m->state == PIGEON_INITIATOR_AWAITING_PEER_CONFIRM && msg == PIGEON_PAIRINGCEREMONY_MSG_CONFIRM_TO_INITIATOR) {
		if (m->actions[PIGEON_PAIRINGCEREMONY_ACTION_STORE_RECORD]) {
			int err = m->actions[PIGEON_PAIRINGCEREMONY_ACTION_STORE_RECORD](m->userdata);
			if (err) return -err;
		}
		m->initiator_received_confirm = "true";
		if (m->on_change) m->on_change("initiator_received_confirm", m->userdata);
		m->state = PIGEON_INITIATOR_PAIRED;
		return 1;
	}
	return 0;
}

int pigeon_initiator_step(pigeon_initiator_machine *m, pairing_ceremony_event_id event)
{
	if (m->state == PIGEON_INITIATOR_IDLE && event == PIGEON_PAIRINGCEREMONY_EVENT_TOKEN_RECEIVED) {
		if (m->actions[PIGEON_PAIRINGCEREMONY_ACTION_DECODE_TOKEN]) {
			int err = m->actions[PIGEON_PAIRINGCEREMONY_ACTION_DECODE_TOKEN](m->userdata);
			if (err) return -err;
		}
		m->received_acceptor_eph_pub = "acceptor_eph";
		if (m->on_change) m->on_change("received_acceptor_eph_pub", m->userdata);
		m->received_acceptor_identity = "acceptor_id";
		if (m->on_change) m->on_change("received_acceptor_identity", m->userdata);
		m->received_acceptor_instance = "acceptor_instance";
		if (m->on_change) m->on_change("received_acceptor_instance", m->userdata);
		m->state = PIGEON_INITIATOR_DECODING_TOKEN;
		return 1;
	}
	if (m->state == PIGEON_INITIATOR_DECODING_TOKEN && event == PIGEON_PAIRINGCEREMONY_EVENT_TOKEN_DECODED) {
		if (m->actions[PIGEON_PAIRINGCEREMONY_ACTION_GEN_EPHEMERAL]) {
			int err = m->actions[PIGEON_PAIRINGCEREMONY_ACTION_GEN_EPHEMERAL](m->userdata);
			if (err) return -err;
		}
		m->initiator_eph_pub = "initiator_eph";
		if (m->on_change) m->on_change("initiator_eph_pub", m->userdata);
		m->initiator_commit = "initiator_commit";
		if (m->on_change) m->on_change("initiator_commit", m->userdata);
		m->state = PIGEON_INITIATOR_GENERATING_EPHEMERAL;
		return 1;
	}
	if (m->state == PIGEON_INITIATOR_GENERATING_EPHEMERAL && event == PIGEON_PAIRINGCEREMONY_EVENT_EPHEMERAL_READY) {
		if (m->actions[PIGEON_PAIRINGCEREMONY_ACTION_DIAL_RELAY]) {
			int err = m->actions[PIGEON_PAIRINGCEREMONY_ACTION_DIAL_RELAY](m->userdata);
			if (err) return -err;
		}
		m->state = PIGEON_INITIATOR_CONNECTING_RELAY;
		return 1;
	}
	if (m->state == PIGEON_INITIATOR_CONNECTING_RELAY && event == PIGEON_PAIRINGCEREMONY_EVENT_RELAY_CONNECTED) {
		m->state = PIGEON_INITIATOR_AWAITING_WELCOME;
		return 1;
	}
	if (m->state == PIGEON_INITIATOR_REVEALING && event == PIGEON_PAIRINGCEREMONY_EVENT_REVEAL_SENT) {
		if (m->actions[PIGEON_PAIRINGCEREMONY_ACTION_DERIVE_CODE]) {
			int err = m->actions[PIGEON_PAIRINGCEREMONY_ACTION_DERIVE_CODE](m->userdata);
			if (err) return -err;
		}
		// initiator_code: DeriveCode(initiator_eph_pub, initiator_received_eph_pub) (set by action)
		m->state = PIGEON_INITIATOR_DERIVING_CODE;
		return 1;
	}
	if (m->state == PIGEON_INITIATOR_DERIVING_CODE && event == PIGEON_PAIRINGCEREMONY_EVENT_CODE_READY) {
		m->state = PIGEON_INITIATOR_AWAITING_USER_CONFIRM;
		return 1;
	}
	if (m->state == PIGEON_INITIATOR_AWAITING_USER_CONFIRM && event == PIGEON_PAIRINGCEREMONY_EVENT_USER_CONFIRM) {
		m->initiator_user_confirmed = "true";
		if (m->on_change) m->on_change("initiator_user_confirmed", m->userdata);
		m->state = PIGEON_INITIATOR_AWAITING_PEER_CONFIRM;
		return 1;
	}
	if (m->state == PIGEON_INITIATOR_AWAITING_USER_CONFIRM && event == PIGEON_PAIRINGCEREMONY_EVENT_USER_CANCEL) {
		m->state = PIGEON_INITIATOR_ABORTED;
		return 1;
	}
	if (m->state == PIGEON_INITIATOR_AWAITING_PEER_CONFIRM && event == PIGEON_PAIRINGCEREMONY_EVENT_USER_CANCEL) {
		m->state = PIGEON_INITIATOR_ABORTED;
		return 1;
	}
	return 0;
}


// --- Generated session state machine ---




void pigeon_backend_machine_init(pigeon_backend_machine *m)
{
	memset(m, 0, sizeof(*m));
	m->state = PIGEON_BACKEND_IDLE;
	m->current_token = "none";
	m->backend_ecdh_pub = "none";
	m->received_client_pub = "none";
	m->code_attempts = 0;
	m->device_secret = "none";
	m->received_device_id = "none";
	m->received_auth_nonce = "none";
	m->secret_published = false;
	m->ping_failures = 0;
	m->backoff_level = 0;
	m->b_active_path = "relay";
	m->b_dispatcher_path = "relay";
	m->monitor_target = "none";
	m->alt_signal = "pending";
}

int pigeon_backend_handle_message(pigeon_backend_machine *m, session_msg_type msg)
{
	if (m->state == PIGEON_BACKEND_WAITING_FOR_CLIENT && msg == PIGEON_SESSION_MSG_PAIR_HELLO && m->guards[PIGEON_SESSION_GUARD_TOKEN_VALID] && m->guards[PIGEON_SESSION_GUARD_TOKEN_VALID](m->userdata)) {
		if (m->actions[PIGEON_SESSION_ACTION_DERIVE_SECRET]) {
			int err = m->actions[PIGEON_SESSION_ACTION_DERIVE_SECRET](m->userdata);
			if (err) return -err;
		}
		// received_client_pub: recv_msg.pubkey (set by action)
		m->backend_ecdh_pub = "backend_pub";
		if (m->on_change) m->on_change("backend_ecdh_pub", m->userdata);
		// backend_shared_key: DeriveKey("backend_pub", recv_msg.pubkey) (set by action)
		// backend_code: DeriveCode("backend_pub", recv_msg.pubkey) (set by action)
		m->state = PIGEON_BACKEND_DERIVE_SECRET;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_WAITING_FOR_CLIENT && msg == PIGEON_SESSION_MSG_PAIR_HELLO && m->guards[PIGEON_SESSION_GUARD_TOKEN_INVALID] && m->guards[PIGEON_SESSION_GUARD_TOKEN_INVALID](m->userdata)) {
		m->state = PIGEON_BACKEND_IDLE;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_PAIRED && msg == PIGEON_SESSION_MSG_AUTH_REQUEST) {
		// received_device_id: recv_msg.device_id (set by action)
		// received_auth_nonce: recv_msg.nonce (set by action)
		m->state = PIGEON_BACKEND_AUTH_CHECK;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_CANDIDATES_ADVERTISED && msg == PIGEON_SESSION_MSG_PAIR_CHECK && m->guards[PIGEON_SESSION_GUARD_CHALLENGE_VALID] && m->guards[PIGEON_SESSION_GUARD_CHALLENGE_VALID](m->userdata)) {
		if (m->actions[PIGEON_SESSION_ACTION_ACTIVATE_LAN]) {
			int err = m->actions[PIGEON_SESSION_ACTION_ACTIVATE_LAN](m->userdata);
			if (err) return -err;
		}
		m->ping_failures = 0;
		if (m->on_change) m->on_change("ping_failures", m->userdata);
		m->backoff_level = 0;
		if (m->on_change) m->on_change("backoff_level", m->userdata);
		m->b_active_path = "alt";
		if (m->on_change) m->on_change("b_active_path", m->userdata);
		m->b_dispatcher_path = "alt";
		if (m->on_change) m->on_change("b_dispatcher_path", m->userdata);
		m->monitor_target = "alt";
		if (m->on_change) m->on_change("monitor_target", m->userdata);
		m->alt_signal = "ready";
		if (m->on_change) m->on_change("alt_signal", m->userdata);
		m->state = PIGEON_BACKEND_ALT_ACTIVE;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_CANDIDATES_ADVERTISED && msg == PIGEON_SESSION_MSG_PAIR_CHECK && m->guards[PIGEON_SESSION_GUARD_CHALLENGE_INVALID] && m->guards[PIGEON_SESSION_GUARD_CHALLENGE_INVALID](m->userdata)) {
		m->state = PIGEON_BACKEND_RELAY_CONNECTED;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_ALT_DEGRADED && msg == PIGEON_SESSION_MSG_PATH_PONG) {
		if (m->actions[PIGEON_SESSION_ACTION_RESET_FAILURES]) {
			int err = m->actions[PIGEON_SESSION_ACTION_RESET_FAILURES](m->userdata);
			if (err) return -err;
		}
		m->ping_failures = 0;
		if (m->on_change) m->on_change("ping_failures", m->userdata);
		m->state = PIGEON_BACKEND_ALT_ACTIVE;
		return 1;
	}
	return 0;
}

int pigeon_backend_step(pigeon_backend_machine *m, session_event_id event)
{
	if (m->state == PIGEON_BACKEND_IDLE && event == PIGEON_SESSION_EVENT_CLI_INIT_PAIR) {
		if (m->actions[PIGEON_SESSION_ACTION_GENERATE_TOKEN]) {
			int err = m->actions[PIGEON_SESSION_ACTION_GENERATE_TOKEN](m->userdata);
			if (err) return -err;
		}
		m->current_token = "tok_1";
		if (m->on_change) m->on_change("current_token", m->userdata);
		// active_tokens: active_tokens \union {"tok_1"} (set by action)
		m->state = PIGEON_BACKEND_GENERATE_TOKEN;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_GENERATE_TOKEN && event == PIGEON_SESSION_EVENT_TOKEN_CREATED) {
		if (m->actions[PIGEON_SESSION_ACTION_REGISTER_RELAY]) {
			int err = m->actions[PIGEON_SESSION_ACTION_REGISTER_RELAY](m->userdata);
			if (err) return -err;
		}
		m->state = PIGEON_BACKEND_REGISTER_RELAY;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_REGISTER_RELAY && event == PIGEON_SESSION_EVENT_RELAY_REGISTERED) {
		m->secret_published = true;
		if (m->on_change) m->on_change("secret_published", m->userdata);
		m->state = PIGEON_BACKEND_WAITING_FOR_CLIENT;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_DERIVE_SECRET && event == PIGEON_SESSION_EVENT_ECDH_COMPLETE) {
		m->state = PIGEON_BACKEND_SEND_ACK;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_SEND_ACK && event == PIGEON_SESSION_EVENT_SIGNAL_CODE_DISPLAY) {
		m->state = PIGEON_BACKEND_WAITING_FOR_CODE;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_WAITING_FOR_CODE && event == PIGEON_SESSION_EVENT_CLI_CODE_ENTERED) {
		// received_code: cli_entered_code (set by action)
		m->state = PIGEON_BACKEND_VALIDATE_CODE;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_VALIDATE_CODE && event == PIGEON_SESSION_EVENT_CHECK_CODE && m->guards[PIGEON_SESSION_GUARD_CODE_CORRECT] && m->guards[PIGEON_SESSION_GUARD_CODE_CORRECT](m->userdata)) {
		m->state = PIGEON_BACKEND_STORE_PAIRED;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_VALIDATE_CODE && event == PIGEON_SESSION_EVENT_CHECK_CODE && m->guards[PIGEON_SESSION_GUARD_CODE_WRONG] && m->guards[PIGEON_SESSION_GUARD_CODE_WRONG](m->userdata)) {
		m->code_attempts = m->code_attempts + 1;
		if (m->on_change) m->on_change("code_attempts", m->userdata);
		m->state = PIGEON_BACKEND_IDLE;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_STORE_PAIRED && event == PIGEON_SESSION_EVENT_FINALISE) {
		if (m->actions[PIGEON_SESSION_ACTION_STORE_DEVICE]) {
			int err = m->actions[PIGEON_SESSION_ACTION_STORE_DEVICE](m->userdata);
			if (err) return -err;
		}
		m->device_secret = "dev_secret_1";
		if (m->on_change) m->on_change("device_secret", m->userdata);
		// paired_devices: paired_devices \union {"device_1"} (set by action)
		// active_tokens: active_tokens \ {current_token} (set by action)
		// used_tokens: used_tokens \union {current_token} (set by action)
		m->state = PIGEON_BACKEND_PAIRED;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_AUTH_CHECK && event == PIGEON_SESSION_EVENT_VERIFY && m->guards[PIGEON_SESSION_GUARD_DEVICE_KNOWN] && m->guards[PIGEON_SESSION_GUARD_DEVICE_KNOWN](m->userdata)) {
		if (m->actions[PIGEON_SESSION_ACTION_VERIFY_DEVICE]) {
			int err = m->actions[PIGEON_SESSION_ACTION_VERIFY_DEVICE](m->userdata);
			if (err) return -err;
		}
		// auth_nonces_used: auth_nonces_used \union {received_auth_nonce} (set by action)
		m->state = PIGEON_BACKEND_SESSION_ACTIVE;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_AUTH_CHECK && event == PIGEON_SESSION_EVENT_VERIFY && m->guards[PIGEON_SESSION_GUARD_DEVICE_UNKNOWN] && m->guards[PIGEON_SESSION_GUARD_DEVICE_UNKNOWN](m->userdata)) {
		m->state = PIGEON_BACKEND_IDLE;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_SESSION_ACTIVE && event == PIGEON_SESSION_EVENT_SESSION_ESTABLISHED) {
		m->state = PIGEON_BACKEND_RELAY_CONNECTED;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_RELAY_CONNECTED && event == PIGEON_SESSION_EVENT_CANDIDATES_GATHERED) {
		m->state = PIGEON_BACKEND_CANDIDATES_ADVERTISED;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_CANDIDATES_ADVERTISED && event == PIGEON_SESSION_EVENT_CANDIDATES_TIMEOUT) {
		// backoff_level: Min(backoff_level + 1, max_backoff_level) (set by action)
		m->alt_signal = "pending";
		if (m->on_change) m->on_change("alt_signal", m->userdata);
		m->state = PIGEON_BACKEND_RELAY_BACKOFF;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_ALT_ACTIVE && event == PIGEON_SESSION_EVENT_PING_TICK) {
		m->state = PIGEON_BACKEND_ALT_ACTIVE;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_ALT_ACTIVE && event == PIGEON_SESSION_EVENT_PING_TIMEOUT) {
		m->ping_failures = 1;
		if (m->on_change) m->on_change("ping_failures", m->userdata);
		m->state = PIGEON_BACKEND_ALT_DEGRADED;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_ALT_DEGRADED && event == PIGEON_SESSION_EVENT_PING_TICK) {
		m->state = PIGEON_BACKEND_ALT_DEGRADED;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_ALT_ACTIVE && event == PIGEON_SESSION_EVENT_ALT_STREAM_ERROR) {
		if (m->actions[PIGEON_SESSION_ACTION_FALLBACK_TO_RELAY]) {
			int err = m->actions[PIGEON_SESSION_ACTION_FALLBACK_TO_RELAY](m->userdata);
			if (err) return -err;
		}
		// backoff_level: Min(backoff_level + 1, max_backoff_level) (set by action)
		m->b_active_path = "relay";
		if (m->on_change) m->on_change("b_active_path", m->userdata);
		m->b_dispatcher_path = "relay";
		if (m->on_change) m->on_change("b_dispatcher_path", m->userdata);
		m->monitor_target = "none";
		if (m->on_change) m->on_change("monitor_target", m->userdata);
		m->alt_signal = "pending";
		if (m->on_change) m->on_change("alt_signal", m->userdata);
		m->ping_failures = 0;
		if (m->on_change) m->on_change("ping_failures", m->userdata);
		m->state = PIGEON_BACKEND_RELAY_BACKOFF;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_ALT_DEGRADED && event == PIGEON_SESSION_EVENT_ALT_STREAM_ERROR) {
		if (m->actions[PIGEON_SESSION_ACTION_FALLBACK_TO_RELAY]) {
			int err = m->actions[PIGEON_SESSION_ACTION_FALLBACK_TO_RELAY](m->userdata);
			if (err) return -err;
		}
		// backoff_level: Min(backoff_level + 1, max_backoff_level) (set by action)
		m->b_active_path = "relay";
		if (m->on_change) m->on_change("b_active_path", m->userdata);
		m->b_dispatcher_path = "relay";
		if (m->on_change) m->on_change("b_dispatcher_path", m->userdata);
		m->monitor_target = "none";
		if (m->on_change) m->on_change("monitor_target", m->userdata);
		m->alt_signal = "pending";
		if (m->on_change) m->on_change("alt_signal", m->userdata);
		m->ping_failures = 0;
		if (m->on_change) m->on_change("ping_failures", m->userdata);
		m->state = PIGEON_BACKEND_RELAY_BACKOFF;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_ALT_DEGRADED && event == PIGEON_SESSION_EVENT_PING_TIMEOUT && m->guards[PIGEON_SESSION_GUARD_UNDER_MAX_FAILURES] && m->guards[PIGEON_SESSION_GUARD_UNDER_MAX_FAILURES](m->userdata)) {
		m->ping_failures = m->ping_failures + 1;
		if (m->on_change) m->on_change("ping_failures", m->userdata);
		m->state = PIGEON_BACKEND_ALT_DEGRADED;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_ALT_DEGRADED && event == PIGEON_SESSION_EVENT_PING_TIMEOUT && m->guards[PIGEON_SESSION_GUARD_AT_MAX_FAILURES] && m->guards[PIGEON_SESSION_GUARD_AT_MAX_FAILURES](m->userdata)) {
		if (m->actions[PIGEON_SESSION_ACTION_FALLBACK_TO_RELAY]) {
			int err = m->actions[PIGEON_SESSION_ACTION_FALLBACK_TO_RELAY](m->userdata);
			if (err) return -err;
		}
		// backoff_level: Min(backoff_level + 1, max_backoff_level) (set by action)
		m->b_active_path = "relay";
		if (m->on_change) m->on_change("b_active_path", m->userdata);
		m->b_dispatcher_path = "relay";
		if (m->on_change) m->on_change("b_dispatcher_path", m->userdata);
		m->monitor_target = "none";
		if (m->on_change) m->on_change("monitor_target", m->userdata);
		m->alt_signal = "pending";
		if (m->on_change) m->on_change("alt_signal", m->userdata);
		m->ping_failures = 0;
		if (m->on_change) m->on_change("ping_failures", m->userdata);
		m->state = PIGEON_BACKEND_RELAY_BACKOFF;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_RELAY_BACKOFF && event == PIGEON_SESSION_EVENT_BACKOFF_EXPIRED) {
		m->state = PIGEON_BACKEND_CANDIDATES_ADVERTISED;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_RELAY_BACKOFF && event == PIGEON_SESSION_EVENT_CANDIDATES_CHANGED) {
		m->backoff_level = 0;
		if (m->on_change) m->on_change("backoff_level", m->userdata);
		m->state = PIGEON_BACKEND_CANDIDATES_ADVERTISED;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_RELAY_CONNECTED && event == PIGEON_SESSION_EVENT_CANDIDATES_REFRESH_TICK && m->guards[PIGEON_SESSION_GUARD_LOCAL_CANDIDATES_AVAILABLE] && m->guards[PIGEON_SESSION_GUARD_LOCAL_CANDIDATES_AVAILABLE](m->userdata)) {
		m->state = PIGEON_BACKEND_CANDIDATES_ADVERTISED;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_CANDIDATES_ADVERTISED && event == PIGEON_SESSION_EVENT_APP_FORCE_FALLBACK) {
		m->alt_signal = "pending";
		if (m->on_change) m->on_change("alt_signal", m->userdata);
		m->state = PIGEON_BACKEND_RELAY_CONNECTED;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_ALT_ACTIVE && event == PIGEON_SESSION_EVENT_APP_FORCE_FALLBACK) {
		if (m->actions[PIGEON_SESSION_ACTION_FALLBACK_TO_RELAY]) {
			int err = m->actions[PIGEON_SESSION_ACTION_FALLBACK_TO_RELAY](m->userdata);
			if (err) return -err;
		}
		// backoff_level: Min(backoff_level + 1, max_backoff_level) (set by action)
		m->b_active_path = "relay";
		if (m->on_change) m->on_change("b_active_path", m->userdata);
		m->b_dispatcher_path = "relay";
		if (m->on_change) m->on_change("b_dispatcher_path", m->userdata);
		m->monitor_target = "none";
		if (m->on_change) m->on_change("monitor_target", m->userdata);
		m->alt_signal = "pending";
		if (m->on_change) m->on_change("alt_signal", m->userdata);
		m->ping_failures = 0;
		if (m->on_change) m->on_change("ping_failures", m->userdata);
		m->state = PIGEON_BACKEND_RELAY_BACKOFF;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_ALT_DEGRADED && event == PIGEON_SESSION_EVENT_APP_FORCE_FALLBACK) {
		if (m->actions[PIGEON_SESSION_ACTION_FALLBACK_TO_RELAY]) {
			int err = m->actions[PIGEON_SESSION_ACTION_FALLBACK_TO_RELAY](m->userdata);
			if (err) return -err;
		}
		// backoff_level: Min(backoff_level + 1, max_backoff_level) (set by action)
		m->b_active_path = "relay";
		if (m->on_change) m->on_change("b_active_path", m->userdata);
		m->b_dispatcher_path = "relay";
		if (m->on_change) m->on_change("b_dispatcher_path", m->userdata);
		m->monitor_target = "none";
		if (m->on_change) m->on_change("monitor_target", m->userdata);
		m->alt_signal = "pending";
		if (m->on_change) m->on_change("alt_signal", m->userdata);
		m->ping_failures = 0;
		if (m->on_change) m->on_change("ping_failures", m->userdata);
		m->state = PIGEON_BACKEND_RELAY_BACKOFF;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_RELAY_CONNECTED && event == PIGEON_SESSION_EVENT_DISCONNECT) {
		m->state = PIGEON_BACKEND_PAIRED;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_RELAY_CONNECTED && event == PIGEON_SESSION_EVENT_APP_SEND) {
		m->state = PIGEON_BACKEND_RELAY_CONNECTED;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_CANDIDATES_ADVERTISED && event == PIGEON_SESSION_EVENT_APP_SEND) {
		m->state = PIGEON_BACKEND_CANDIDATES_ADVERTISED;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_ALT_ACTIVE && event == PIGEON_SESSION_EVENT_APP_SEND) {
		m->state = PIGEON_BACKEND_ALT_ACTIVE;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_ALT_DEGRADED && event == PIGEON_SESSION_EVENT_APP_SEND) {
		m->state = PIGEON_BACKEND_ALT_DEGRADED;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_RELAY_BACKOFF && event == PIGEON_SESSION_EVENT_APP_SEND) {
		m->state = PIGEON_BACKEND_RELAY_BACKOFF;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_RELAY_CONNECTED && event == PIGEON_SESSION_EVENT_RELAY_STREAM_DATA) {
		m->state = PIGEON_BACKEND_RELAY_CONNECTED;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_CANDIDATES_ADVERTISED && event == PIGEON_SESSION_EVENT_RELAY_STREAM_DATA) {
		m->state = PIGEON_BACKEND_CANDIDATES_ADVERTISED;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_ALT_ACTIVE && event == PIGEON_SESSION_EVENT_RELAY_STREAM_DATA) {
		m->state = PIGEON_BACKEND_ALT_ACTIVE;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_ALT_DEGRADED && event == PIGEON_SESSION_EVENT_RELAY_STREAM_DATA) {
		m->state = PIGEON_BACKEND_ALT_DEGRADED;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_RELAY_BACKOFF && event == PIGEON_SESSION_EVENT_RELAY_STREAM_DATA) {
		m->state = PIGEON_BACKEND_RELAY_BACKOFF;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_RELAY_CONNECTED && event == PIGEON_SESSION_EVENT_RELAY_STREAM_ERROR) {
		m->state = PIGEON_BACKEND_RELAY_CONNECTED;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_CANDIDATES_ADVERTISED && event == PIGEON_SESSION_EVENT_RELAY_STREAM_ERROR) {
		m->state = PIGEON_BACKEND_CANDIDATES_ADVERTISED;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_ALT_ACTIVE && event == PIGEON_SESSION_EVENT_RELAY_STREAM_ERROR) {
		m->state = PIGEON_BACKEND_ALT_ACTIVE;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_ALT_DEGRADED && event == PIGEON_SESSION_EVENT_RELAY_STREAM_ERROR) {
		m->state = PIGEON_BACKEND_ALT_DEGRADED;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_RELAY_BACKOFF && event == PIGEON_SESSION_EVENT_RELAY_STREAM_ERROR) {
		m->state = PIGEON_BACKEND_RELAY_BACKOFF;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_RELAY_CONNECTED && event == PIGEON_SESSION_EVENT_APP_SEND_DATAGRAM) {
		m->state = PIGEON_BACKEND_RELAY_CONNECTED;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_CANDIDATES_ADVERTISED && event == PIGEON_SESSION_EVENT_APP_SEND_DATAGRAM) {
		m->state = PIGEON_BACKEND_CANDIDATES_ADVERTISED;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_ALT_ACTIVE && event == PIGEON_SESSION_EVENT_APP_SEND_DATAGRAM) {
		m->state = PIGEON_BACKEND_ALT_ACTIVE;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_ALT_DEGRADED && event == PIGEON_SESSION_EVENT_APP_SEND_DATAGRAM) {
		m->state = PIGEON_BACKEND_ALT_DEGRADED;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_RELAY_BACKOFF && event == PIGEON_SESSION_EVENT_APP_SEND_DATAGRAM) {
		m->state = PIGEON_BACKEND_RELAY_BACKOFF;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_RELAY_CONNECTED && event == PIGEON_SESSION_EVENT_RELAY_DATAGRAM) {
		m->state = PIGEON_BACKEND_RELAY_CONNECTED;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_CANDIDATES_ADVERTISED && event == PIGEON_SESSION_EVENT_RELAY_DATAGRAM) {
		m->state = PIGEON_BACKEND_CANDIDATES_ADVERTISED;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_ALT_ACTIVE && event == PIGEON_SESSION_EVENT_RELAY_DATAGRAM) {
		m->state = PIGEON_BACKEND_ALT_ACTIVE;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_ALT_DEGRADED && event == PIGEON_SESSION_EVENT_RELAY_DATAGRAM) {
		m->state = PIGEON_BACKEND_ALT_DEGRADED;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_RELAY_BACKOFF && event == PIGEON_SESSION_EVENT_RELAY_DATAGRAM) {
		m->state = PIGEON_BACKEND_RELAY_BACKOFF;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_ALT_ACTIVE && event == PIGEON_SESSION_EVENT_ALT_STREAM_DATA) {
		m->state = PIGEON_BACKEND_ALT_ACTIVE;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_ALT_DEGRADED && event == PIGEON_SESSION_EVENT_ALT_STREAM_DATA) {
		m->state = PIGEON_BACKEND_ALT_DEGRADED;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_ALT_ACTIVE && event == PIGEON_SESSION_EVENT_ALT_DATAGRAM) {
		m->state = PIGEON_BACKEND_ALT_ACTIVE;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_ALT_DEGRADED && event == PIGEON_SESSION_EVENT_ALT_DATAGRAM) {
		m->state = PIGEON_BACKEND_ALT_DEGRADED;
		return 1;
	}
	return 0;
}

void pigeon_client_machine_init(pigeon_client_machine *m)
{
	memset(m, 0, sizeof(*m));
	m->state = PIGEON_CLIENT_IDLE;
	m->received_backend_pub = "none";
	m->c_active_path = "relay";
	m->c_dispatcher_path = "relay";
	m->alt_signal = "pending";
}

int pigeon_client_handle_message(pigeon_client_machine *m, session_msg_type msg)
{
	if (m->state == PIGEON_CLIENT_WAIT_ACK && msg == PIGEON_SESSION_MSG_PAIR_HELLO_ACK) {
		if (m->actions[PIGEON_SESSION_ACTION_DERIVE_SECRET]) {
			int err = m->actions[PIGEON_SESSION_ACTION_DERIVE_SECRET](m->userdata);
			if (err) return -err;
		}
		// received_backend_pub: recv_msg.pubkey (set by action)
		// client_shared_key: DeriveKey("client_pub", recv_msg.pubkey) (set by action)
		m->state = PIGEON_CLIENT_E2E_READY;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_E2E_READY && msg == PIGEON_SESSION_MSG_PAIR_CONFIRM) {
		// client_code: DeriveCode(received_backend_pub, "client_pub") (set by action)
		m->state = PIGEON_CLIENT_SHOW_CODE;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_WAIT_PAIR_COMPLETE && msg == PIGEON_SESSION_MSG_PAIR_COMPLETE) {
		if (m->actions[PIGEON_SESSION_ACTION_STORE_SECRET]) {
			int err = m->actions[PIGEON_SESSION_ACTION_STORE_SECRET](m->userdata);
			if (err) return -err;
		}
		m->state = PIGEON_CLIENT_PAIRED;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_SEND_AUTH && msg == PIGEON_SESSION_MSG_AUTH_OK) {
		m->state = PIGEON_CLIENT_SESSION_ACTIVE;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_RELAY_CONNECTED && msg == PIGEON_SESSION_MSG_CANDIDATES && m->guards[PIGEON_SESSION_GUARD_ALT_ENABLED] && m->guards[PIGEON_SESSION_GUARD_ALT_ENABLED](m->userdata)) {
		if (m->actions[PIGEON_SESSION_ACTION_DIAL_CANDIDATE]) {
			int err = m->actions[PIGEON_SESSION_ACTION_DIAL_CANDIDATE](m->userdata);
			if (err) return -err;
		}
		m->state = PIGEON_CLIENT_PAIR_DIALING;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_RELAY_CONNECTED && msg == PIGEON_SESSION_MSG_CANDIDATES && m->guards[PIGEON_SESSION_GUARD_ALT_DISABLED] && m->guards[PIGEON_SESSION_GUARD_ALT_DISABLED](m->userdata)) {
		m->state = PIGEON_CLIENT_RELAY_CONNECTED;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_PAIR_CHECKING && msg == PIGEON_SESSION_MSG_PAIR_CHECK_ACK) {
		if (m->actions[PIGEON_SESSION_ACTION_ACTIVATE_LAN]) {
			int err = m->actions[PIGEON_SESSION_ACTION_ACTIVATE_LAN](m->userdata);
			if (err) return -err;
		}
		m->c_active_path = "alt";
		if (m->on_change) m->on_change("c_active_path", m->userdata);
		m->c_dispatcher_path = "alt";
		if (m->on_change) m->on_change("c_dispatcher_path", m->userdata);
		m->alt_signal = "ready";
		if (m->on_change) m->on_change("alt_signal", m->userdata);
		m->state = PIGEON_CLIENT_ALT_ACTIVE;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_ALT_ACTIVE && msg == PIGEON_SESSION_MSG_PATH_PING) {
		m->state = PIGEON_CLIENT_ALT_ACTIVE;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_ALT_ACTIVE && msg == PIGEON_SESSION_MSG_CANDIDATES && m->guards[PIGEON_SESSION_GUARD_ALT_ENABLED] && m->guards[PIGEON_SESSION_GUARD_ALT_ENABLED](m->userdata)) {
		if (m->actions[PIGEON_SESSION_ACTION_DIAL_CANDIDATE]) {
			int err = m->actions[PIGEON_SESSION_ACTION_DIAL_CANDIDATE](m->userdata);
			if (err) return -err;
		}
		m->state = PIGEON_CLIENT_PAIR_DIALING;
		return 1;
	}
	return 0;
}

int pigeon_client_step(pigeon_client_machine *m, session_event_id event)
{
	if (m->state == PIGEON_CLIENT_IDLE && event == PIGEON_SESSION_EVENT_BACKCHANNEL_RECEIVED) {
		m->state = PIGEON_CLIENT_OBTAIN_BACKCHANNEL_SECRET;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_OBTAIN_BACKCHANNEL_SECRET && event == PIGEON_SESSION_EVENT_SECRET_PARSED) {
		m->state = PIGEON_CLIENT_CONNECT_RELAY;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_CONNECT_RELAY && event == PIGEON_SESSION_EVENT_RELAY_CONNECTED) {
		m->state = PIGEON_CLIENT_GEN_KEY_PAIR;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_GEN_KEY_PAIR && event == PIGEON_SESSION_EVENT_KEY_PAIR_GENERATED) {
		if (m->actions[PIGEON_SESSION_ACTION_SEND_PAIR_HELLO]) {
			int err = m->actions[PIGEON_SESSION_ACTION_SEND_PAIR_HELLO](m->userdata);
			if (err) return -err;
		}
		m->state = PIGEON_CLIENT_WAIT_ACK;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_SHOW_CODE && event == PIGEON_SESSION_EVENT_CODE_DISPLAYED) {
		m->state = PIGEON_CLIENT_WAIT_PAIR_COMPLETE;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_PAIRED && event == PIGEON_SESSION_EVENT_APP_LAUNCH) {
		m->state = PIGEON_CLIENT_RECONNECT;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_RECONNECT && event == PIGEON_SESSION_EVENT_RELAY_CONNECTED) {
		m->state = PIGEON_CLIENT_SEND_AUTH;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_SESSION_ACTIVE && event == PIGEON_SESSION_EVENT_SESSION_ESTABLISHED) {
		m->state = PIGEON_CLIENT_RELAY_CONNECTED;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_PAIR_DIALING && event == PIGEON_SESSION_EVENT_DIAL_OK) {
		m->state = PIGEON_CLIENT_PAIR_CHECKING;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_PAIR_DIALING && event == PIGEON_SESSION_EVENT_DIAL_FAILED) {
		m->state = PIGEON_CLIENT_RELAY_CONNECTED;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_PAIR_CHECKING && event == PIGEON_SESSION_EVENT_VERIFY_TIMEOUT) {
		m->c_dispatcher_path = "relay";
		if (m->on_change) m->on_change("c_dispatcher_path", m->userdata);
		m->state = PIGEON_CLIENT_RELAY_CONNECTED;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_ALT_ACTIVE && event == PIGEON_SESSION_EVENT_ALT_ERROR) {
		if (m->actions[PIGEON_SESSION_ACTION_FALLBACK_TO_RELAY]) {
			int err = m->actions[PIGEON_SESSION_ACTION_FALLBACK_TO_RELAY](m->userdata);
			if (err) return -err;
		}
		m->c_active_path = "relay";
		if (m->on_change) m->on_change("c_active_path", m->userdata);
		m->c_dispatcher_path = "relay";
		if (m->on_change) m->on_change("c_dispatcher_path", m->userdata);
		m->alt_signal = "pending";
		if (m->on_change) m->on_change("alt_signal", m->userdata);
		m->state = PIGEON_CLIENT_RELAY_FALLBACK;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_ALT_ACTIVE && event == PIGEON_SESSION_EVENT_ALT_STREAM_ERROR) {
		if (m->actions[PIGEON_SESSION_ACTION_FALLBACK_TO_RELAY]) {
			int err = m->actions[PIGEON_SESSION_ACTION_FALLBACK_TO_RELAY](m->userdata);
			if (err) return -err;
		}
		m->c_active_path = "relay";
		if (m->on_change) m->on_change("c_active_path", m->userdata);
		m->c_dispatcher_path = "relay";
		if (m->on_change) m->on_change("c_dispatcher_path", m->userdata);
		m->alt_signal = "pending";
		if (m->on_change) m->on_change("alt_signal", m->userdata);
		m->state = PIGEON_CLIENT_RELAY_FALLBACK;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_RELAY_FALLBACK && event == PIGEON_SESSION_EVENT_RELAY_OK) {
		m->state = PIGEON_CLIENT_RELAY_CONNECTED;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_PAIR_DIALING && event == PIGEON_SESSION_EVENT_APP_FORCE_FALLBACK) {
		m->state = PIGEON_CLIENT_RELAY_CONNECTED;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_PAIR_CHECKING && event == PIGEON_SESSION_EVENT_APP_FORCE_FALLBACK) {
		m->c_dispatcher_path = "relay";
		if (m->on_change) m->on_change("c_dispatcher_path", m->userdata);
		m->state = PIGEON_CLIENT_RELAY_CONNECTED;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_ALT_ACTIVE && event == PIGEON_SESSION_EVENT_APP_FORCE_FALLBACK) {
		if (m->actions[PIGEON_SESSION_ACTION_FALLBACK_TO_RELAY]) {
			int err = m->actions[PIGEON_SESSION_ACTION_FALLBACK_TO_RELAY](m->userdata);
			if (err) return -err;
		}
		m->c_active_path = "relay";
		if (m->on_change) m->on_change("c_active_path", m->userdata);
		m->c_dispatcher_path = "relay";
		if (m->on_change) m->on_change("c_dispatcher_path", m->userdata);
		m->alt_signal = "pending";
		if (m->on_change) m->on_change("alt_signal", m->userdata);
		m->state = PIGEON_CLIENT_RELAY_CONNECTED;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_RELAY_CONNECTED && event == PIGEON_SESSION_EVENT_DISCONNECT) {
		m->state = PIGEON_CLIENT_PAIRED;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_RELAY_CONNECTED && event == PIGEON_SESSION_EVENT_APP_SEND) {
		m->state = PIGEON_CLIENT_RELAY_CONNECTED;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_PAIR_DIALING && event == PIGEON_SESSION_EVENT_APP_SEND) {
		m->state = PIGEON_CLIENT_PAIR_DIALING;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_PAIR_CHECKING && event == PIGEON_SESSION_EVENT_APP_SEND) {
		m->state = PIGEON_CLIENT_PAIR_CHECKING;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_ALT_ACTIVE && event == PIGEON_SESSION_EVENT_APP_SEND) {
		m->state = PIGEON_CLIENT_ALT_ACTIVE;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_RELAY_FALLBACK && event == PIGEON_SESSION_EVENT_APP_SEND) {
		m->state = PIGEON_CLIENT_RELAY_FALLBACK;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_RELAY_CONNECTED && event == PIGEON_SESSION_EVENT_RELAY_STREAM_DATA) {
		m->state = PIGEON_CLIENT_RELAY_CONNECTED;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_PAIR_DIALING && event == PIGEON_SESSION_EVENT_RELAY_STREAM_DATA) {
		m->state = PIGEON_CLIENT_PAIR_DIALING;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_PAIR_CHECKING && event == PIGEON_SESSION_EVENT_RELAY_STREAM_DATA) {
		m->state = PIGEON_CLIENT_PAIR_CHECKING;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_ALT_ACTIVE && event == PIGEON_SESSION_EVENT_RELAY_STREAM_DATA) {
		m->state = PIGEON_CLIENT_ALT_ACTIVE;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_RELAY_FALLBACK && event == PIGEON_SESSION_EVENT_RELAY_STREAM_DATA) {
		m->state = PIGEON_CLIENT_RELAY_FALLBACK;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_RELAY_CONNECTED && event == PIGEON_SESSION_EVENT_RELAY_STREAM_ERROR) {
		m->state = PIGEON_CLIENT_RELAY_CONNECTED;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_PAIR_DIALING && event == PIGEON_SESSION_EVENT_RELAY_STREAM_ERROR) {
		m->state = PIGEON_CLIENT_PAIR_DIALING;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_PAIR_CHECKING && event == PIGEON_SESSION_EVENT_RELAY_STREAM_ERROR) {
		m->state = PIGEON_CLIENT_PAIR_CHECKING;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_ALT_ACTIVE && event == PIGEON_SESSION_EVENT_RELAY_STREAM_ERROR) {
		m->state = PIGEON_CLIENT_ALT_ACTIVE;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_RELAY_FALLBACK && event == PIGEON_SESSION_EVENT_RELAY_STREAM_ERROR) {
		m->state = PIGEON_CLIENT_RELAY_FALLBACK;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_RELAY_CONNECTED && event == PIGEON_SESSION_EVENT_APP_SEND_DATAGRAM) {
		m->state = PIGEON_CLIENT_RELAY_CONNECTED;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_PAIR_DIALING && event == PIGEON_SESSION_EVENT_APP_SEND_DATAGRAM) {
		m->state = PIGEON_CLIENT_PAIR_DIALING;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_PAIR_CHECKING && event == PIGEON_SESSION_EVENT_APP_SEND_DATAGRAM) {
		m->state = PIGEON_CLIENT_PAIR_CHECKING;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_ALT_ACTIVE && event == PIGEON_SESSION_EVENT_APP_SEND_DATAGRAM) {
		m->state = PIGEON_CLIENT_ALT_ACTIVE;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_RELAY_FALLBACK && event == PIGEON_SESSION_EVENT_APP_SEND_DATAGRAM) {
		m->state = PIGEON_CLIENT_RELAY_FALLBACK;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_RELAY_CONNECTED && event == PIGEON_SESSION_EVENT_RELAY_DATAGRAM) {
		m->state = PIGEON_CLIENT_RELAY_CONNECTED;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_PAIR_DIALING && event == PIGEON_SESSION_EVENT_RELAY_DATAGRAM) {
		m->state = PIGEON_CLIENT_PAIR_DIALING;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_PAIR_CHECKING && event == PIGEON_SESSION_EVENT_RELAY_DATAGRAM) {
		m->state = PIGEON_CLIENT_PAIR_CHECKING;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_ALT_ACTIVE && event == PIGEON_SESSION_EVENT_RELAY_DATAGRAM) {
		m->state = PIGEON_CLIENT_ALT_ACTIVE;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_RELAY_FALLBACK && event == PIGEON_SESSION_EVENT_RELAY_DATAGRAM) {
		m->state = PIGEON_CLIENT_RELAY_FALLBACK;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_ALT_ACTIVE && event == PIGEON_SESSION_EVENT_ALT_STREAM_DATA) {
		m->state = PIGEON_CLIENT_ALT_ACTIVE;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_ALT_ACTIVE && event == PIGEON_SESSION_EVENT_ALT_DATAGRAM) {
		m->state = PIGEON_CLIENT_ALT_ACTIVE;
		return 1;
	}
	return 0;
}

void pigeon_relay_machine_init(pigeon_relay_machine *m)
{
	memset(m, 0, sizeof(*m));
	m->state = PIGEON_RELAY_IDLE;
	m->relay_bridge = "idle";
}

int pigeon_relay_handle_message(pigeon_relay_machine *m, session_msg_type msg)
{
	return 0;
}

int pigeon_relay_step(pigeon_relay_machine *m, session_event_id event)
{
	if (m->state == PIGEON_RELAY_IDLE && event == PIGEON_SESSION_EVENT_BACKEND_REGISTER) {
		m->state = PIGEON_RELAY_BACKEND_REGISTERED;
		return 1;
	}
	if (m->state == PIGEON_RELAY_BACKEND_REGISTERED && event == PIGEON_SESSION_EVENT_CLIENT_CONNECT) {
		if (m->actions[PIGEON_SESSION_ACTION_BRIDGE_STREAMS]) {
			int err = m->actions[PIGEON_SESSION_ACTION_BRIDGE_STREAMS](m->userdata);
			if (err) return -err;
		}
		m->relay_bridge = "active";
		if (m->on_change) m->on_change("relay_bridge", m->userdata);
		m->state = PIGEON_RELAY_BRIDGED;
		return 1;
	}
	if (m->state == PIGEON_RELAY_BRIDGED && event == PIGEON_SESSION_EVENT_CLIENT_DISCONNECT) {
		if (m->actions[PIGEON_SESSION_ACTION_UNBRIDGE]) {
			int err = m->actions[PIGEON_SESSION_ACTION_UNBRIDGE](m->userdata);
			if (err) return -err;
		}
		m->relay_bridge = "idle";
		if (m->on_change) m->on_change("relay_bridge", m->userdata);
		m->state = PIGEON_RELAY_BACKEND_REGISTERED;
		return 1;
	}
	if (m->state == PIGEON_RELAY_BACKEND_REGISTERED && event == PIGEON_SESSION_EVENT_BACKEND_DISCONNECT) {
		m->state = PIGEON_RELAY_IDLE;
		return 1;
	}
	return 0;
}


// --- Activation handshake driver ---



// pigeon.h gives us pigeon_transport / pigeon_stream_handle /
// pigeon_pairing_record. session_gen.h gives us the SessionMachine
// state / event constants and the per-side machine struct
// definitions. Post-T32.1's protogen rename of the COUNT sentinels,
// pairingceremony_gen.h (transitively via pigeon.h) and
// session_gen.h coexist in one TU without enumerator collisions.



// Maximum on-the-wire payload for an auth_request / auth_ok frame.
// auth_request: 1 (tag) + 10 (max uvarint) + 128 (max device id) = 139
// auth_ok rejected: 1 (tag) + 1 (flag) + 10 (uvarint) + 256 (reason) = 268
// Round up generously.
#define PIGEON_AUTH_MAX_PAYLOAD 512

// ---------- uvarint helpers ----------
//
// Mirror of encoding/binary.PutUvarint and Uvarint (LEB128). Match
// the wire bytes the Go side writes.

static int auth_uvarint_encode(uint64_t v, uint8_t *buf, size_t buf_len)
{
    size_t off = 0;
    while (v >= 0x80) {
        if (off >= buf_len) return -1;
        buf[off++] = (uint8_t)(v) | 0x80;
        v >>= 7;
    }
    if (off >= buf_len) return -1;
    buf[off++] = (uint8_t)v;
    return (int)off;
}

// Decode a uvarint from buf. On success, *out gets the value, *consumed
// gets the number of bytes read. Returns 0 / -1.
static int auth_uvarint_decode(const uint8_t *buf, size_t buf_len,
                               uint64_t *out, size_t *consumed)
{
    uint64_t v = 0;
    unsigned shift = 0;
    size_t off = 0;
    while (off < buf_len) {
        uint8_t b = buf[off++];
        if (shift >= 64) return -1;
        v |= ((uint64_t)(b & 0x7F)) << shift;
        if ((b & 0x80) == 0) {
            *out = v;
            *consumed = off;
            return 0;
        }
        shift += 7;
    }
    return -1; // truncated
}

// ---------- wire encoders / decoders ----------

int pigeon_encode_auth_request(const char *device_id,
                               const uint8_t *nonce,
                               const char *route,
                               uint8_t *buf, size_t buf_len)
{
    if (buf_len < 1) return -1;
    buf[0] = PIGEON_AUTH_MSG_TAG_AUTH_REQUEST;
    size_t off = 1;

    size_t id_len = strlen(device_id);
    if (id_len > PIGEON_AUTH_MAX_DEVICE_ID) return -1;

    int n = auth_uvarint_encode((uint64_t)id_len, buf + off, buf_len - off);
    if (n < 0) return -1;
    off += (size_t)n;

    if (off + id_len > buf_len) return -1;
    memcpy(buf + off, device_id, id_len);
    off += id_len;

    if (off + PIGEON_AUTH_NONCE_LEN > buf_len) return -1;
    memcpy(buf + off, nonce, PIGEON_AUTH_NONCE_LEN);
    off += PIGEON_AUTH_NONCE_LEN;

    size_t route_len = (route != NULL) ? strlen(route) : 0;
    if (route_len > PIGEON_AUTH_MAX_ROUTE) return -1;
    n = auth_uvarint_encode((uint64_t)route_len, buf + off, buf_len - off);
    if (n < 0) return -1;
    off += (size_t)n;
    if (off + route_len > buf_len) return -1;
    if (route_len > 0) memcpy(buf + off, route, route_len);
    off += route_len;
    return (int)off;
}

int pigeon_decode_auth_request(const uint8_t *payload, size_t payload_len,
                               char *out_device_id, size_t out_cap,
                               uint8_t *out_nonce,
                               char *out_route, size_t out_route_cap)
{
    if (payload_len < 1) return -1;
    if (payload[0] != PIGEON_AUTH_MSG_TAG_AUTH_REQUEST) return -1;
    size_t off = 1;

    uint64_t id_len = 0;
    size_t consumed = 0;
    if (auth_uvarint_decode(payload + off, payload_len - off, &id_len, &consumed) != 0) return -1;
    off += consumed;
    if (id_len > PIGEON_AUTH_MAX_DEVICE_ID) return -1;
    if (off + id_len + PIGEON_AUTH_NONCE_LEN > payload_len) return -1;
    if (id_len + 1 > out_cap) return -1;
    memcpy(out_device_id, payload + off, (size_t)id_len);
    out_device_id[id_len] = '\0';
    off += (size_t)id_len;

    memcpy(out_nonce, payload + off, PIGEON_AUTH_NONCE_LEN);
    off += PIGEON_AUTH_NONCE_LEN;

    uint64_t route_len = 0;
    if (auth_uvarint_decode(payload + off, payload_len - off, &route_len, &consumed) != 0) return -1;
    off += consumed;
    if (route_len > PIGEON_AUTH_MAX_ROUTE) return -1;
    if (off + route_len != payload_len) return -1;
    if (out_route != NULL && out_route_cap > 0) {
        if (route_len + 1 > out_route_cap) return -1;
        if (route_len > 0) memcpy(out_route, payload + off, (size_t)route_len);
        out_route[route_len] = '\0';
    }
    return 0;
}

int pigeon_encode_auth_ok(bool ok, const char *reason,
                          uint8_t *buf, size_t buf_len)
{
    if (buf_len < 2) return -1;
    buf[0] = PIGEON_AUTH_MSG_TAG_AUTH_OK;
    if (ok) {
        buf[1] = PIGEON_AUTH_OK_ACCEPTED;
        return 2;
    }
    buf[1] = PIGEON_AUTH_OK_REJECTED;
    size_t off = 2;
    size_t r_len = (reason != NULL) ? strlen(reason) : 0;
    if (r_len > PIGEON_AUTH_MAX_REASON) return -1;

    int n = auth_uvarint_encode((uint64_t)r_len, buf + off, buf_len - off);
    if (n < 0) return -1;
    off += (size_t)n;

    if (off + r_len > buf_len) return -1;
    if (r_len > 0) memcpy(buf + off, reason, r_len);
    off += r_len;
    return (int)off;
}

int pigeon_decode_auth_ok(const uint8_t *payload, size_t payload_len,
                          bool *out_ok,
                          char *out_reason, size_t out_reason_cap)
{
    if (payload_len < 2) return -1;
    if (payload[0] != PIGEON_AUTH_MSG_TAG_AUTH_OK) return -1;
    switch (payload[1]) {
    case PIGEON_AUTH_OK_ACCEPTED:
        *out_ok = true;
        if (out_reason != NULL && out_reason_cap > 0) out_reason[0] = '\0';
        return 0;
    case PIGEON_AUTH_OK_REJECTED: {
        *out_ok = false;
        uint64_t r_len = 0;
        size_t consumed = 0;
        if (auth_uvarint_decode(payload + 2, payload_len - 2, &r_len, &consumed) != 0) return -1;
        if (r_len > PIGEON_AUTH_MAX_REASON) return -1;
        if (2 + consumed + r_len != payload_len) return -1;
        if (out_reason != NULL && out_reason_cap > 0) {
            size_t copy = (r_len < out_reason_cap - 1) ? r_len : out_reason_cap - 1;
            if (copy > 0) memcpy(out_reason, payload + 2 + consumed, copy);
            out_reason[copy] = '\0';
        }
        return 0;
    }
    default:
        return -1;
    }
}

// ---------- per-side drive helpers ----------

// Guard predicates for the backend's device_known / device_unknown
// branch in the AuthCheck → SessionActive transition. The callbacks
// wrap a stack-allocated bool; passing it via the machine's
// userdata field lets the spec drive the branch without us having
// to type-pun the machine struct.
typedef struct {
    bool known;
} backend_auth_ctx;

static bool backend_device_known(void *ctx)
{
    return ((backend_auth_ctx *)ctx)->known;
}

static bool backend_device_unknown(void *ctx)
{
    return !((backend_auth_ctx *)ctx)->known;
}

int pigeon_run_backend_activation(const void *transport_v,
                                  void *stream_v,
                                  pigeon_resolve_device_fn resolve,
                                  void *resolve_userdata,
                                  void *out_machine_v,
                                  char *out_device_id, size_t out_device_id_cap,
                                  void *out_record,
                                  uint8_t *out_nonce,
                                  char *out_route, size_t out_route_cap)
{
    const pigeon_transport *transport = (const pigeon_transport *)transport_v;
    pigeon_stream_handle   *stream    = (pigeon_stream_handle *)stream_v;
    pigeon_backend_machine *machine   = (pigeon_backend_machine *)out_machine_v;

    if (out_device_id_cap > 0) out_device_id[0] = '\0';
    if (out_route != NULL && out_route_cap > 0) out_route[0] = '\0';

    // Read the auth_request from the primary stream.
    uint8_t buf[PIGEON_AUTH_MAX_PAYLOAD];
    size_t  in_len = 0;
    if (transport->recv_on_stream(transport->userdata, stream,
                                  buf, sizeof(buf), &in_len) != 0) {
        return -1;
    }
    char device_id[PIGEON_AUTH_MAX_DEVICE_ID + 1];
    uint8_t nonce_buf[PIGEON_AUTH_NONCE_LEN];
    char route_buf[PIGEON_AUTH_MAX_ROUTE + 1];
    if (pigeon_decode_auth_request(buf, in_len,
                                   device_id, sizeof(device_id),
                                   nonce_buf,
                                   route_buf, sizeof(route_buf)) != 0) {
        return -1;
    }
    if (out_route != NULL && out_route_cap > 0) {
        size_t rl = strlen(route_buf);
        if (rl + 1 > out_route_cap) return -1;
        memcpy(out_route, route_buf, rl + 1);
    }
    // Surface the decoded device ID to the caller before doing any
    // further work (matches Go's runBackendActivation tri-valued
    // contract: caller can distinguish wire-decode failure from
    // resolved-but-rejected).
    size_t did_len = strlen(device_id);
    if (did_len + 1 > out_device_id_cap) return -1;
    memcpy(out_device_id, device_id, did_len + 1);

    // Pre-seed the per-client backend machine at Paired with the
    // resolved device id. This matches Go's
    // newBackendActivationMachine — the lookup itself stays outside
    // the spec; the spec sees only the device_known / device_unknown
    // guard outcome.
    pigeon_backend_machine_init(machine);
    machine->state = PIGEON_BACKEND_PAIRED;
    machine->received_device_id = device_id; // stack pointer is OK,
                                             // machine is consumed
                                             // before this returns.

    backend_auth_ctx auth_ctx;
    auth_ctx.known = (resolve(resolve_userdata, device_id, out_record) == 0);

    machine->guards[PIGEON_SESSION_GUARD_DEVICE_KNOWN]   = backend_device_known;
    machine->guards[PIGEON_SESSION_GUARD_DEVICE_UNKNOWN] = backend_device_unknown;
    machine->userdata = &auth_ctx;

    // Drive recv auth_request → AuthCheck. The C generator routes
    // `recv`-trigger transitions through handle_message (matched on
    // msg_type); only `internal`-trigger transitions go through step.
    if (pigeon_backend_handle_message(machine, PIGEON_SESSION_MSG_AUTH_REQUEST) <= 0) {
        return -1;
    }
    if (machine->state != PIGEON_BACKEND_AUTH_CHECK) {
        return -1;
    }

    // Drive verify → SessionActive (known) or → Idle (unknown).
    if (pigeon_backend_step(machine, PIGEON_SESSION_EVENT_VERIFY) <= 0) {
        return -1;
    }

    if (!auth_ctx.known) {
        // Tell the client and return tri-value 1 (decoded but rejected).
        uint8_t reply[PIGEON_AUTH_MAX_PAYLOAD];
        int n = pigeon_encode_auth_ok(false, "unknown client",
                                      reply, sizeof(reply));
        if (n > 0) {
            (void)transport->send_on_stream(transport->userdata, stream,
                                            reply, (size_t)n);
        }
        return 1;
    }

    uint8_t reply[PIGEON_AUTH_MAX_PAYLOAD];
    int n = pigeon_encode_auth_ok(true, NULL, reply, sizeof(reply));
    if (n < 0) return -1;
    if (transport->send_on_stream(transport->userdata, stream,
                                  reply, (size_t)n) != 0) {
        return -1;
    }
    if (machine->state != PIGEON_BACKEND_SESSION_ACTIVE) {
        return -1;
    }
    if (out_nonce) memcpy(out_nonce, nonce_buf, PIGEON_AUTH_NONCE_LEN);
    return 0;
}

int pigeon_run_client_activation(const void *transport_v,
                                 void *stream_v,
                                 const char *device_id,
                                 const char *route,
                                 void *out_machine_v,
                                 char *out_reason, size_t out_reason_cap,
                                 uint8_t *out_nonce)
{
    const pigeon_transport *transport = (const pigeon_transport *)transport_v;
    pigeon_stream_handle   *stream    = (pigeon_stream_handle *)stream_v;
    pigeon_client_machine  *machine   = (pigeon_client_machine *)out_machine_v;

    pigeon_client_machine_init(machine);
    machine->state = PIGEON_CLIENT_RECONNECT;

    // Drive relay_connected → SendAuth (matches the spec's transition
    // out of Reconnect).
    if (pigeon_client_step(machine, PIGEON_SESSION_EVENT_RELAY_CONNECTED) <= 0) {
        return -1;
    }
    if (machine->state != PIGEON_CLIENT_SEND_AUTH) return -1;

    // Mint a fresh per-session nonce and send auth_request{device_id, nonce}.
    uint8_t nonce_buf[PIGEON_AUTH_NONCE_LEN];
    pigeon_random_bytes(nonce_buf, PIGEON_AUTH_NONCE_LEN);
    uint8_t out[PIGEON_AUTH_MAX_PAYLOAD];
    int n = pigeon_encode_auth_request(device_id, nonce_buf, route, out, sizeof(out));
    if (n < 0) return -1;
    if (transport->send_on_stream(transport->userdata, stream,
                                  out, (size_t)n) != 0) {
        return -1;
    }

    // Read auth_ok.
    uint8_t in[PIGEON_AUTH_MAX_PAYLOAD];
    size_t  in_len = 0;
    if (transport->recv_on_stream(transport->userdata, stream,
                                  in, sizeof(in), &in_len) != 0) {
        return -1;
    }
    bool ok = false;
    if (pigeon_decode_auth_ok(in, in_len, &ok,
                              out_reason, out_reason_cap) != 0) {
        return -1;
    }
    if (!ok) return -1;

    // recv auth_ok → SessionActive (recv-triggered, so handle_message).
    if (pigeon_client_handle_message(machine, PIGEON_SESSION_MSG_AUTH_OK) <= 0) {
        return -1;
    }
    if (machine->state != PIGEON_CLIENT_SESSION_ACTIVE) return -1;
    if (out_nonce) memcpy(out_nonce, nonce_buf, PIGEON_AUTH_NONCE_LEN);
    return 0;
}

// --- Crypto ---



// Pigeon crypto uses:
// - X25519 ECDH for key exchange
// - HKDF-SHA256 for key derivation
// - AES-256-GCM for symmetric encryption
// - Confirmation codes: HKDF of sorted pubkeys, mod 10^6
//
// Link against libsodium (-lsodium) or OpenSSL (-lcrypto) to provide
// the underlying primitives. Define PIGEON_CRYPTO_LIBSODIUM or
// PIGEON_CRYPTO_OPENSSL to select the backend.

#if defined(PIGEON_CRYPTO_LIBSODIUM)
#include <sodium.h>

int pigeon_generate_keypair(pigeon_keypair *kp)
{
    // libsodium's crypto_box uses X25519 internally.
    // scalarmult base gives us the public key from a random secret.
    randombytes_buf(kp->private_key, 32);
    return crypto_scalarmult_base(kp->public_key, kp->private_key) == 0 ? 0 : -1;
}

int pigeon_keypair_from_private(pigeon_keypair *kp, const uint8_t *private_key)
{
    if (!kp || !private_key) return -1;
    memcpy(kp->private_key, private_key, 32);
    return crypto_scalarmult_base(kp->public_key, kp->private_key) == 0 ? 0 : -1;
}

void pigeon_secure_zero(void *buf, size_t n)
{
    if (buf) sodium_memzero(buf, n);
}

void pigeon_random_bytes(uint8_t *buf, size_t n)
{
    randombytes_buf(buf, n);
}

// Internal: HKDF-SHA256 extract + expand. libsodium doesn't have HKDF
// natively, so we build it from HMAC-SHA256.
static int hkdf_sha256(const uint8_t *ikm, size_t ikm_len,
                       const uint8_t *info, size_t info_len,
                       uint8_t *out, size_t out_len)
{
    // Extract: PRK = HMAC-SHA256(salt="", IKM)
    uint8_t prk[32];
    uint8_t salt[32] = {0}; // empty salt
    crypto_auth_hmacsha256_state st;

    crypto_auth_hmacsha256_init(&st, salt, 32);
    crypto_auth_hmacsha256_update(&st, ikm, ikm_len);
    crypto_auth_hmacsha256_final(&st, prk);

    // Expand: OKM = HMAC-SHA256(PRK, info || 0x01)
    // For 32 bytes output, one iteration is enough.
    if (out_len > 32) return -1;

    uint8_t expand_input[256 + 1]; // info + counter byte
    if (info_len > 255) return -1;
    memcpy(expand_input, info, info_len);
    expand_input[info_len] = 0x01;

    crypto_auth_hmacsha256_init(&st, prk, 32);
    crypto_auth_hmacsha256_update(&st, expand_input, info_len + 1);
    crypto_auth_hmacsha256_final(&st, out);

    sodium_memzero(prk, sizeof(prk));
    return 0;
}

int pigeon_derive_session_key(const uint8_t *private_key,
                              const uint8_t *peer_public_key,
                              const uint8_t *info, size_t info_len,
                              uint8_t *out_key)
{
    // ECDH: shared_secret = X25519(private_key, peer_public_key)
    uint8_t shared[32];
    if (crypto_scalarmult(shared, private_key, peer_public_key) != 0) {
        return -1;
    }

    // KDF: session_key = HKDF-SHA256(shared_secret, info)
    int ret = hkdf_sha256(shared, 32, info, info_len, out_key, 32);
    sodium_memzero(shared, sizeof(shared));
    return ret;
}

int pigeon_diversify_key(const uint8_t *base_key,
                         const uint8_t *info, size_t info_len,
                         uint8_t *out_key)
{
    if (!base_key || !out_key) return -1;
    if (info_len > 0 && !info) return -1;
    return hkdf_sha256(base_key, 32, info, info_len, out_key, 32);
}

int pigeon_derive_confirmation_code(const uint8_t *pub_a,
                                    const uint8_t *pub_b,
                                    char *out_code)
{
    // Sort keys lexicographically, concatenate.
    uint8_t ikm[64];
    int cmp = memcmp(pub_a, pub_b, 32);
    if (cmp <= 0) {
        memcpy(ikm, pub_a, 32);
        memcpy(ikm + 32, pub_b, 32);
    } else {
        memcpy(ikm, pub_b, 32);
        memcpy(ikm + 32, pub_a, 32);
    }

    // HKDF with info="pairing-confirmation"
    uint8_t derived[32];
    const uint8_t info[] = "pairing-confirmation";
    int ret = hkdf_sha256(ikm, 64, info, sizeof(info) - 1, derived, 32);
    if (ret != 0) return -1;

    // First 4 bytes as big-endian uint32, mod 1000000, zero-padded.
    uint32_t val = ((uint32_t)derived[0] << 24) |
                   ((uint32_t)derived[1] << 16) |
                   ((uint32_t)derived[2] << 8)  |
                   ((uint32_t)derived[3]);
    val %= 1000000;

    // Write 6-digit code + null terminator.
    for (int i = 5; i >= 0; i--) {
        out_code[i] = '0' + (char)(val % 10);
        val /= 10;
    }
    out_code[6] = '\0';
    return 0;
}

// Domain-separated tag for SAS commitments (🎯T52). Keep in lockstep with
// crypto.SASCommit / Swift sasCommit / any other language port.
static const uint8_t k_sas_commit_tag[] = "pigeon-sas-commit";

int pigeon_sas_commit(const uint8_t *eph_pub,
                      const uint8_t *blind,
                      uint8_t *out_commit)
{
    if (!eph_pub || !blind || !out_commit) return -1;
    crypto_hash_sha256_state st;
    crypto_hash_sha256_init(&st);
    crypto_hash_sha256_update(&st, k_sas_commit_tag, sizeof(k_sas_commit_tag) - 1);
    crypto_hash_sha256_update(&st, eph_pub, 32);
    crypto_hash_sha256_update(&st, blind, 32);
    crypto_hash_sha256_final(&st, out_commit);
    return 0;
}

int pigeon_sas_commit_verify(const uint8_t *eph_pub,
                             const uint8_t *blind,
                             const uint8_t *commit)
{
    if (!eph_pub || !blind || !commit) return -1;
    uint8_t expected[32];
    if (pigeon_sas_commit(eph_pub, blind, expected) != 0) return -1;
    int ok = sodium_memcmp(expected, commit, 32) == 0;
    sodium_memzero(expected, sizeof(expected));
    return ok ? 0 : -1;
}

// Relay ownership proof (🎯T73.10). Keep in lockstep with relayauth.go.
static const uint8_t k_relay_auth_info[] = "pigeon/v2/relay-auth";

// Leading SHA-256 bytes that form an instance ID.
#define INSTANCE_ID_HASH_BYTES 16

// Maximum bytes of a uvarint encoding a size_t.
#define UVARINT_MAX_LEN 10

int pigeon_instance_id_from_public_key(const uint8_t *public_key,
                                       char *out, size_t out_cap)
{
    if (!public_key || !out || out_cap <= PIGEON_INSTANCE_ID_LEN) return -1;
    uint8_t sum[crypto_hash_sha256_BYTES];
    crypto_hash_sha256(sum, public_key, 32);
    sodium_bin2base64(out, out_cap, sum, INSTANCE_ID_HASH_BYTES,
                      sodium_base64_VARIANT_URLSAFE_NO_PADDING);
    return 0;
}

int pigeon_relay_auth_proof(const pigeon_keypair *identity,
                            uint8_t role,
                            const char *instance_id, size_t instance_id_len,
                            const uint8_t *challenge,
                            uint8_t *out_proof)
{
    if (!identity || !instance_id || !challenge || !out_proof) return -1;
    if (role != PIGEON_RELAY_AUTH_ROLE_REGISTER &&
        role != PIGEON_RELAY_AUTH_ROLE_LISTEN) return -1;

    // key = HKDF(X25519(s, R), info). crypto_scalarmult fails on an
    // all-zero result (low-order R).
    uint8_t shared[32];
    if (crypto_scalarmult(shared, identity->private_key, challenge) != 0) {
        return -1;
    }
    uint8_t key[32];
    int rv = hkdf_sha256(shared, sizeof(shared),
                         k_relay_auth_info, sizeof(k_relay_auth_info) - 1,
                         key, sizeof(key));
    sodium_memzero(shared, sizeof(shared));
    if (rv != 0) return -1;

    uint8_t varint[UVARINT_MAX_LEN];
    size_t varint_len = 0;
    size_t n = instance_id_len;
    while (n >= 0x80) {
        varint[varint_len++] = (uint8_t)(n | 0x80);
        n >>= 7;
    }
    varint[varint_len++] = (uint8_t)n;

    // tag = HMAC(key, role || uvarint(len(id)) || id || R || S)
    crypto_auth_hmacsha256_state st;
    crypto_auth_hmacsha256_init(&st, key, sizeof(key));
    crypto_auth_hmacsha256_update(&st, &role, 1);
    crypto_auth_hmacsha256_update(&st, varint, varint_len);
    crypto_auth_hmacsha256_update(&st, (const uint8_t *)instance_id, instance_id_len);
    crypto_auth_hmacsha256_update(&st, challenge, PIGEON_RELAY_AUTH_CHALLENGE_LEN);
    crypto_auth_hmacsha256_update(&st, identity->public_key, 32);
    memcpy(out_proof, identity->public_key, 32);
    crypto_auth_hmacsha256_final(&st, out_proof + 32);
    sodium_memzero(key, sizeof(key));
    sodium_memzero(&st, sizeof(st));
    return 0;
}

void pigeon_channel_init(pigeon_channel *ch,
                         const uint8_t *send_key,
                         const uint8_t *recv_key,
                         pigeon_channel_mode mode)
{
    memcpy(ch->send_key, send_key, 32);
    memcpy(ch->recv_key, recv_key, 32);
    ch->send_seq = 0;
    ch->recv_seq = 0;
    ch->mode = mode;
    ch->established = true;
}

int pigeon_channel_init_symmetric(pigeon_channel *ch,
                                  const uint8_t *master_key,
                                  bool is_server)
{
    uint8_t c2s[32], s2c[32];
    const uint8_t info_c2s[] = "client-to-server";
    const uint8_t info_s2c[] = "server-to-client";

    if (hkdf_sha256(master_key, 32, info_c2s, sizeof(info_c2s) - 1, c2s, 32) != 0)
        return -1;
    if (hkdf_sha256(master_key, 32, info_s2c, sizeof(info_s2c) - 1, s2c, 32) != 0)
        return -1;

    if (is_server) {
        pigeon_channel_init(ch, s2c, c2s, PIGEON_MODE_STRICT);
    } else {
        pigeon_channel_init(ch, c2s, s2c, PIGEON_MODE_STRICT);
    }

    sodium_memzero(c2s, sizeof(c2s));
    sodium_memzero(s2c, sizeof(s2c));
    return 0;
}

int pigeon_channel_encrypt(pigeon_channel *ch,
                           const uint8_t *plaintext, size_t plaintext_len,
                           uint8_t *out, size_t out_len)
{
    // Output: [8-byte LE seq][ciphertext + 16-byte tag]
    size_t needed = 8 + plaintext_len + crypto_aead_aes256gcm_ABYTES;
    if (out_len < needed) return -1;

    // Sequence number as little-endian 8 bytes.
    uint64_t seq = ch->send_seq++;
    for (int i = 0; i < 8; i++) {
        out[i] = (uint8_t)(seq >> (i * 8));
    }

    // Nonce: LE64(seq) zero-padded to 12 bytes.
    uint8_t nonce[12] = {0};
    memcpy(nonce, out, 8);

    // AAD is the 8-byte seq prefix.
    unsigned long long ciphertext_len = 0;
    if (crypto_aead_aes256gcm_encrypt(out + 8, &ciphertext_len,
                                       plaintext, plaintext_len,
                                       out, 8, // AAD = seq bytes
                                       NULL, nonce, ch->send_key) != 0) {
        return -1;
    }

    return (int)(8 + ciphertext_len);
}

int pigeon_channel_decrypt(pigeon_channel *ch,
                           const uint8_t *data, size_t data_len,
                           uint8_t *out, size_t out_len)
{
    if (data_len < 8 + crypto_aead_aes256gcm_ABYTES) return -1;

    // Read sequence number (LE64).
    uint64_t seq = 0;
    for (int i = 0; i < 8; i++) {
        seq |= (uint64_t)data[i] << (i * 8);
    }

    // Sequence validation.
    if (ch->mode == PIGEON_MODE_STRICT) {
        if (seq != ch->recv_seq) return -1;
    } else {
        if (seq < ch->recv_seq) return -1;  // reject replays and old
    }

    // Nonce: LE64(seq) zero-padded to 12 bytes.
    uint8_t nonce[12] = {0};
    memcpy(nonce, data, 8);

    size_t ciphertext_len = data_len - 8;
    if (out_len < ciphertext_len - crypto_aead_aes256gcm_ABYTES) return -1;

    unsigned long long plaintext_len = 0;
    if (crypto_aead_aes256gcm_decrypt(out, &plaintext_len,
                                       NULL,
                                       data + 8, ciphertext_len,
                                       data, 8, // AAD = seq bytes
                                       nonce, ch->recv_key) != 0) {
        return -1;
    }

    if (ch->mode == PIGEON_MODE_STRICT) {
        ch->recv_seq = seq + 1;
    } else {
        if (seq >= ch->recv_seq) {
            ch->recv_seq = seq + 1;
        }
    }

    return (int)plaintext_len;
}

#else
#error "Define PIGEON_CRYPTO_LIBSODIUM or PIGEON_CRYPTO_OPENSSL to select a crypto backend"
#endif

// --- Noise handshake internals (from noise_internal.h) ---


// Internal interface of the Noise handshake (noise.c). Not installed and
// not part of dist/pigeon.h: the amalgamation inlines it into
// dist/pigeon.c. Its callers are the record layer (🎯T73.3) and
// c/test/test_noise.c.
//
// It names the handshake types by struct tag only, so it can be
// included after either c/include/pigeon/noise.h or dist/pigeon.h.

#ifndef PIGEON_NOISE_INTERNAL_H
#define PIGEON_NOISE_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct pigeon_noise_handshake;
struct pigeon_noise_result;

#define PIGEON_NOISE_CIPHER_KEY_LEN 32

// A Noise CipherState (Noise section 5.1) with a key always set: this
// pattern has no plaintext case.
typedef struct {
    uint8_t k[PIGEON_NOISE_CIPHER_KEY_LEN];
    uint64_t n;
} pigeon_noise_cipherstate;

void pigeon_noise_cs_init(pigeon_noise_cipherstate *cs,
                          const uint8_t key[PIGEON_NOISE_CIPHER_KEY_LEN]);

// EncryptWithAd: out = ciphertext || tag, out_len = p_len + 16.
// Fails with PIGEON_NOISE_ERR_NONCE_EXHAUSTED once n reaches 2^64-1.
int pigeon_noise_cs_encrypt(pigeon_noise_cipherstate *cs,
                            const uint8_t *ad, size_t ad_len,
                            const uint8_t *p, size_t p_len,
                            uint8_t *out, size_t out_cap, size_t *out_len);

// DecryptWithAd: n advances only when the tag verifies. On failure out
// is zeroed.
int pigeon_noise_cs_decrypt(pigeon_noise_cipherstate *cs,
                            const uint8_t *ad, size_t ad_len,
                            const uint8_t *c, size_t c_len,
                            uint8_t *out, size_t out_cap, size_t *out_len);

void pigeon_noise_cs_wipe(pigeon_noise_cipherstate *cs);

// Moves the two Split() keys out of a result, oriented for this side
// (protocol-v2 section 6.8: the initiator sends with k1, the responder
// with k2). The copies in the result are wiped; a second call fails
// with PIGEON_NOISE_ERR_STATE.
int pigeon_noise_result_take_split_keys(struct pigeon_noise_result *r,
                                        uint8_t send_key[PIGEON_NOISE_CIPHER_KEY_LEN],
                                        uint8_t recv_key[PIGEON_NOISE_CIPHER_KEY_LEN]);

#if defined(PIGEON_NOISE_TEST_HOOKS)
// TEST ONLY. Fixes the ephemeral private key the handshake will use, so
// a test can reproduce published vectors. Must be called before this
// side writes its message.
int pigeon_noise_test_set_ephemeral(struct pigeon_noise_handshake *hs,
                                    const uint8_t private_key[PIGEON_NOISE_CIPHER_KEY_LEN]);

// TEST ONLY. True when every secret field of the handshake is zero.
bool pigeon_noise_test_secrets_wiped(const struct pigeon_noise_handshake *hs);
#endif

#endif // PIGEON_NOISE_INTERNAL_H

// --- Noise handshake ---


// Noise_IKpsk2_25519_ChaChaPoly_SHA256 on libsodium: the CipherState,
// SymmetricState and HandshakeState of the Noise Protocol Framework
// (revision 34, sections 5.1-5.3) for exactly this one pattern, as
// instantiated in docs/protocol-v2.md section 6.
//
//   IKpsk2:
//     <- s
//     ...
//     -> e, es, s, ss
//     <- e, ee, se, psk
//
// Every secret (static and ephemeral private keys, DH outputs, ck, the
// cipher key, HKDF intermediates, the psk copy inside libsodium state)
// is wiped with sodium_memzero when it is no longer needed and on every
// error path.


#include <sodium.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

static const char k_noise_protocol_name[] = "Noise_IKpsk2_25519_ChaChaPoly_SHA256";
#define NOISE_PROTOCOL_NAME_LEN (sizeof(k_noise_protocol_name) - 1)

#define NOISE_HASHLEN crypto_hash_sha256_BYTES
#define NOISE_DHLEN crypto_scalarmult_BYTES
#define NOISE_NONCE_LEN crypto_aead_chacha20poly1305_ietf_NPUBBYTES

// The 96-bit ChaChaPoly nonce is 0^4 || LE64(n) (Noise section 12.3).
#define NOISE_NONCE_COUNTER_OFFSET 4

// Noise reserves n = 2^64-1 (section 5.1): reaching it is exhaustion.
#define NOISE_NONCE_MAX UINT64_MAX

// HKDF output block counters (Noise section 4.3).
#define NOISE_HKDF_BLOCK1 0x01
#define NOISE_HKDF_BLOCK2 0x02
#define NOISE_HKDF_BLOCK3 0x03

// An encrypted static key: the key plus its tag.
#define NOISE_ENCRYPTED_KEY_LEN (PIGEON_NOISE_KEY_LEN + PIGEON_NOISE_TAG_LEN)

// Message 1 layout (protocol-v2 section 6.5).
#define NOISE_MSG1_STATIC_OFFSET PIGEON_NOISE_KEY_LEN
#define NOISE_MSG1_PAYLOAD_OFFSET (NOISE_MSG1_STATIC_OFFSET + NOISE_ENCRYPTED_KEY_LEN)

// Message 2 layout (protocol-v2 section 6.6).
#define NOISE_MSG2_PAYLOAD_OFFSET PIGEON_NOISE_KEY_LEN

_Static_assert(NOISE_HASHLEN == PIGEON_NOISE_HASH_LEN, "SHA-256 output is HASHLEN");
_Static_assert(NOISE_DHLEN == PIGEON_NOISE_KEY_LEN, "X25519 output is DHLEN");
_Static_assert(crypto_scalarmult_SCALARBYTES == PIGEON_NOISE_KEY_LEN, "X25519 private key size");
_Static_assert(crypto_aead_chacha20poly1305_ietf_KEYBYTES == PIGEON_NOISE_CIPHER_KEY_LEN,
               "ChaChaPoly key size");
_Static_assert(PIGEON_NOISE_CIPHER_KEY_LEN == NOISE_HASHLEN, "HKDF outputs are cipher keys");
_Static_assert(crypto_aead_chacha20poly1305_ietf_ABYTES == PIGEON_NOISE_TAG_LEN, "Poly1305 tag size");
_Static_assert(PIGEON_NOISE_PSK_LEN == NOISE_HASHLEN, "psk is 32 bytes");
_Static_assert(NOISE_NONCE_COUNTER_OFFSET + sizeof(uint64_t) == NOISE_NONCE_LEN, "nonce layout");
// Longer than HASHLEN, so InitializeSymmetric hashes it (section 5.2).
_Static_assert(sizeof(k_noise_protocol_name) - 1 > NOISE_HASHLEN, "protocol name is hashed");

// A non-NULL stand-in for zero-length buffers handed to libsodium.
static const uint8_t k_noise_empty[1] = {0};

static const uint8_t *noise_nonnull(const uint8_t *p, size_t len)
{
    return len > 0 ? p : k_noise_empty;
}

// --- CipherState (Noise section 5.1) ---

static void noise_nonce(uint8_t nonce[NOISE_NONCE_LEN], uint64_t n)
{
    memset(nonce, 0, NOISE_NONCE_LEN);
    for (size_t i = 0; i < sizeof(n); i++) {
        nonce[NOISE_NONCE_COUNTER_OFFSET + i] = (uint8_t)(n >> (8 * i));
    }
}

void pigeon_noise_cs_init(pigeon_noise_cipherstate *cs,
                          const uint8_t key[PIGEON_NOISE_CIPHER_KEY_LEN])
{
    memcpy(cs->k, key, PIGEON_NOISE_CIPHER_KEY_LEN);
    cs->n = 0;
}

void pigeon_noise_cs_wipe(pigeon_noise_cipherstate *cs)
{
    if (cs) sodium_memzero(cs, sizeof(*cs));
}

int pigeon_noise_cs_encrypt(pigeon_noise_cipherstate *cs,
                            const uint8_t *ad, size_t ad_len,
                            const uint8_t *p, size_t p_len,
                            uint8_t *out, size_t out_cap, size_t *out_len)
{
    if (!cs || !out || !out_len) return PIGEON_NOISE_ERR_ARGUMENT;
    if ((ad_len > 0 && !ad) || (p_len > 0 && !p)) return PIGEON_NOISE_ERR_ARGUMENT;
    if (cs->n == NOISE_NONCE_MAX) return PIGEON_NOISE_ERR_NONCE_EXHAUSTED;
    if (p_len > crypto_aead_chacha20poly1305_ietf_MESSAGEBYTES_MAX) return PIGEON_NOISE_ERR_LENGTH;
    if (out_cap < PIGEON_NOISE_TAG_LEN || out_cap - PIGEON_NOISE_TAG_LEN < p_len) {
        return PIGEON_NOISE_ERR_LENGTH;
    }

    uint8_t nonce[NOISE_NONCE_LEN];
    noise_nonce(nonce, cs->n);
    unsigned long long c_len = 0;
    crypto_aead_chacha20poly1305_ietf_encrypt(out, &c_len,
                                              noise_nonnull(p, p_len), p_len,
                                              noise_nonnull(ad, ad_len), ad_len,
                                              NULL, nonce, cs->k);
    cs->n++;
    *out_len = (size_t)c_len;
    return PIGEON_NOISE_OK;
}

int pigeon_noise_cs_decrypt(pigeon_noise_cipherstate *cs,
                            const uint8_t *ad, size_t ad_len,
                            const uint8_t *c, size_t c_len,
                            uint8_t *out, size_t out_cap, size_t *out_len)
{
    if (!cs || !c || !out_len) return PIGEON_NOISE_ERR_ARGUMENT;
    if (ad_len > 0 && !ad) return PIGEON_NOISE_ERR_ARGUMENT;
    if (cs->n == NOISE_NONCE_MAX) return PIGEON_NOISE_ERR_NONCE_EXHAUSTED;
    if (c_len < PIGEON_NOISE_TAG_LEN) return PIGEON_NOISE_ERR_LENGTH;
    size_t p_len = c_len - PIGEON_NOISE_TAG_LEN;
    if (p_len > crypto_aead_chacha20poly1305_ietf_MESSAGEBYTES_MAX) return PIGEON_NOISE_ERR_LENGTH;
    if (out_cap < p_len) return PIGEON_NOISE_ERR_LENGTH;
    if (p_len > 0 && !out) return PIGEON_NOISE_ERR_ARGUMENT;

    // libsodium writes nothing for an empty plaintext but still wants a
    // destination pointer.
    uint8_t scratch[1];
    uint8_t *dest = p_len > 0 ? out : scratch;

    uint8_t nonce[NOISE_NONCE_LEN];
    noise_nonce(nonce, cs->n);
    unsigned long long m_len = 0;
    if (crypto_aead_chacha20poly1305_ietf_decrypt(dest, &m_len, NULL, c, c_len,
                                                  noise_nonnull(ad, ad_len), ad_len,
                                                  nonce, cs->k) != 0) {
        if (p_len > 0) sodium_memzero(out, p_len);
        return PIGEON_NOISE_ERR_DECRYPT;
    }
    cs->n++;
    *out_len = (size_t)m_len;
    return PIGEON_NOISE_OK;
}

// --- SymmetricState (Noise section 5.2) ---

typedef struct {
    uint8_t ck[NOISE_HASHLEN];
    uint8_t h[NOISE_HASHLEN];
    pigeon_noise_cipherstate cs;
    bool has_key; // k is non-empty; false only before the first MixKey
} noise_symmetric;

// out = HASH(a || b). out may alias a.
static void noise_hash2(uint8_t out[NOISE_HASHLEN],
                        const uint8_t *a, size_t a_len,
                        const uint8_t *b, size_t b_len)
{
    crypto_hash_sha256_state st;
    crypto_hash_sha256_init(&st);
    if (a_len > 0) crypto_hash_sha256_update(&st, a, a_len);
    if (b_len > 0) crypto_hash_sha256_update(&st, b, b_len);
    crypto_hash_sha256_final(&st, out);
    sodium_memzero(&st, sizeof(st));
}

// out = HMAC-SHA256(key, a || b). out may alias key.
static void noise_hmac(uint8_t out[NOISE_HASHLEN], const uint8_t key[NOISE_HASHLEN],
                       const uint8_t *a, size_t a_len,
                       const uint8_t *b, size_t b_len)
{
    crypto_auth_hmacsha256_state st;
    crypto_auth_hmacsha256_init(&st, key, NOISE_HASHLEN);
    if (a_len > 0) crypto_auth_hmacsha256_update(&st, a, a_len);
    if (b_len > 0) crypto_auth_hmacsha256_update(&st, b, b_len);
    crypto_auth_hmacsha256_final(&st, out);
    sodium_memzero(&st, sizeof(st));
}

// HKDF(chaining_key, input_key_material, num_outputs) of Noise section
// 4.3. out3 is NULL for two outputs. out1 may alias ck.
static void noise_hkdf(const uint8_t ck[NOISE_HASHLEN],
                       const uint8_t *ikm, size_t ikm_len,
                       uint8_t out1[NOISE_HASHLEN], uint8_t out2[NOISE_HASHLEN],
                       uint8_t *out3)
{
    static const uint8_t block1 = NOISE_HKDF_BLOCK1;
    static const uint8_t block2 = NOISE_HKDF_BLOCK2;
    static const uint8_t block3 = NOISE_HKDF_BLOCK3;

    uint8_t temp_key[NOISE_HASHLEN];
    uint8_t o1[NOISE_HASHLEN];
    uint8_t o2[NOISE_HASHLEN];
    noise_hmac(temp_key, ck, ikm, ikm_len, NULL, 0);
    noise_hmac(o1, temp_key, &block1, 1, NULL, 0);
    noise_hmac(o2, temp_key, o1, NOISE_HASHLEN, &block2, 1);
    if (out3) noise_hmac(out3, temp_key, o2, NOISE_HASHLEN, &block3, 1);
    memcpy(out1, o1, NOISE_HASHLEN);
    memcpy(out2, o2, NOISE_HASHLEN);
    sodium_memzero(temp_key, sizeof(temp_key));
    sodium_memzero(o1, sizeof(o1));
    sodium_memzero(o2, sizeof(o2));
}

static void noise_mix_hash(noise_symmetric *ss, const uint8_t *data, size_t len)
{
    noise_hash2(ss->h, ss->h, NOISE_HASHLEN, data, len);
}

static void noise_mix_key(noise_symmetric *ss, const uint8_t ikm[NOISE_DHLEN])
{
    uint8_t k[NOISE_HASHLEN];
    noise_hkdf(ss->ck, ikm, NOISE_DHLEN, ss->ck, k, NULL);
    pigeon_noise_cs_init(&ss->cs, k);
    ss->has_key = true;
    sodium_memzero(k, sizeof(k));
}

static void noise_mix_key_and_hash(noise_symmetric *ss, const uint8_t ikm[PIGEON_NOISE_PSK_LEN])
{
    uint8_t th[NOISE_HASHLEN];
    uint8_t k[NOISE_HASHLEN];
    noise_hkdf(ss->ck, ikm, PIGEON_NOISE_PSK_LEN, ss->ck, th, k);
    noise_mix_hash(ss, th, sizeof(th));
    pigeon_noise_cs_init(&ss->cs, k);
    ss->has_key = true;
    sodium_memzero(th, sizeof(th));
    sodium_memzero(k, sizeof(k));
}

static int noise_encrypt_and_hash(noise_symmetric *ss,
                                  const uint8_t *p, size_t p_len,
                                  uint8_t *out, size_t out_cap, size_t *out_len)
{
    // This pattern always has k set before the first encryption; a
    // plaintext "encryption" would be a state-machine bug.
    if (!ss->has_key) return PIGEON_NOISE_ERR_STATE;
    int rv = pigeon_noise_cs_encrypt(&ss->cs, ss->h, NOISE_HASHLEN, p, p_len,
                                     out, out_cap, out_len);
    if (rv != PIGEON_NOISE_OK) return rv;
    noise_mix_hash(ss, out, *out_len);
    return PIGEON_NOISE_OK;
}

static int noise_decrypt_and_hash(noise_symmetric *ss,
                                  const uint8_t *c, size_t c_len,
                                  uint8_t *out, size_t out_cap, size_t *out_len)
{
    if (!ss->has_key) return PIGEON_NOISE_ERR_STATE;
    // Hash the ciphertext first so that out may overlap c.
    uint8_t next_h[NOISE_HASHLEN];
    noise_hash2(next_h, ss->h, NOISE_HASHLEN, c, c_len);
    int rv = pigeon_noise_cs_decrypt(&ss->cs, ss->h, NOISE_HASHLEN, c, c_len,
                                     out, out_cap, out_len);
    if (rv == PIGEON_NOISE_OK) memcpy(ss->h, next_h, NOISE_HASHLEN);
    return rv;
}

// MixKey(DH(priv, pub)). All-zero DH output is rejected (protocol-v2
// section 2); crypto_scalarmult returns -1 for it.
static int noise_mix_dh(noise_symmetric *ss,
                        const uint8_t priv[PIGEON_NOISE_KEY_LEN],
                        const uint8_t pub[PIGEON_NOISE_KEY_LEN])
{
    uint8_t dh[NOISE_DHLEN];
    if (crypto_scalarmult(dh, priv, pub) != 0) {
        sodium_memzero(dh, sizeof(dh));
        return PIGEON_NOISE_ERR_DH;
    }
    noise_mix_key(ss, dh);
    sodium_memzero(dh, sizeof(dh));
    return PIGEON_NOISE_OK;
}

// --- HandshakeState (Noise section 5.3) ---

typedef enum {
    NOISE_HS_INITIATOR_WRITE_MESSAGE1,
    NOISE_HS_INITIATOR_READ_MESSAGE2,
    NOISE_HS_RESPONDER_READ_MESSAGE1,
    NOISE_HS_RESPONDER_WRITE_MESSAGE2,
    NOISE_HS_COMPLETE, // message 2 processed; waiting for finish
    NOISE_HS_ENDED,    // finished or failed; everything wiped
} noise_hs_state;

struct pigeon_noise_handshake {
    noise_hs_state state;
    bool initiator;
    bool has_remote_static;
    bool ephemeral_fixed; // test hook only
    noise_symmetric ss;
    uint8_t s_priv[PIGEON_NOISE_KEY_LEN];
    uint8_t s_pub[PIGEON_NOISE_KEY_LEN];
    uint8_t e_priv[PIGEON_NOISE_KEY_LEN];
    uint8_t e_pub[PIGEON_NOISE_KEY_LEN];
    uint8_t rs[PIGEON_NOISE_KEY_LEN];
    uint8_t re[PIGEON_NOISE_KEY_LEN];
};

struct pigeon_noise_result {
    uint8_t handshake_hash[PIGEON_NOISE_HASH_LEN];
    uint8_t remote_static[PIGEON_NOISE_KEY_LEN];
    uint8_t send_key[PIGEON_NOISE_CIPHER_KEY_LEN];
    uint8_t recv_key[PIGEON_NOISE_CIPHER_KEY_LEN];
    bool keys_taken;
};

// Wipes every field and leaves the handshake unusable.
static void noise_handshake_end(pigeon_noise_handshake *hs)
{
    sodium_memzero(hs, sizeof(*hs));
    hs->state = NOISE_HS_ENDED;
}

static int noise_handshake_new(pigeon_noise_handshake **out, bool initiator,
                               const uint8_t static_private[PIGEON_NOISE_KEY_LEN],
                               const uint8_t *responder_static_public,
                               const uint8_t *prologue, size_t prologue_len)
{
    if (!out) return PIGEON_NOISE_ERR_ARGUMENT;
    *out = NULL;
    if (!static_private || (prologue_len > 0 && !prologue)) return PIGEON_NOISE_ERR_ARGUMENT;
    if (initiator && !responder_static_public) return PIGEON_NOISE_ERR_ARGUMENT;

    // The library's first use: sodium_init is idempotent and thread-safe.
    if (sodium_init() < 0) return PIGEON_NOISE_ERR_INIT;

    pigeon_noise_handshake *hs = calloc(1, sizeof(*hs));
    if (!hs) return PIGEON_NOISE_ERR_NOMEM;
    hs->initiator = initiator;
    memcpy(hs->s_priv, static_private, PIGEON_NOISE_KEY_LEN);
    if (crypto_scalarmult_base(hs->s_pub, hs->s_priv) != 0) {
        pigeon_noise_handshake_free(hs);
        return PIGEON_NOISE_ERR_DH;
    }

    // InitializeSymmetric(protocol_name): h = HASH(name), ck = h.
    crypto_hash_sha256(hs->ss.h, (const uint8_t *)k_noise_protocol_name, NOISE_PROTOCOL_NAME_LEN);
    memcpy(hs->ss.ck, hs->ss.h, NOISE_HASHLEN);
    hs->ss.has_key = false;

    noise_mix_hash(&hs->ss, prologue, prologue_len);

    // Pre-message "<- s": both sides hash the responder's static key.
    if (initiator) {
        memcpy(hs->rs, responder_static_public, PIGEON_NOISE_KEY_LEN);
        hs->has_remote_static = true;
        noise_mix_hash(&hs->ss, hs->rs, PIGEON_NOISE_KEY_LEN);
        hs->state = NOISE_HS_INITIATOR_WRITE_MESSAGE1;
    } else {
        noise_mix_hash(&hs->ss, hs->s_pub, PIGEON_NOISE_KEY_LEN);
        hs->state = NOISE_HS_RESPONDER_READ_MESSAGE1;
    }
    *out = hs;
    return PIGEON_NOISE_OK;
}

int pigeon_noise_initiator_new(pigeon_noise_handshake **out,
                               const uint8_t static_private[PIGEON_NOISE_KEY_LEN],
                               const uint8_t responder_static_public[PIGEON_NOISE_KEY_LEN],
                               const uint8_t *prologue, size_t prologue_len)
{
    return noise_handshake_new(out, true, static_private, responder_static_public,
                               prologue, prologue_len);
}

int pigeon_noise_responder_new(pigeon_noise_handshake **out,
                               const uint8_t static_private[PIGEON_NOISE_KEY_LEN],
                               const uint8_t *prologue, size_t prologue_len)
{
    return noise_handshake_new(out, false, static_private, NULL, prologue, prologue_len);
}

void pigeon_noise_handshake_free(pigeon_noise_handshake *hs)
{
    if (!hs) return;
    sodium_memzero(hs, sizeof(*hs));
    free(hs);
}

// The "e" token on the writing side: a fresh ephemeral key pair.
static int noise_generate_ephemeral(pigeon_noise_handshake *hs)
{
    if (!hs->ephemeral_fixed) randombytes_buf(hs->e_priv, PIGEON_NOISE_KEY_LEN);
    if (crypto_scalarmult_base(hs->e_pub, hs->e_priv) != 0) return PIGEON_NOISE_ERR_DH;
    return PIGEON_NOISE_OK;
}

int pigeon_noise_write_message1(pigeon_noise_handshake *hs,
                                const uint8_t *payload, size_t payload_len,
                                uint8_t *out, size_t out_cap, size_t *out_len)
{
    if (!hs) return PIGEON_NOISE_ERR_ARGUMENT;
    int rv;
    size_t msg_len = 0;
    size_t written = 0; // bytes of out to wipe on failure
    size_t n = 0;

    if (hs->state != NOISE_HS_INITIATOR_WRITE_MESSAGE1) { rv = PIGEON_NOISE_ERR_STATE; goto fail; }
    if (!out || !out_len || (payload_len > 0 && !payload)) { rv = PIGEON_NOISE_ERR_ARGUMENT; goto fail; }
    if (payload_len > PIGEON_NOISE_MAX_MESSAGE_LEN - PIGEON_NOISE_MESSAGE1_OVERHEAD) {
        rv = PIGEON_NOISE_ERR_LENGTH;
        goto fail;
    }
    msg_len = PIGEON_NOISE_MESSAGE1_OVERHEAD + payload_len;
    if (out_cap < msg_len) { rv = PIGEON_NOISE_ERR_LENGTH; goto fail; }
    written = msg_len;

    // e (the psk modifier adds MixKey(e.pub))
    rv = noise_generate_ephemeral(hs);
    if (rv != PIGEON_NOISE_OK) goto fail;
    memcpy(out, hs->e_pub, PIGEON_NOISE_KEY_LEN);
    noise_mix_hash(&hs->ss, hs->e_pub, PIGEON_NOISE_KEY_LEN);
    noise_mix_key(&hs->ss, hs->e_pub);

    // es
    rv = noise_mix_dh(&hs->ss, hs->e_priv, hs->rs);
    if (rv != PIGEON_NOISE_OK) goto fail;

    // s
    rv = noise_encrypt_and_hash(&hs->ss, hs->s_pub, PIGEON_NOISE_KEY_LEN,
                                out + NOISE_MSG1_STATIC_OFFSET,
                                out_cap - NOISE_MSG1_STATIC_OFFSET, &n);
    if (rv != PIGEON_NOISE_OK) goto fail;

    // ss
    rv = noise_mix_dh(&hs->ss, hs->s_priv, hs->rs);
    if (rv != PIGEON_NOISE_OK) goto fail;

    // payload
    rv = noise_encrypt_and_hash(&hs->ss, payload, payload_len,
                                out + NOISE_MSG1_PAYLOAD_OFFSET,
                                out_cap - NOISE_MSG1_PAYLOAD_OFFSET, &n);
    if (rv != PIGEON_NOISE_OK) goto fail;

    *out_len = msg_len;
    hs->state = NOISE_HS_INITIATOR_READ_MESSAGE2;
    return PIGEON_NOISE_OK;

fail:
    if (written > 0) sodium_memzero(out, written);
    noise_handshake_end(hs);
    return rv;
}

int pigeon_noise_read_message1(pigeon_noise_handshake *hs,
                               const uint8_t *msg, size_t msg_len,
                               uint8_t *payload_out, size_t payload_cap,
                               size_t *payload_len)
{
    if (!hs) return PIGEON_NOISE_ERR_ARGUMENT;
    int rv;
    size_t n = 0;

    if (hs->state != NOISE_HS_RESPONDER_READ_MESSAGE1) { rv = PIGEON_NOISE_ERR_STATE; goto fail; }
    if (!msg || !payload_len || (payload_cap > 0 && !payload_out)) {
        rv = PIGEON_NOISE_ERR_ARGUMENT;
        goto fail;
    }
    if (msg_len < PIGEON_NOISE_MESSAGE1_OVERHEAD || msg_len > PIGEON_NOISE_MAX_MESSAGE_LEN) {
        rv = PIGEON_NOISE_ERR_LENGTH;
        goto fail;
    }
    if (payload_cap < msg_len - PIGEON_NOISE_MESSAGE1_OVERHEAD) { rv = PIGEON_NOISE_ERR_LENGTH; goto fail; }

    // e
    memcpy(hs->re, msg, PIGEON_NOISE_KEY_LEN);
    noise_mix_hash(&hs->ss, hs->re, PIGEON_NOISE_KEY_LEN);
    noise_mix_key(&hs->ss, hs->re);

    // es
    rv = noise_mix_dh(&hs->ss, hs->s_priv, hs->re);
    if (rv != PIGEON_NOISE_OK) goto fail;

    // s
    rv = noise_decrypt_and_hash(&hs->ss, msg + NOISE_MSG1_STATIC_OFFSET, NOISE_ENCRYPTED_KEY_LEN,
                                hs->rs, sizeof(hs->rs), &n);
    if (rv != PIGEON_NOISE_OK) goto fail;
    hs->has_remote_static = true;

    // ss
    rv = noise_mix_dh(&hs->ss, hs->s_priv, hs->rs);
    if (rv != PIGEON_NOISE_OK) goto fail;

    // payload
    rv = noise_decrypt_and_hash(&hs->ss, msg + NOISE_MSG1_PAYLOAD_OFFSET,
                                msg_len - NOISE_MSG1_PAYLOAD_OFFSET,
                                payload_out, payload_cap, &n);
    if (rv != PIGEON_NOISE_OK) goto fail;

    *payload_len = n;
    hs->state = NOISE_HS_RESPONDER_WRITE_MESSAGE2;
    return PIGEON_NOISE_OK;

fail:
    noise_handshake_end(hs);
    return rv;
}

int pigeon_noise_remote_static(const pigeon_noise_handshake *hs,
                               uint8_t out[PIGEON_NOISE_KEY_LEN])
{
    if (!hs || !out) return PIGEON_NOISE_ERR_ARGUMENT;
    if (hs->state == NOISE_HS_ENDED || !hs->has_remote_static) return PIGEON_NOISE_ERR_STATE;
    memcpy(out, hs->rs, PIGEON_NOISE_KEY_LEN);
    return PIGEON_NOISE_OK;
}

int pigeon_noise_write_message2(pigeon_noise_handshake *hs,
                                const uint8_t psk[PIGEON_NOISE_PSK_LEN],
                                const uint8_t *payload, size_t payload_len,
                                uint8_t *out, size_t out_cap, size_t *out_len)
{
    if (!hs) return PIGEON_NOISE_ERR_ARGUMENT;
    int rv;
    size_t msg_len = 0;
    size_t written = 0; // bytes of out to wipe on failure
    size_t n = 0;

    if (hs->state != NOISE_HS_RESPONDER_WRITE_MESSAGE2) { rv = PIGEON_NOISE_ERR_STATE; goto fail; }
    if (!psk || !out || !out_len || (payload_len > 0 && !payload)) {
        rv = PIGEON_NOISE_ERR_ARGUMENT;
        goto fail;
    }
    if (payload_len > PIGEON_NOISE_MAX_MESSAGE_LEN - PIGEON_NOISE_MESSAGE2_OVERHEAD) {
        rv = PIGEON_NOISE_ERR_LENGTH;
        goto fail;
    }
    msg_len = PIGEON_NOISE_MESSAGE2_OVERHEAD + payload_len;
    if (out_cap < msg_len) { rv = PIGEON_NOISE_ERR_LENGTH; goto fail; }
    written = msg_len;

    // e (with the psk modifier's MixKey)
    rv = noise_generate_ephemeral(hs);
    if (rv != PIGEON_NOISE_OK) goto fail;
    memcpy(out, hs->e_pub, PIGEON_NOISE_KEY_LEN);
    noise_mix_hash(&hs->ss, hs->e_pub, PIGEON_NOISE_KEY_LEN);
    noise_mix_key(&hs->ss, hs->e_pub);

    // ee
    rv = noise_mix_dh(&hs->ss, hs->e_priv, hs->re);
    if (rv != PIGEON_NOISE_OK) goto fail;

    // se: the responder's ephemeral with the initiator's static
    rv = noise_mix_dh(&hs->ss, hs->e_priv, hs->rs);
    if (rv != PIGEON_NOISE_OK) goto fail;

    // psk
    noise_mix_key_and_hash(&hs->ss, psk);

    // payload
    rv = noise_encrypt_and_hash(&hs->ss, payload, payload_len,
                                out + NOISE_MSG2_PAYLOAD_OFFSET,
                                out_cap - NOISE_MSG2_PAYLOAD_OFFSET, &n);
    if (rv != PIGEON_NOISE_OK) goto fail;

    *out_len = msg_len;
    sodium_memzero(hs->e_priv, sizeof(hs->e_priv));
    sodium_memzero(hs->s_priv, sizeof(hs->s_priv));
    hs->state = NOISE_HS_COMPLETE;
    return PIGEON_NOISE_OK;

fail:
    if (written > 0) sodium_memzero(out, written);
    noise_handshake_end(hs);
    return rv;
}

int pigeon_noise_read_message2(pigeon_noise_handshake *hs,
                               const uint8_t psk[PIGEON_NOISE_PSK_LEN],
                               const uint8_t *msg, size_t msg_len,
                               uint8_t *payload_out, size_t payload_cap,
                               size_t *payload_len)
{
    if (!hs) return PIGEON_NOISE_ERR_ARGUMENT;
    int rv;
    size_t n = 0;

    if (hs->state != NOISE_HS_INITIATOR_READ_MESSAGE2) { rv = PIGEON_NOISE_ERR_STATE; goto fail; }
    if (!psk || !msg || !payload_len || (payload_cap > 0 && !payload_out)) {
        rv = PIGEON_NOISE_ERR_ARGUMENT;
        goto fail;
    }
    if (msg_len < PIGEON_NOISE_MESSAGE2_OVERHEAD || msg_len > PIGEON_NOISE_MAX_MESSAGE_LEN) {
        rv = PIGEON_NOISE_ERR_LENGTH;
        goto fail;
    }
    if (payload_cap < msg_len - PIGEON_NOISE_MESSAGE2_OVERHEAD) { rv = PIGEON_NOISE_ERR_LENGTH; goto fail; }

    // e
    memcpy(hs->re, msg, PIGEON_NOISE_KEY_LEN);
    noise_mix_hash(&hs->ss, hs->re, PIGEON_NOISE_KEY_LEN);
    noise_mix_key(&hs->ss, hs->re);

    // ee
    rv = noise_mix_dh(&hs->ss, hs->e_priv, hs->re);
    if (rv != PIGEON_NOISE_OK) goto fail;

    // se: the initiator's static with the responder's ephemeral
    rv = noise_mix_dh(&hs->ss, hs->s_priv, hs->re);
    if (rv != PIGEON_NOISE_OK) goto fail;

    // psk
    noise_mix_key_and_hash(&hs->ss, psk);

    // payload
    rv = noise_decrypt_and_hash(&hs->ss, msg + NOISE_MSG2_PAYLOAD_OFFSET,
                                msg_len - NOISE_MSG2_PAYLOAD_OFFSET,
                                payload_out, payload_cap, &n);
    if (rv != PIGEON_NOISE_OK) goto fail;

    *payload_len = n;
    sodium_memzero(hs->e_priv, sizeof(hs->e_priv));
    sodium_memzero(hs->s_priv, sizeof(hs->s_priv));
    hs->state = NOISE_HS_COMPLETE;
    return PIGEON_NOISE_OK;

fail:
    noise_handshake_end(hs);
    return rv;
}

int pigeon_noise_handshake_finish(pigeon_noise_handshake *hs, pigeon_noise_result **out)
{
    if (!hs || !out) return PIGEON_NOISE_ERR_ARGUMENT;
    *out = NULL;
    if (hs->state != NOISE_HS_COMPLETE) {
        noise_handshake_end(hs);
        return PIGEON_NOISE_ERR_STATE;
    }
    pigeon_noise_result *r = calloc(1, sizeof(*r));
    if (!r) {
        noise_handshake_end(hs);
        return PIGEON_NOISE_ERR_NOMEM;
    }

    // Split(): k1 is the initiator-to-responder key (section 6.8).
    uint8_t k1[PIGEON_NOISE_CIPHER_KEY_LEN];
    uint8_t k2[PIGEON_NOISE_CIPHER_KEY_LEN];
    noise_hkdf(hs->ss.ck, NULL, 0, k1, k2, NULL);
    memcpy(r->send_key, hs->initiator ? k1 : k2, PIGEON_NOISE_CIPHER_KEY_LEN);
    memcpy(r->recv_key, hs->initiator ? k2 : k1, PIGEON_NOISE_CIPHER_KEY_LEN);
    memcpy(r->handshake_hash, hs->ss.h, PIGEON_NOISE_HASH_LEN);
    memcpy(r->remote_static, hs->rs, PIGEON_NOISE_KEY_LEN);
    sodium_memzero(k1, sizeof(k1));
    sodium_memzero(k2, sizeof(k2));
    noise_handshake_end(hs);
    *out = r;
    return PIGEON_NOISE_OK;
}

int pigeon_noise_result_handshake_hash(const pigeon_noise_result *r,
                                       uint8_t out[PIGEON_NOISE_HASH_LEN])
{
    if (!r || !out) return PIGEON_NOISE_ERR_ARGUMENT;
    memcpy(out, r->handshake_hash, PIGEON_NOISE_HASH_LEN);
    return PIGEON_NOISE_OK;
}

int pigeon_noise_result_remote_static(const pigeon_noise_result *r,
                                      uint8_t out[PIGEON_NOISE_KEY_LEN])
{
    if (!r || !out) return PIGEON_NOISE_ERR_ARGUMENT;
    memcpy(out, r->remote_static, PIGEON_NOISE_KEY_LEN);
    return PIGEON_NOISE_OK;
}

void pigeon_noise_result_free(pigeon_noise_result *r)
{
    if (!r) return;
    sodium_memzero(r, sizeof(*r));
    free(r);
}

int pigeon_noise_result_take_split_keys(pigeon_noise_result *r,
                                        uint8_t send_key[PIGEON_NOISE_CIPHER_KEY_LEN],
                                        uint8_t recv_key[PIGEON_NOISE_CIPHER_KEY_LEN])
{
    if (!r || !send_key || !recv_key) return PIGEON_NOISE_ERR_ARGUMENT;
    if (r->keys_taken) return PIGEON_NOISE_ERR_STATE;
    memcpy(send_key, r->send_key, PIGEON_NOISE_CIPHER_KEY_LEN);
    memcpy(recv_key, r->recv_key, PIGEON_NOISE_CIPHER_KEY_LEN);
    sodium_memzero(r->send_key, sizeof(r->send_key));
    sodium_memzero(r->recv_key, sizeof(r->recv_key));
    r->keys_taken = true;
    return PIGEON_NOISE_OK;
}

#if defined(PIGEON_NOISE_TEST_HOOKS)
int pigeon_noise_test_set_ephemeral(pigeon_noise_handshake *hs,
                                    const uint8_t private_key[PIGEON_NOISE_CIPHER_KEY_LEN])
{
    if (!hs || !private_key) return PIGEON_NOISE_ERR_ARGUMENT;
    bool before_own_e = hs->state == NOISE_HS_INITIATOR_WRITE_MESSAGE1 ||
                        hs->state == NOISE_HS_RESPONDER_READ_MESSAGE1 ||
                        hs->state == NOISE_HS_RESPONDER_WRITE_MESSAGE2;
    if (!before_own_e) return PIGEON_NOISE_ERR_STATE;
    memcpy(hs->e_priv, private_key, PIGEON_NOISE_KEY_LEN);
    hs->ephemeral_fixed = true;
    return PIGEON_NOISE_OK;
}

bool pigeon_noise_test_secrets_wiped(const pigeon_noise_handshake *hs)
{
    return sodium_is_zero(hs->s_priv, sizeof(hs->s_priv)) &&
           sodium_is_zero(hs->e_priv, sizeof(hs->e_priv)) &&
           sodium_is_zero(hs->ss.ck, sizeof(hs->ss.ck)) &&
           sodium_is_zero(hs->ss.cs.k, sizeof(hs->ss.cs.k));
}
#endif

// --- Generated one-shot wire formats ---

//


int pigeon_wire_stream_header_encode(const char *name, size_t name_len, uint8_t *out, size_t out_len)
{
    size_t off = 0;
    { int _n = pigeon_uvarint_encode((uint64_t)name_len, out + off, out_len - off); if (_n < 0) return -1; off += (size_t)_n; }
    if (off + name_len > out_len) return -1;
    if (name_len > 0) { if (!name) return -1; memcpy(out + off, name, name_len); off += name_len; }
    return (int)off;
}

int pigeon_wire_stream_header_decode(const uint8_t *buf, size_t buf_len, char *name_buf, size_t name_buf_len, size_t *name_len_out)
{
    size_t off = 0;
    { uint64_t _len = 0; int _n = pigeon_uvarint_decode(buf + off, buf_len - off, &_len); if (_n <= 0) return -1; off += (size_t)_n;
      if (_len > buf_len - off) return -1;
      if (_len + 1 > name_buf_len) return -1;
      if (_len > 0) memcpy(name_buf, buf + off, (size_t)_len);
      name_buf[_len] = '\0';
      if (name_len_out) *name_len_out = (size_t)_len;
      off += (size_t)_len; }
    return (int)off;
}

int pigeon_wire_datagram_plaintext_encode(uint64_t channel_id, const uint8_t *payload, size_t payload_len, uint8_t *out, size_t out_len)
{
    size_t off = 0;
    { int _n = pigeon_uvarint_encode(channel_id, out + off, out_len - off); if (_n < 0) return -1; off += (size_t)_n; }
    if (off + payload_len > out_len) return -1;
    if (payload_len > 0) { memcpy(out + off, payload, payload_len); off += payload_len; }
    return (int)off;
}

int pigeon_wire_datagram_plaintext_decode(const uint8_t *buf, size_t buf_len, uint64_t *channel_id, uint8_t *payload_buf, size_t payload_buf_len, size_t *payload_len_out)
{
    size_t off = 0;
    { uint64_t _v = 0; int _n = pigeon_uvarint_decode(buf + off, buf_len - off, &_v); if (_n <= 0) return -1; if (channel_id) *channel_id = _v; off += (size_t)_n; }
    { size_t _n = buf_len - off; if (_n > payload_buf_len) return -1; if (_n > 0) memcpy(payload_buf, buf + off, _n); if (payload_len_out) *payload_len_out = _n; off = buf_len; }
    return (int)off;
}

int pigeon_wire_relay_greeting_encode_connect(const char *instance_id, size_t instance_id_len, uint8_t *out, size_t out_len)
{
    size_t off = 0;
    const size_t prefix_len = 8;
    if (off + prefix_len > out_len) return -1;
    memcpy(out + off, "connect:", prefix_len);
    off += prefix_len;
    if (instance_id && instance_id_len > 0) {
        if (off + instance_id_len > out_len) return -1;
        memcpy(out + off, instance_id, instance_id_len);
        off += instance_id_len;
    }
    return (int)off;
}

int pigeon_wire_relay_greeting_encode_register(const char *token, const char *instance_id, uint8_t *out, size_t out_len)
{
    size_t off = 0;
    const size_t prefix_len = 8;
    if (off + prefix_len > out_len) return -1;
    memcpy(out + off, "register", prefix_len);
    off += prefix_len;
    const char *parts[2];
    size_t part_lens[2];
    bool any_non_empty = false;
    parts[0] = token;
    part_lens[0] = (token ? strlen(token) : 0);
    if (parts[0] && part_lens[0] > 0) any_non_empty = true;
    parts[1] = instance_id;
    part_lens[1] = (instance_id ? strlen(instance_id) : 0);
    if (parts[1] && part_lens[1] > 0) any_non_empty = true;
    if (any_non_empty) {
        for (int i = 0; i < 2; i++) {
            if (off + 1 > out_len) return -1;
            out[off++] = ':';
            if (parts[i] && part_lens[i] > 0) {
                if (off + part_lens[i] > out_len) return -1;
                memcpy(out + off, parts[i], part_lens[i]);
                off += part_lens[i];
            }
        }
    }
    return (int)off;
}

int pigeon_wire_relay_greeting_encode_listen(const char *token, const char *instance_id, uint8_t *out, size_t out_len)
{
    size_t off = 0;
    const size_t prefix_len = 6;
    if (off + prefix_len > out_len) return -1;
    memcpy(out + off, "listen", prefix_len);
    off += prefix_len;
    const char *parts[2];
    size_t part_lens[2];
    bool any_non_empty = false;
    parts[0] = token;
    part_lens[0] = (token ? strlen(token) : 0);
    if (parts[0] && part_lens[0] > 0) any_non_empty = true;
    parts[1] = instance_id;
    part_lens[1] = (instance_id ? strlen(instance_id) : 0);
    if (parts[1] && part_lens[1] > 0) any_non_empty = true;
    if (any_non_empty) {
        for (int i = 0; i < 2; i++) {
            if (off + 1 > out_len) return -1;
            out[off++] = ':';
            if (parts[i] && part_lens[i] > 0) {
                if (off + part_lens[i] > out_len) return -1;
                memcpy(out + off, parts[i], part_lens[i]);
                off += part_lens[i];
            }
        }
    }
    return (int)off;
}

int pigeon_wire_relay_greeting_decode(const uint8_t *buf, size_t buf_len, pigeon_wire_relay_greeting_variant *out_variant, char *instance_id_buf, size_t instance_id_buf_len, size_t *instance_id_len_out, char *token_buf, size_t token_buf_len, size_t *token_len_out)
{
    if (instance_id_len_out) *instance_id_len_out = 0;
    if (token_len_out) *token_len_out = 0;
    if (buf_len >= 8 && memcmp(buf, "connect:", 8) == 0) {
        *out_variant = RELAY_GREETING_CONNECT;
        size_t off = 8;
        size_t instance_id_n = buf_len - off;
        if (instance_id_n + 1 > instance_id_buf_len) return -1;
        if (instance_id_n > 0) memcpy(instance_id_buf, buf + off, instance_id_n);
        instance_id_buf[instance_id_n] = '\0';
        if (instance_id_len_out) *instance_id_len_out = instance_id_n;
        off = buf_len;
        return (int)buf_len;
    }
    if (buf_len >= 8 && memcmp(buf, "register", 8) == 0) {
        *out_variant = RELAY_GREETING_REGISTER;
        size_t off = 8;
        if (off < buf_len) {
            if (buf[off] != ':') return -1;
            off++;
            size_t part_start = off;
            size_t part_idx = 0;
            const size_t expected = 2;
            for (; off <= buf_len; off++) {
                bool atEnd = (off == buf_len);
                if (atEnd || (part_idx + 1 < expected && buf[off] == ':')) {
                    size_t part_len = off - part_start;
                    switch (part_idx) {
                    case 0:
                        if (part_len + 1 > token_buf_len) return -1;
                        if (part_len > 0) memcpy(token_buf, buf + part_start, part_len);
                        token_buf[part_len] = '\0';
                        if (token_len_out) *token_len_out = part_len;
                        break;
                    case 1:
                        if (part_len + 1 > instance_id_buf_len) return -1;
                        if (part_len > 0) memcpy(instance_id_buf, buf + part_start, part_len);
                        instance_id_buf[part_len] = '\0';
                        if (instance_id_len_out) *instance_id_len_out = part_len;
                        break;
                    }
                    part_idx++;
                    part_start = off + 1;
                    if (atEnd) break;
                }
            }
        }
        return (int)buf_len;
    }
    if (buf_len >= 6 && memcmp(buf, "listen", 6) == 0) {
        *out_variant = RELAY_GREETING_LISTEN;
        size_t off = 6;
        if (off < buf_len) {
            if (buf[off] != ':') return -1;
            off++;
            size_t part_start = off;
            size_t part_idx = 0;
            const size_t expected = 2;
            for (; off <= buf_len; off++) {
                bool atEnd = (off == buf_len);
                if (atEnd || (part_idx + 1 < expected && buf[off] == ':')) {
                    size_t part_len = off - part_start;
                    switch (part_idx) {
                    case 0:
                        if (part_len + 1 > token_buf_len) return -1;
                        if (part_len > 0) memcpy(token_buf, buf + part_start, part_len);
                        token_buf[part_len] = '\0';
                        if (token_len_out) *token_len_out = part_len;
                        break;
                    case 1:
                        if (part_len + 1 > instance_id_buf_len) return -1;
                        if (part_len > 0) memcpy(instance_id_buf, buf + part_start, part_len);
                        instance_id_buf[part_len] = '\0';
                        if (instance_id_len_out) *instance_id_len_out = part_len;
                        break;
                    }
                    part_idx++;
                    part_start = off + 1;
                    if (atEnd) break;
                }
            }
        }
        return (int)buf_len;
    }
    *out_variant = RELAY_GREETING_UNKNOWN;
    return -1;
}


// --- Connection and framing ---



void pigeon_init(pigeon_ctx *ctx, const pigeon_transport *transport)
{
    memset(ctx, 0, sizeof(*ctx));
    if (transport) {
        ctx->transport = *transport;
    }
}

int pigeon_send(pigeon_ctx *ctx, const uint8_t *data, size_t len)
{
    if (!ctx->transport.send_stream) return -1;
    if (len > PIGEON_MAX_MSG) return -1;

    const uint8_t *payload = data;
    size_t payload_len = len;

    if (ctx->stream_channel.established) {
        // Encrypt into write_buf+4, leaving room for the 4-byte length prefix.
        // Maximum ciphertext: 8 (seq) + len + 16 (tag).
        if (8 + len + 16 + 4 > sizeof(ctx->write_buf)) return -1;
        int ct_len = pigeon_channel_encrypt(&ctx->stream_channel,
                                            data, len,
                                            ctx->write_buf + 4,
                                            sizeof(ctx->write_buf) - 4);
        if (ct_len < 0) return -1;
        // Write the 4-byte BE length prefix in front of the ciphertext.
        uint32_t ulen = (uint32_t)ct_len;
        ctx->write_buf[0] = (uint8_t)(ulen >> 24);
        ctx->write_buf[1] = (uint8_t)(ulen >> 16);
        ctx->write_buf[2] = (uint8_t)(ulen >> 8);
        ctx->write_buf[3] = (uint8_t)(ulen);
        return ctx->transport.send_stream(ctx->transport.userdata,
                                          ctx->write_buf, (size_t)(4 + ct_len));
    }

    // No encryption: frame plaintext.
    int frame_len = pigeon_frame_message(payload, payload_len,
                                         ctx->write_buf, sizeof(ctx->write_buf));
    if (frame_len < 0) return -1;

    return ctx->transport.send_stream(ctx->transport.userdata,
                                      ctx->write_buf, (size_t)frame_len);
}

int pigeon_recv(pigeon_ctx *ctx, uint8_t *out, size_t out_len)
{
    if (!ctx->transport.recv_stream) return -1;

    // Read 4-byte length prefix.
    uint8_t hdr[4];
    size_t got = 0;
    int err = ctx->transport.recv_stream(ctx->transport.userdata, hdr, 4, &got);
    if (err || got != 4) return -1;

    uint32_t frame_payload_len = pigeon_read_frame_length(hdr);
    if (frame_payload_len > PIGEON_MAX_MSG) return -1;

    if (ctx->stream_channel.established) {
        // Read ciphertext into read_buf, then decrypt into out.
        if (frame_payload_len > sizeof(ctx->read_buf)) return -1;
        got = 0;
        err = ctx->transport.recv_stream(ctx->transport.userdata,
                                         ctx->read_buf, frame_payload_len, &got);
        if (err || got != frame_payload_len) return -1;
        return pigeon_channel_decrypt(&ctx->stream_channel,
                                      ctx->read_buf, frame_payload_len,
                                      out, out_len);
    }

    // No encryption: read plaintext directly into out.
    if (frame_payload_len > out_len) return -1;
    got = 0;
    err = ctx->transport.recv_stream(ctx->transport.userdata, out, frame_payload_len, &got);
    if (err || got != frame_payload_len) return -1;

    return (int)frame_payload_len;
}

int pigeon_send_datagram(pigeon_ctx *ctx, const uint8_t *data, size_t len)
{
    if (!ctx->transport.send_datagram) return -1;

    if (ctx->datagram_channel.established) {
        if (8 + len + 16 > sizeof(ctx->write_buf)) return -1;
        int ct_len = pigeon_channel_encrypt(&ctx->datagram_channel,
                                            data, len,
                                            ctx->write_buf,
                                            sizeof(ctx->write_buf));
        if (ct_len < 0) return -1;
        return ctx->transport.send_datagram(ctx->transport.userdata,
                                            ctx->write_buf, (size_t)ct_len);
    }

    return ctx->transport.send_datagram(ctx->transport.userdata, data, len);
}

int pigeon_recv_datagram(pigeon_ctx *ctx, uint8_t *out, size_t out_len)
{
    if (!ctx->transport.recv_datagram) return -1;

    if (ctx->datagram_channel.established) {
        // Receive into read_buf, then decrypt into out.
        size_t got = 0;
        int err = ctx->transport.recv_datagram(ctx->transport.userdata,
                                               ctx->read_buf, sizeof(ctx->read_buf), &got);
        if (err) return -1;
        return pigeon_channel_decrypt(&ctx->datagram_channel,
                                      ctx->read_buf, got,
                                      out, out_len);
    }

    size_t got = 0;
    int err = ctx->transport.recv_datagram(ctx->transport.userdata, out, out_len, &got);
    if (err) return -1;
    return (int)got;
}

int pigeon_frame_message(const uint8_t *payload, size_t len,
                         uint8_t *buf, size_t buf_len)
{
    if (4 + len > buf_len) return -1;
    buf[0] = (uint8_t)(len >> 24);
    buf[1] = (uint8_t)(len >> 16);
    buf[2] = (uint8_t)(len >> 8);
    buf[3] = (uint8_t)(len);
    memcpy(buf + 4, payload, len);
    return (int)(4 + len);
}

uint32_t pigeon_read_frame_length(const uint8_t *buf)
{
    return ((uint32_t)buf[0] << 24) |
           ((uint32_t)buf[1] << 16) |
           ((uint32_t)buf[2] << 8)  |
           ((uint32_t)buf[3]);
}

// --- Multi-channel wire helpers ---

int pigeon_uvarint_encode(uint64_t v, uint8_t *buf, size_t buf_len)
{
    size_t i = 0;
    while (v >= 0x80) {
        if (i >= buf_len) return -1;
        buf[i++] = (uint8_t)(v) | 0x80u;
        v >>= 7;
    }
    if (i >= buf_len) return -1;
    buf[i++] = (uint8_t)(v);
    return (int)i;
}

int pigeon_uvarint_decode(const uint8_t *buf, size_t buf_len, uint64_t *out)
{
    uint64_t v = 0;
    unsigned shift = 0;
    for (size_t i = 0; i < buf_len; i++) {
        uint8_t b = buf[i];
        if (i == 9 && b > 1) {
            // 10th byte may only contribute 1 bit (uint64 max).
            return -1;
        }
        v |= (uint64_t)(b & 0x7fu) << shift;
        if ((b & 0x80u) == 0) {
            *out = v;
            return (int)(i + 1);
        }
        shift += 7;
        if (shift >= 64) return -1;
    }
    return 0; // truncated
}

// Stream-header encoder/decoder are protogen-generated in
// c/src/wire_gen.c — pigeon_wire_stream_header_{encode,decode}. Under
// T45's remote-Listen L1 model each accepted client rides its own
// end-to-end QUIC pipe, so the header is just [varint name-len][name]
// with no backend/client variant and no 4-byte clientTag prefix. Call
// sites use the generated names directly; we no longer hand-roll them
// here.

// AEAD-wrapped datagram: wire = AEAD(plaintext). The *plaintext* layout
// is protogen-generated (pigeon_wire_datagram_plaintext_encode); this
// wrapper layers AEAD on top. Under T45 there is no clientTag prefix —
// each session owns its own QUIC pipe, so the pipe is the demux.
int pigeon_encode_datagram(pigeon_channel *ch,
                           uint64_t channel_id,
                           const uint8_t *payload, size_t payload_len,
                           uint8_t *out, size_t out_len)
{
    if (!ch || !ch->established) return -1;
    if (payload_len > PIGEON_MAX_MSG) return -1;

    // Compose the AEAD-plaintext (the protogen byte format) on the
    // heap: a per-call 1 MiB stack would overflow every host runtime
    // (see T38 in the audit log).
    size_t plain_cap = PIGEON_MAX_VARINT_LEN + PIGEON_MAX_MSG;
    uint8_t *plain = (uint8_t *)malloc(plain_cap);
    if (!plain) return -1;
    int plain_len = pigeon_wire_datagram_plaintext_encode(channel_id,
                                                          payload, payload_len,
                                                          plain, plain_cap);
    if (plain_len < 0) { free(plain); return -1; }

    int ct = pigeon_channel_encrypt(ch, plain, (size_t)plain_len,
                                    out, out_len);
    free(plain);
    if (ct < 0) return -1;
    return ct;
}

int pigeon_decode_datagram(pigeon_channel *ch,
                           const uint8_t *wire, size_t wire_len,
                           uint64_t *channel_id,
                           uint8_t *payload_buf, size_t payload_buf_len)
{
    if (!ch || !ch->established) return -1;

    // AEAD-decrypt into a heap scratch buffer, then decode the
    // protogen plaintext format. Heap-allocated for the same reason as
    // pigeon_encode_datagram above (T38).
    uint8_t *plain = (uint8_t *)malloc(PIGEON_MAX_MSG);
    if (!plain) return -1;
    int pn = pigeon_channel_decrypt(ch, wire, wire_len,
                                    plain, PIGEON_MAX_MSG);
    if (pn < 0) { free(plain); return -1; }

    uint64_t cid = 0;
    size_t payload_len = 0;
    int dn = pigeon_wire_datagram_plaintext_decode(plain, (size_t)pn,
                                                   &cid,
                                                   payload_buf, payload_buf_len,
                                                   &payload_len);
    free(plain);
    if (dn < 0) return -1;
    if (channel_id) *channel_id = cid;
    return (int)payload_len;
}

// Magic bytes and version for PairingRecord serialisation.
#define PIGEON_PR_MAGIC0 0x50u /* 'P' */
#define PIGEON_PR_MAGIC1 0x47u /* 'G' */
#define PIGEON_PR_MAGIC2 0x52u /* 'R' */
#define PIGEON_PR_VERSION 1u

int pigeon_pairing_record_serialize(const pigeon_pairing_record *rec,
                                    uint8_t *buf, size_t buf_len)
{
    if (buf_len < PIGEON_PAIRING_RECORD_SIZE) return -1;

    buf[0] = PIGEON_PR_MAGIC0;
    buf[1] = PIGEON_PR_MAGIC1;
    buf[2] = PIGEON_PR_MAGIC2;
    buf[3] = PIGEON_PR_VERSION;

    memcpy(buf +   4, rec->peer_instance_id,  64);
    memcpy(buf +  68, rec->relay_url,         256);
    memcpy(buf + 324, rec->local_private_key,  32);
    memcpy(buf + 356, rec->local_public_key,   32);
    memcpy(buf + 388, rec->peer_public_key,    32);

    return PIGEON_PAIRING_RECORD_SIZE;
}

int pigeon_pairing_record_deserialize(pigeon_pairing_record *rec,
                                      const uint8_t *buf, size_t buf_len)
{
    if (buf_len < PIGEON_PAIRING_RECORD_SIZE) return -1;
    if (buf[0] != PIGEON_PR_MAGIC0 ||
        buf[1] != PIGEON_PR_MAGIC1 ||
        buf[2] != PIGEON_PR_MAGIC2) return -1;
    if (buf[3] != PIGEON_PR_VERSION) return -1;

    memcpy(rec->peer_instance_id,  buf +   4,  64);
    memcpy(rec->relay_url,         buf +  68, 256);
    memcpy(rec->local_private_key, buf + 324,  32);
    memcpy(rec->local_public_key,  buf + 356,  32);
    memcpy(rec->peer_public_key,   buf + 388,  32);

    return PIGEON_PAIRING_RECORD_SIZE;
}

// --- Multi-channel session API ---

void pigeon_session_close(pigeon_session *s)
{
    if (!s) return;
    // Close any peer-opened sub-streams this session buffered but the
    // application never picked up.
    for (size_t i = 0; i < PIGEON_SESSION_MAX_INCOMING; i++) {
        if (s->incoming[i].in_use && s->incoming[i].handle != NULL
                && s->transport.close_stream != NULL) {
            (void)s->transport.close_stream(s->transport.userdata,
                                            s->incoming[i].handle);
        }
        s->incoming[i].in_use = false;
        s->incoming[i].handle = NULL;
    }
    free(s->scratch_a); s->scratch_a = NULL;
    free(s->scratch_b); s->scratch_b = NULL;
    s->scratch_size = 0;
    // Tear down an adopted listen transport (pigeon_listener_accept).
    // owner_close drops the QUIC connection; owner_free releases the
    // heap box. Run once, then clear so a second close is a no-op.
    if (s->owner != NULL) {
        if (s->owner_close != NULL) s->owner_close(s->owner);
        if (s->owner_free  != NULL) s->owner_free(s->owner);
        s->owner       = NULL;
        s->owner_close = NULL;
        s->owner_free  = NULL;
    }
}

// Labels must match cwire/connect.go (🎯T53).
#define PIGEON_AEAD_STREAM_PREFIX "pigeon/v1/stream:"
#define PIGEON_AEAD_DATAGRAM_INFO "pigeon/v1/datagram"

// Derive ModeStrict stream AEAD for `name` (may be empty) into *out.
static int pigeon_session_stream_aead(const pigeon_session *s,
                                      const char *name,
                                      pigeon_channel *out)
{
    char info[sizeof(PIGEON_AEAD_STREAM_PREFIX) + PIGEON_MAX_NAME_LEN];
    size_t nlen = name ? strlen(name) : 0;
    if (nlen >= PIGEON_MAX_NAME_LEN) return -1;
    size_t plen = sizeof(PIGEON_AEAD_STREAM_PREFIX) - 1;
    memcpy(info, PIGEON_AEAD_STREAM_PREFIX, plen);
    if (nlen > 0) memcpy(info + plen, name, nlen);
    size_t info_len = plen + nlen;

    uint8_t sk[32], rk[32];
    if (pigeon_diversify_key(s->base_send_key,
                             (const uint8_t *)info, info_len, sk) != 0)
        return -1;
    if (pigeon_diversify_key(s->base_recv_key,
                             (const uint8_t *)info, info_len, rk) != 0)
        return -1;
    pigeon_channel_init(out, sk, rk, PIGEON_MODE_STRICT);
    memset(sk, 0, sizeof(sk));
    memset(rk, 0, sizeof(rk));
    return 0;
}

static int pigeon_session_bind_base_keys(pigeon_session *s,
                                         const uint8_t *send_key,
                                         const uint8_t *recv_key)
{
    memcpy(s->base_send_key, send_key, 32);
    memcpy(s->base_recv_key, recv_key, 32);
    s->keys_ready = true;

    // Empty-name stream channel (primary / legacy sess->channel).
    if (pigeon_session_stream_aead(s, "", &s->channel) != 0) return -1;

    // Datagram ModeDatagrams channel.
    uint8_t sk[32], rk[32];
    const char *dinfo = PIGEON_AEAD_DATAGRAM_INFO;
    if (pigeon_diversify_key(s->base_send_key,
                             (const uint8_t *)dinfo, strlen(dinfo), sk) != 0)
        return -1;
    if (pigeon_diversify_key(s->base_recv_key,
                             (const uint8_t *)dinfo, strlen(dinfo), rk) != 0)
        return -1;
    pigeon_channel_init(&s->dg_channel, sk, rk, PIGEON_MODE_DATAGRAMS);
    memset(sk, 0, sizeof(sk));
    memset(rk, 0, sizeof(rk));
    return 0;
}

int pigeon_session_init(pigeon_session *s,
                        const pigeon_transport *transport,
                        const pigeon_channel *channel,
                        const pigeon_dgchannel_def *datagrams,
                        size_t datagram_count)
{
    if (!s || !transport || !channel) return -1;
    if (datagram_count > PIGEON_MAX_DATAGRAM_CHANNELS) return -1;

    memset(s, 0, sizeof(*s));
    s->transport = *transport;

    // Activation path: channel carries raw ECDH session keys in
    // ModeStrict. Fork stream/datagram sub-channels (🎯T53). Pairing
    // mode: channel.established is false — leave keys_ready false.
    if (channel->established) {
        if (pigeon_session_bind_base_keys(s, channel->send_key,
                                          channel->recv_key) != 0) {
            return -1;
        }
    }

    // Validate the (name, id) list: no duplicate ids, no id == 0
    // (reserved), no name overflow.
    for (size_t i = 0; i < datagram_count; i++) {
        if (datagrams[i].channel_id == 0) return -1;
        size_t nl = strlen(datagrams[i].name);
        if (nl == 0 || nl >= PIGEON_MAX_NAME_LEN) return -1;
        for (size_t j = 0; j < i; j++) {
            if (datagrams[j].channel_id == datagrams[i].channel_id) return -1;
        }
        s->datagrams[i] = datagrams[i];
    }
    s->datagram_count = datagram_count;
    s->max_dg_payload = PIGEON_WIRE_MAX_DATAGRAM_PAYLOAD;
    s->next_dg_msg_id = 1;
    return 0;
}

int pigeon_session_open_stream(pigeon_session *s,
                               const char *name,
                               pigeon_stream *out_stream)
{
    if (!s || !name || !out_stream) return -1;
    size_t name_len = strlen(name);
    if (name_len == 0 || name_len >= PIGEON_MAX_NAME_LEN) return -1;
    if (!s->transport.open_stream || !s->transport.send_on_stream) return -1;

    pigeon_stream_handle *h = NULL;
    if (s->transport.open_stream(s->transport.userdata, &h) != 0) return -1;

    // Compose the unencrypted name-binding header and write it as the
    // first message on the stream. Under T45 the header is just
    // [varint name-len][name] — no clientTag prefix.
    uint8_t hdr[PIGEON_MAX_STREAM_HEADER];
    int hn = pigeon_wire_stream_header_encode(name, name_len, hdr, sizeof(hdr));
    if (hn < 0) {
        if (s->transport.close_stream) s->transport.close_stream(s->transport.userdata, h);
        return -1;
    }
    if (s->transport.send_on_stream(s->transport.userdata, h, hdr, (size_t)hn) != 0) {
        if (s->transport.close_stream) s->transport.close_stream(s->transport.userdata, h);
        return -1;
    }

    out_stream->session = s;
    out_stream->handle  = h;
    memcpy(out_stream->name, name, name_len);
    out_stream->name[name_len] = '\0';
    if (pigeon_stream_bind_aead(out_stream) != 0) {
        if (s->transport.close_stream) s->transport.close_stream(s->transport.userdata, h);
        return -1;
    }
    return 0;
}

int pigeon_stream_bind_aead(pigeon_stream *s)
{
    if (!s || !s->session) return -1;
    memset(&s->aead, 0, sizeof(s->aead));
    if (!s->session->keys_ready) return 0;
    return pigeon_session_stream_aead(s->session, s->name, &s->aead);
}

int pigeon_session_get_datagram(pigeon_session *s,
                                const char *name,
                                pigeon_datagram *out)
{
    if (!s || !name || !out) return -1;
    for (size_t i = 0; i < s->datagram_count; i++) {
        if (strcmp(s->datagrams[i].name, name) == 0) {
            out->session    = s;
            out->channel_id = s->datagrams[i].channel_id;
            size_t nl = strlen(name);
            memcpy(out->name, name, nl);
            out->name[nl] = '\0';
            return 0;
        }
    }
    return -1;
}

int pigeon_stream_send(pigeon_stream *s,
                       const uint8_t *msg, size_t msg_len)
{
    if (!s || !s->session || !s->handle) return -1;
    pigeon_session *sess = s->session;
    if (!sess->transport.send_on_stream) return -1;

    // Pairing-mode session: no per-stream AEAD. Mirror Go's Stream.Send —
    // send plaintext as one length-prefixed message so
    // pigeon_session_primary() callers can drive the pairing ceremony
    // over the primary stream before the AEAD channel exists.
    if (!s->aead.established) {
        return sess->transport.send_on_stream(sess->transport.userdata,
                                              s->handle, msg, msg_len);
    }

    // Per-call storage: a blocking receive must not hold session scratch
    // while a concurrent send encrypts into it (including same-stream reply).
    size_t cap = PIGEON_MAX_MSG + 64;
    uint8_t *scratch = (uint8_t *)malloc(cap);
    if (!scratch) return -1;

    // Per-stream ModeStrict AEAD (🎯T53).
    int ctn = pigeon_channel_encrypt(&s->aead, msg, msg_len,
                                     scratch, cap);
    int rv = ctn < 0 ? -1 : sess->transport.send_on_stream(
        sess->transport.userdata, s->handle, scratch, (size_t)ctn);
    free(scratch);
    return rv;
}

int pigeon_stream_recv(pigeon_stream *s,
                       uint8_t *buf, size_t buf_len)
{
    if (!s || !s->session || !s->handle) return -1;
    pigeon_session *sess = s->session;
    if (!sess->transport.recv_on_stream) return -1;

    // Pairing-mode mirror of pigeon_stream_send: read plaintext directly
    // into the caller's buffer when per-stream AEAD is not established.
    if (!s->aead.established) {
        size_t got = 0;
        if (sess->transport.recv_on_stream(sess->transport.userdata, s->handle,
                                           buf, buf_len, &got) != 0) {
            return -1;
        }
        return (int)got;
    }

    size_t cap = PIGEON_MAX_MSG + 64;
    uint8_t *scratch = (uint8_t *)malloc(cap);
    if (!scratch) return -1;

    size_t got = 0;
    if (sess->transport.recv_on_stream(sess->transport.userdata, s->handle,
                                       scratch, cap, &got) != 0) {
        free(scratch);
        return -1;
    }
    int rv = pigeon_channel_decrypt(&s->aead, scratch, got, buf, buf_len);
    free(scratch);
    return rv;
}

int pigeon_stream_close_write(pigeon_stream *s)
{
    return pigeon_stream_close(s);
}

int pigeon_stream_reset(pigeon_stream *s)
{
    if (!s || !s->session || !s->handle) return -1;
    if (s->session->transport.reset_stream) {
        return s->session->transport.reset_stream(s->session->transport.userdata, s->handle);
    }
    if (!s->session->transport.close_stream) return 0;
    return s->session->transport.close_stream(s->session->transport.userdata, s->handle);
}

int pigeon_stream_close(pigeon_stream *s)
{
    if (!s || !s->session || !s->handle) return -1;
    if (!s->session->transport.close_stream) return 0;
    return s->session->transport.close_stream(s->session->transport.userdata, s->handle);
}

// AEAD overhead used only for chunk sizing (8-byte seq + 16-byte tag).
#define PIGEON_DG_AEAD_OVERHEAD 24
// Conservative varint allowance for channel-id when budgeting chunks.
#define PIGEON_DG_CID_BUDGET 10

static size_t pigeon_dg_chunk_budget(size_t max_payload, size_t outer_oh)
{
    if (max_payload <= outer_oh + PIGEON_DG_AEAD_OVERHEAD + PIGEON_DG_CID_BUDGET) {
        return 1;
    }
    return max_payload - outer_oh - PIGEON_DG_AEAD_OVERHEAD - PIGEON_DG_CID_BUDGET;
}

int pigeon_datagram_send(pigeon_datagram *d,
                         const uint8_t *payload, size_t payload_len)
{
    if (!d || !d->session) return -1;
    pigeon_session *sess = d->session;
    if (!sess->transport.send_datagram) return -1;
    if (!sess->dg_channel.established) return -1;
    if (payload_len > 0 && !payload) return -1;

    // Per-call frames: concurrent datagram receive and send must not share
    // scratch, including while recv_datagram blocks in the QUIC pump.
    size_t cap = PIGEON_MAX_MSG + 64;
    uint8_t *scratch_a = (uint8_t *)malloc(cap * 2);
    if (!scratch_a) return -1;
    uint8_t *scratch_b = scratch_a + cap;
    int result = -1;

    size_t max_p = sess->max_dg_payload ? sess->max_dg_payload
                                        : (size_t)PIGEON_WIRE_MAX_DATAGRAM_PAYLOAD;
    size_t whole_budget = pigeon_dg_chunk_budget(max_p, 1);

    if (payload_len <= whole_budget) {
        int wn = pigeon_encode_datagram(&sess->dg_channel,
                                        d->channel_id,
                                        payload, payload_len,
                                        scratch_a, cap);
        if (wn < 0) goto out;
        if ((size_t)wn + 1 > cap) goto out;
        // Prefix 0x00 (whole) in scratch_b then send.
        scratch_b[0] = PIGEON_WIRE_DG_CONN_WHOLE;
        memcpy(scratch_b + 1, scratch_a, (size_t)wn);
        result = sess->transport.send_datagram(sess->transport.userdata,
                                               scratch_b, (size_t)wn + 1);
        goto out;
    }

    size_t chunk_budget = pigeon_dg_chunk_budget(max_p, 1 + PIGEON_WIRE_FRAG_HEADER_SIZE);
    if (chunk_budget < 1) goto out;
    size_t total = (payload_len + chunk_budget - 1) / chunk_budget;
    if (total < 2) total = 2;
    if (total > 65535) goto out;

    uint32_t msg_id = sess->next_dg_msg_id++;
    if (sess->next_dg_msg_id == 0) sess->next_dg_msg_id = 1;

    for (size_t i = 0; i < total; i++) {
        size_t start = i * chunk_budget;
        size_t end = start + chunk_budget;
        if (end > payload_len) end = payload_len;
        size_t clen = end - start;
        int wn = pigeon_encode_datagram(&sess->dg_channel,
                                        d->channel_id,
                                        payload + start, clen,
                                        scratch_a, cap);
        if (wn < 0) goto out;
        size_t frame_len = 1 + PIGEON_WIRE_FRAG_HEADER_SIZE + (size_t)wn;
        if (frame_len > cap) goto out;
        uint8_t *frame = scratch_b;
        frame[0] = PIGEON_WIRE_DG_CONN_FRAGMENT;
        frame[1] = (uint8_t)(msg_id >> 24);
        frame[2] = (uint8_t)(msg_id >> 16);
        frame[3] = (uint8_t)(msg_id >> 8);
        frame[4] = (uint8_t)(msg_id);
        frame[5] = (uint8_t)((uint16_t)i >> 8);
        frame[6] = (uint8_t)(i);
        frame[7] = (uint8_t)((uint16_t)total >> 8);
        frame[8] = (uint8_t)(total);
        memcpy(frame + 1 + PIGEON_WIRE_FRAG_HEADER_SIZE, scratch_a, (size_t)wn);
        if (sess->transport.send_datagram(sess->transport.userdata,
                                          frame, frame_len) != 0) {
            goto out;
        }
    }
    result = 0;
out:
    free(scratch_a);
    return result;
}

int pigeon_datagram_recv(pigeon_datagram *d,
                         uint8_t *buf, size_t buf_len,
                         pigeon_datagram_part *part)
{
    if (!d || !d->session || !part) return -1;
    pigeon_session *sess = d->session;
    if (!sess->transport.recv_datagram) return -1;
    if (!sess->dg_channel.established) return -1;

    size_t cap = PIGEON_MAX_MSG + 64;
    uint8_t *scratch_a = (uint8_t *)malloc(cap);
    if (!scratch_a) return -1;
    int result = -1;
    size_t got = 0;
    if (sess->transport.recv_datagram(sess->transport.userdata,
                                      scratch_a, cap, &got) != 0) {
        goto out;
    }
    if (got == 0) goto out;

    uint32_t msg_id = 0;
    uint16_t index = 0, total = 1;
    const uint8_t *ct = scratch_a;
    size_t ct_len = got;

    if (got >= 1 && scratch_a[0] == PIGEON_WIRE_DG_CONN_WHOLE) {
        ct = scratch_a + 1;
        ct_len = got - 1;
        index = 0;
        total = 1;
        msg_id = 0;
    } else if (got >= 1 + PIGEON_WIRE_FRAG_HEADER_SIZE &&
               scratch_a[0] == PIGEON_WIRE_DG_CONN_FRAGMENT) {
        const uint8_t *h = scratch_a + 1;
        msg_id = ((uint32_t)h[0] << 24) | ((uint32_t)h[1] << 16) |
                 ((uint32_t)h[2] << 8) | (uint32_t)h[3];
        index = (uint16_t)(((uint16_t)h[4] << 8) | h[5]);
        total = (uint16_t)(((uint16_t)h[6] << 8) | h[7]);
        if (total < 2 || index >= total) goto out;
        ct = scratch_a + 1 + PIGEON_WIRE_FRAG_HEADER_SIZE;
        ct_len = got - 1 - PIGEON_WIRE_FRAG_HEADER_SIZE;
    }
    // else: pre-T59 unframed AEAD — treat as whole.

    uint64_t cid = 0;
    int pn = pigeon_decode_datagram(&sess->dg_channel,
                                    ct, ct_len, &cid,
                                    buf, buf_len);
    if (pn < 0) goto out;
    if (cid != d->channel_id) {
        result = -2;
        goto out;
    }
    part->msg_id = msg_id;
    part->index = index;
    part->total = total;
    result = pn;
out:
    free(scratch_a);
    return result;
}

// --- pigeon_session_primary / pigeon_connect (T32.3) ---

int pigeon_session_primary(pigeon_session *s, pigeon_stream *out_stream)
{
    if (!s || !out_stream || !s->primary) return -1;
    out_stream->session = s;
    out_stream->handle  = s->primary;
    out_stream->name[0] = '\0'; // Primary stream has empty name.
    return pigeon_stream_bind_aead(out_stream);
}

// derive_session_channel mirrors crypto.PairingRecord.DeriveChannel
// (Go): two HKDF-SHA256 expansions from the X25519 shared secret,
// using `send_info` / `recv_info` as separate KDF context labels.
// Writes 32-byte send/recv keys into out_send/out_recv. Returns 0 on
// success.
static int derive_session_channel(const pigeon_pairing_record *rec,
                                  const uint8_t *send_info, size_t send_info_len,
                                  const uint8_t *recv_info, size_t recv_info_len,
                                  const uint8_t *nonce,
                                  uint8_t *out_send, uint8_t *out_recv)
{
    // Bind the per-session nonce into the HKDF info so concurrent /
    // reconnecting sessions under one PairingRecord derive distinct keys
    // (🎯T44.1). info = direction-label || nonce.
    uint8_t send_full[64], recv_full[64];
    if (send_info_len + PIGEON_AUTH_NONCE_LEN > sizeof(send_full)) return -1;
    if (recv_info_len + PIGEON_AUTH_NONCE_LEN > sizeof(recv_full)) return -1;
    memcpy(send_full, send_info, send_info_len);
    memcpy(send_full + send_info_len, nonce, PIGEON_AUTH_NONCE_LEN);
    memcpy(recv_full, recv_info, recv_info_len);
    memcpy(recv_full + recv_info_len, nonce, PIGEON_AUTH_NONCE_LEN);

    if (pigeon_derive_session_key(rec->local_private_key,
                                  rec->peer_public_key,
                                  send_full, send_info_len + PIGEON_AUTH_NONCE_LEN,
                                  out_send) != 0) return -1;
    if (pigeon_derive_session_key(rec->local_private_key,
                                  rec->peer_public_key,
                                  recv_full, recv_info_len + PIGEON_AUTH_NONCE_LEN,
                                  out_recv) != 0) return -1;
    return 0;
}

int pigeon_connect_on_transport(const pigeon_transport *transport,
                                pigeon_stream_handle *primary_handle,
                                const char *peer_instance_id,
                                const char *device_id,
                                const pigeon_pairing_record *record,
                                const pigeon_dgchannel_def *datagrams,
                                size_t datagram_count,
                                pigeon_session *out_session)
{
    if (!transport || !primary_handle || !out_session) return -1;
    if (!transport->send_on_stream || !transport->recv_on_stream) return -1;

    bool pairing_mode = (record == NULL);
    if (!pairing_mode && (device_id == NULL || device_id[0] == '\0')) {
        // Activation mode requires the client's device id.
        return -1;
    }
    if (peer_instance_id == NULL) return -1;

    // Under T45 the relay's "ok" ack means this QUIC connection is
    // already bridged end-to-end onto a backend listen, so the primary
    // is a clean pipe straight to the backend — no relay-level framing.
    //
    // 1. Pairing mode has no activation handshake; the backend gates
    //    Session creation on a real client match by reading one empty
    //    "arrival marker" message on the primary (see Go's Connect /
    //    Listener.activate). Activation mode skips the marker: its first
    //    primary message IS the auth_request, which already serves as
    //    the gate.
    if (pairing_mode) {
        if (transport->send_on_stream(transport->userdata, primary_handle,
                                      NULL, 0) != 0) {
            return -1;
        }
    }

    // 2. Run the client-side activation handshake (or skip in pairing mode).
    //    On success the AEAD channel is derived from the PairingRecord;
    //    in pairing mode the channel stays unestablished and the caller
    //    drives the ceremony over Session.Primary().
    pigeon_channel channel;
    memset(&channel, 0, sizeof(channel));
    if (!pairing_mode) {
        pigeon_client_machine cm;
        uint8_t session_nonce[PIGEON_AUTH_NONCE_LEN];
        if (pigeon_run_client_activation(transport, primary_handle,
                                         device_id, /*route=*/"", &cm,
                                         NULL, 0, session_nonce) != 0) {
            return -1;
        }
        // We don't retain the machine post-activation (matches Go's
        // newClientSessionMachine, which advances the spec state and is
        // then held by Session for future executor-mediated I/O —
        // deferred work in T39).
        uint8_t send_key[32], recv_key[32];
        // Mirror Go's pigeon.Connect: send=client->backend, recv=backend->client.
        const char send_info[] = "client->backend";
        const char recv_info[] = "backend->client";
        if (derive_session_channel(record,
                                   (const uint8_t *)send_info, sizeof(send_info) - 1,
                                   (const uint8_t *)recv_info, sizeof(recv_info) - 1,
                                   session_nonce,
                                   send_key, recv_key) != 0) {
            return -1;
        }
        pigeon_channel_init(&channel, send_key, recv_key, PIGEON_MODE_STRICT);
    }
    // Note: in pairing mode `channel` stays zero-initialised; channel.
    // established is false, which pigeon_stream_send / _datagram_send
    // already reject. The caller switches to a derived channel later.

    // 3. Initialise the session (client side).
    if (pigeon_session_init(out_session, transport, &channel,
                            datagrams, datagram_count) != 0) {
        return -1;
    }
    out_session->primary = primary_handle;
    (void)peer_instance_id; // Reserved for future peer_id storage (Go's
                            // Session.PeerID); not stored in pigeon_session
                            // today.
    return 0;
}

// --- Pairing driver FSM (generated-machine stepping) ---



static int step_ok(int rv)
{
	return rv == 1 ? 0 : -1;
}

int pigeon_pair_driver_acceptor_setup(pigeon_acceptor_machine *m)
{
	if (!m) return -1;
	if (step_ok(pigeon_acceptor_step(m, PIGEON_PAIRINGCEREMONY_EVENT_PAIR_BEGIN)) != 0) return -1;
	if (step_ok(pigeon_acceptor_step(m, PIGEON_PAIRINGCEREMONY_EVENT_EPHEMERAL_READY)) != 0) return -1;
	if (step_ok(pigeon_acceptor_step(m, PIGEON_PAIRINGCEREMONY_EVENT_RELAY_REGISTERED)) != 0) return -1;
	return 0;
}

int pigeon_pair_driver_acceptor_on_hello(pigeon_acceptor_machine *m)
{
	if (!m) return -1;
	return step_ok(pigeon_acceptor_handle_message(m, PIGEON_PAIRINGCEREMONY_MSG_HELLO));
}

int pigeon_pair_driver_acceptor_on_reveal_ok(pigeon_acceptor_machine *m)
{
	if (!m) return -1;
	return step_ok(pigeon_acceptor_handle_message(m, PIGEON_PAIRINGCEREMONY_MSG_REVEAL));
}

int pigeon_pair_driver_acceptor_on_commit_fail(pigeon_acceptor_machine *m)
{
	if (!m) return -1;
	return step_ok(pigeon_acceptor_step(m, PIGEON_PAIRINGCEREMONY_EVENT_COMMIT_FAIL));
}

int pigeon_pair_driver_acceptor_after_code_derived(pigeon_acceptor_machine *m)
{
	if (!m) return -1;
	return step_ok(pigeon_acceptor_step(m, PIGEON_PAIRINGCEREMONY_EVENT_CODE_READY));
}

int pigeon_pair_driver_acceptor_after_user_confirm(pigeon_acceptor_machine *m)
{
	if (!m) return -1;
	return step_ok(pigeon_acceptor_step(m, PIGEON_PAIRINGCEREMONY_EVENT_USER_CONFIRM));
}

int pigeon_pair_driver_acceptor_on_peer_confirm(pigeon_acceptor_machine *m)
{
	if (!m) return -1;
	return step_ok(pigeon_acceptor_handle_message(m, PIGEON_PAIRINGCEREMONY_MSG_CONFIRM_TO_ACCEPTOR));
}

int pigeon_pair_driver_initiator_setup(pigeon_initiator_machine *m)
{
	if (!m) return -1;
	if (step_ok(pigeon_initiator_step(m, PIGEON_PAIRINGCEREMONY_EVENT_TOKEN_RECEIVED)) != 0) return -1;
	if (step_ok(pigeon_initiator_step(m, PIGEON_PAIRINGCEREMONY_EVENT_TOKEN_DECODED)) != 0) return -1;
	if (step_ok(pigeon_initiator_step(m, PIGEON_PAIRINGCEREMONY_EVENT_EPHEMERAL_READY)) != 0) return -1;
	return 0;
}

int pigeon_pair_driver_initiator_before_hello(pigeon_initiator_machine *m)
{
	if (!m) return -1;
	return step_ok(pigeon_initiator_step(m, PIGEON_PAIRINGCEREMONY_EVENT_RELAY_CONNECTED));
}

int pigeon_pair_driver_initiator_on_welcome(pigeon_initiator_machine *m)
{
	if (!m) return -1;
	return step_ok(pigeon_initiator_handle_message(m, PIGEON_PAIRINGCEREMONY_MSG_WELCOME));
}

int pigeon_pair_driver_initiator_after_reveal_sent(pigeon_initiator_machine *m)
{
	if (!m) return -1;
	if (step_ok(pigeon_initiator_step(m, PIGEON_PAIRINGCEREMONY_EVENT_REVEAL_SENT)) != 0) return -1;
	return step_ok(pigeon_initiator_step(m, PIGEON_PAIRINGCEREMONY_EVENT_CODE_READY));
}

int pigeon_pair_driver_initiator_after_user_confirm(pigeon_initiator_machine *m)
{
	if (!m) return -1;
	return step_ok(pigeon_initiator_step(m, PIGEON_PAIRINGCEREMONY_EVENT_USER_CONFIRM));
}

int pigeon_pair_driver_initiator_on_peer_confirm(pigeon_initiator_machine *m)
{
	if (!m) return -1;
	return step_ok(pigeon_initiator_handle_message(m, PIGEON_PAIRINGCEREMONY_MSG_CONFIRM_TO_INITIATOR));
}

int pigeon_pair_driver_replay_happy_path(void)
{
	pigeon_acceptor_machine acc;
	pigeon_initiator_machine init;

	pigeon_acceptor_machine_init(&acc);
	pigeon_initiator_machine_init(&init);

	if (pigeon_pair_driver_acceptor_setup(&acc) != 0) return -1;
	if (pigeon_pair_driver_acceptor_on_hello(&acc) != 0) return -1;
	if (pigeon_pair_driver_acceptor_on_reveal_ok(&acc) != 0) return -1;
	if (pigeon_pair_driver_acceptor_after_code_derived(&acc) != 0) return -1;
	if (pigeon_pair_driver_acceptor_after_user_confirm(&acc) != 0) return -1;
	if (pigeon_pair_driver_acceptor_on_peer_confirm(&acc) != 0) return -1;
	if (acc.state != PIGEON_ACCEPTOR_PAIRED) return -1;

	if (pigeon_pair_driver_initiator_setup(&init) != 0) return -1;
	if (pigeon_pair_driver_initiator_before_hello(&init) != 0) return -1;
	if (pigeon_pair_driver_initiator_on_welcome(&init) != 0) return -1;
	if (pigeon_pair_driver_initiator_after_reveal_sent(&init) != 0) return -1;
	if (pigeon_pair_driver_initiator_after_user_confirm(&init) != 0) return -1;
	if (pigeon_pair_driver_initiator_on_peer_confirm(&init) != 0) return -1;
	if (init.state != PIGEON_INITIATOR_PAIRED) return -1;

	return 0;
}

// --- Pairing ceremony driver ---


// Wire-level pairing ceremony driver (C side).
//
// 🎯T60.4: transition SSoT is protocol/pairing.yaml → pairingceremony_gen.c.
// pigeon_pair_* performs JSON wire I/O; FSM stepping is only via
// pairing_driver_fsm.c (also replayed by conformance tests).
//
// pigeon_pair_acceptor and pigeon_pair_initiator implement the same
// hello/welcome/reveal/confirm exchange that Go's pairing.runAcceptor /
// runInitiator drive over a pigeon.Conn. Messages are JSON with
// base64-encoded byte fields — byte-for-byte compatible with the Go
// encoding/json marshaller.
//
// 🎯T52: the initiator commits to its ephemeral pubkey before reveal
// so a relay MitM cannot grind SAS codes after seeing peer keys:
//   hello  = {commit = SHA256("pigeon-sas-commit"||eph||blind), identity, instance}
//   welcome = {eph_pub, identity, instance}
//   reveal = {eph_pub, blind}
//   confirm = {}
//
// The only external I/O is through pigeon_transport.send_on_stream /
// recv_on_stream, plus pigeon_derive_confirmation_code /
// pigeon_sas_commit / pigeon_sas_commit_verify from crypto.c.



// ---------------------------------------------------------------------------
// Minimal base64 encoder (RFC 4648 standard alphabet, with padding).
// Go's encoding/json uses standard base64 with padding for []byte fields,
// so a 32-byte key encodes to 44 characters.
// ---------------------------------------------------------------------------

static const char b64_table[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

// b64_encode: encode `src_len` bytes from `src` into `dst` (null-terminated).
// `dst` must be at least ceil(src_len/3)*4 + 1 bytes.
// Returns the number of base64 characters written (not counting NUL).
static int b64_encode(const uint8_t *src, size_t src_len, char *dst, size_t dst_len)
{
    size_t out = 0;
    for (size_t i = 0; i < src_len; ) {
        uint32_t b0 = src[i++];
        uint32_t b1 = (i < src_len) ? src[i++] : 0;
        uint32_t b2 = (i < src_len) ? src[i++] : 0;
        if (out + 4 >= dst_len) return -1;
        dst[out++] = b64_table[(b0 >> 2) & 0x3F];
        dst[out++] = b64_table[((b0 & 0x3) << 4) | ((b1 >> 4) & 0xF)];
        dst[out++] = b64_table[((b1 & 0xF) << 2) | ((b2 >> 6) & 0x3)];
        dst[out++] = b64_table[b2 & 0x3F];
    }
    // Add padding.
    size_t rem = src_len % 3;
    if (rem == 1) { dst[out-2] = '='; dst[out-1] = '='; }
    else if (rem == 2) { dst[out-1] = '='; }
    dst[out] = '\0';
    return (int)out;
}

// b64_decode_char: return the 6-bit value for a base64 character, or -1.
static int b64_decode_char(char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

// b64_decode: decode null-terminated base64 string `src` into `dst`.
// `dst_cap` must be >= src_len*3/4.
// Returns the number of decoded bytes, or -1 on error.
static int b64_decode(const char *src, size_t src_len,
                      uint8_t *dst, size_t dst_cap)
{
    // Strip padding to find actual encoded groups.
    while (src_len > 0 && src[src_len-1] == '=') src_len--;
    size_t out = 0;
    for (size_t i = 0; i < src_len; ) {
        int v0 = b64_decode_char(src[i++]);
        int v1 = (i < src_len) ? b64_decode_char(src[i++]) : -1;
        int v2 = (i < src_len) ? b64_decode_char(src[i++]) : -1;
        int v3 = (i < src_len) ? b64_decode_char(src[i++]) : -1;
        if (v0 < 0 || v1 < 0) return -1;
        if (out >= dst_cap) return -1;
        dst[out++] = (uint8_t)((v0 << 2) | (v1 >> 4));
        if (v2 >= 0) {
            if (out >= dst_cap) return -1;
            dst[out++] = (uint8_t)((v1 << 4) | (v2 >> 2));
        }
        if (v3 >= 0) {
            if (out >= dst_cap) return -1;
            dst[out++] = (uint8_t)((v2 << 6) | v3);
        }
    }
    return (int)out;
}

// ---------------------------------------------------------------------------
// Minimal JSON helpers for the fixed pairing message schema.
// We never build a general-purpose parser — just extract named string fields
// from a well-formed JSON object produced by Go's encoding/json.
// ---------------------------------------------------------------------------

// json_find_string_field: find the value of a JSON string field by key.
// Writes the raw (unescaped) string content into `out` (NUL-terminated).
// Returns the length of the value, or -1 if not found / too long.
// NOTE: does not handle JSON escapes beyond the printable ASCII subset
// produced by encoding/json for these specific fields (instance IDs and
// base64 strings contain no characters that encoding/json would escape).
static int json_find_string_field(const char *json, size_t json_len,
                                  const char *key,
                                  char *out, size_t out_cap)
{
    // Search for "key": pattern.
    char search[256];
    int slen = 0;
    search[slen++] = '"';
    for (const char *k = key; *k; k++) {
        if (slen + 2 >= (int)sizeof(search)) return -1;
        search[slen++] = *k;
    }
    search[slen++] = '"';
    search[slen] = '\0';

    const char *p = json;
    const char *end = json + json_len;

    while (p < end) {
        // Find the key.
        const char *found = NULL;
        for (const char *q = p; q + slen <= end; q++) {
            if (memcmp(q, search, (size_t)slen) == 0) {
                found = q;
                break;
            }
        }
        if (!found) return -1;
        p = found + slen;
        // Skip whitespace and colon.
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++;
        if (p >= end || *p != ':') { p = found + 1; continue; }
        p++;
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++;
        if (p >= end || *p != '"') { p = found + 1; continue; }
        p++; // skip opening quote
        // Copy value until closing quote.
        size_t n = 0;
        while (p < end && *p != '"') {
            if (n + 1 >= out_cap) return -1;
            out[n++] = *p++;
        }
        out[n] = '\0';
        return (int)n;
    }
    return -1;
}

// ---------------------------------------------------------------------------
// send/recv helpers using the transport's send_on_stream / recv_on_stream.
// ---------------------------------------------------------------------------

static int pair_send(const pigeon_transport *t, pigeon_stream_handle *h,
                     const uint8_t *msg, size_t len)
{
    if (!t->send_on_stream) return -1;
    return t->send_on_stream(t->userdata, h, msg, len);
}

static int pair_recv(const pigeon_transport *t, pigeon_stream_handle *h,
                     uint8_t *buf, size_t buf_cap, size_t *out_len)
{
    if (!t->recv_on_stream) return -1;
    return t->recv_on_stream(t->userdata, h, buf, buf_cap, out_len);
}

// ---------------------------------------------------------------------------
// JSON message builders.
//
// Each of these builds the same JSON that Go's encoding/json produces for
// the corresponding pairingMessage struct value, so the C driver is wire-
// compatible with the Go driver.
// ---------------------------------------------------------------------------

// build_hello: {"kind":"hello","commit":"<b64>","identity_pub":"<b64>","instance_id":"<str>"}
// commit is a 32-byte SAS commitment (SHA256); eph is revealed later.
static int build_hello(const uint8_t *commit,
                       const uint8_t *identity_pub,
                       const char *instance_id,
                       uint8_t *buf, size_t buf_cap)
{
    char commit_b64[64], id_b64[64];
    if (b64_encode(commit, 32, commit_b64, sizeof(commit_b64)) < 0) return -1;
    if (b64_encode(identity_pub, 32, id_b64, sizeof(id_b64)) < 0) return -1;
    int n = snprintf((char *)buf, buf_cap,
        "{\"kind\":\"hello\",\"commit\":\"%s\",\"identity_pub\":\"%s\","
        "\"instance_id\":\"%s\"}",
        commit_b64, id_b64, instance_id);
    if (n < 0 || (size_t)n >= buf_cap) return -1;
    return n;
}

// build_welcome: {"kind":"welcome","eph_pub":"<b64>","identity_pub":"<b64>","instance_id":"<str>"}
static int build_welcome(const uint8_t *eph_pub,
                         const uint8_t *identity_pub,
                         const char *instance_id,
                         uint8_t *buf, size_t buf_cap)
{
    char eph_b64[64], id_b64[64];
    if (b64_encode(eph_pub, 32, eph_b64, sizeof(eph_b64)) < 0) return -1;
    if (b64_encode(identity_pub, 32, id_b64, sizeof(id_b64)) < 0) return -1;
    int n = snprintf((char *)buf, buf_cap,
        "{\"kind\":\"welcome\",\"eph_pub\":\"%s\",\"identity_pub\":\"%s\","
        "\"instance_id\":\"%s\"}",
        eph_b64, id_b64, instance_id);
    if (n < 0 || (size_t)n >= buf_cap) return -1;
    return n;
}

// build_reveal: {"kind":"reveal","eph_pub":"<b64>","blind":"<b64>"}
static int build_reveal(const uint8_t *eph_pub,
                        const uint8_t *blind,
                        uint8_t *buf, size_t buf_cap)
{
    char eph_b64[64], blind_b64[64];
    if (b64_encode(eph_pub, 32, eph_b64, sizeof(eph_b64)) < 0) return -1;
    if (b64_encode(blind, 32, blind_b64, sizeof(blind_b64)) < 0) return -1;
    int n = snprintf((char *)buf, buf_cap,
        "{\"kind\":\"reveal\",\"eph_pub\":\"%s\",\"blind\":\"%s\"}",
        eph_b64, blind_b64);
    if (n < 0 || (size_t)n >= buf_cap) return -1;
    return n;
}

// build_confirm: {"kind":"confirm"}
static int build_confirm(uint8_t *buf, size_t buf_cap)
{
    int n = snprintf((char *)buf, buf_cap, "{\"kind\":\"confirm\"}");
    if (n < 0 || (size_t)n >= buf_cap) return -1;
    return n;
}

// ---------------------------------------------------------------------------
// pigeon_pair_acceptor
// ---------------------------------------------------------------------------

int pigeon_pair_acceptor(
    const pigeon_transport *transport,
    const uint8_t *local_eph_priv,
    const uint8_t *local_eph_pub,
    const uint8_t *identity_pub,
    const char *instance_id,
    int (*confirm_fn)(void *userdata, const char *code),
    void *userdata,
    pigeon_pairing_record *out_record,
    char *out_code)
{
    if (!transport || !local_eph_priv || !local_eph_pub ||
        !identity_pub || !instance_id || !confirm_fn ||
        !out_record || !out_code) return -1;
    if (!transport->accept_stream || !transport->send_on_stream || !transport->recv_on_stream)
        return -1;

    uint8_t *buf = (uint8_t *)malloc(PIGEON_MAX_MSG);
    if (!buf) return -1;

    // Accept the stream that the initiator opened.
    pigeon_stream_handle *stream = NULL;
    if (transport->accept_stream(transport->userdata, &stream) != 0) { free(buf); return -1; }

    // --- Drive FSM through setup phases (no wire I/O yet) ---
    pigeon_acceptor_machine m;
    pigeon_acceptor_machine_init(&m);
    if (pigeon_pair_driver_acceptor_setup(&m) != 0) { free(buf); return -1; }

    // --- Read hello (commit only; eph revealed later) ---
    size_t got = 0;
    if (pair_recv(transport, stream, buf, PIGEON_MAX_MSG, &got) != 0) { free(buf); return -1; }
    buf[got < PIGEON_MAX_MSG ? got : PIGEON_MAX_MSG - 1] = '\0';

    char kind[32];
    if (json_find_string_field((char *)buf, got, "kind", kind, sizeof(kind)) < 0
        || strcmp(kind, "hello") != 0) { free(buf); return -1; }

    char commit_b64[64];
    if (json_find_string_field((char *)buf, got, "commit", commit_b64, sizeof(commit_b64)) < 0)
        { free(buf); return -1; }
    uint8_t peer_commit[32];
    if (b64_decode(commit_b64, strlen(commit_b64), peer_commit, 32) != 32)
        { free(buf); return -1; }

    // Extract initiator identity and instance from hello.
    uint8_t peer_id_pub[32];
    char peer_eph_id_b64[64];
    if (json_find_string_field((char *)buf, got, "identity_pub", peer_eph_id_b64, sizeof(peer_eph_id_b64)) >= 0)
        b64_decode(peer_eph_id_b64, strlen(peer_eph_id_b64), peer_id_pub, 32);
    char peer_instance[64] = "";
    json_find_string_field((char *)buf, got, "instance_id", peer_instance, sizeof(peer_instance));

    if (pigeon_pair_driver_acceptor_on_hello(&m) != 0) { free(buf); return -1; }

    // --- Send welcome (reveal acceptor eph; already bound by OOB token) ---
    int wlen = build_welcome(local_eph_pub, identity_pub, instance_id, buf, PIGEON_MAX_MSG);
    if (wlen < 0) { free(buf); return -1; }
    if (pair_send(transport, stream, buf, (size_t)wlen) != 0) { free(buf); return -1; }

    // --- Read reveal; verify it opens the hello commit ---
    got = 0;
    if (pair_recv(transport, stream, buf, PIGEON_MAX_MSG, &got) != 0) { free(buf); return -1; }
    buf[got < PIGEON_MAX_MSG ? got : PIGEON_MAX_MSG - 1] = '\0';
    if (json_find_string_field((char *)buf, got, "kind", kind, sizeof(kind)) < 0
        || strcmp(kind, "reveal") != 0) { free(buf); return -1; }

    char eph_b64[64], blind_b64[64];
    if (json_find_string_field((char *)buf, got, "eph_pub", eph_b64, sizeof(eph_b64)) < 0)
        { free(buf); return -1; }
    if (json_find_string_field((char *)buf, got, "blind", blind_b64, sizeof(blind_b64)) < 0)
        { free(buf); return -1; }
    uint8_t peer_eph_pub[32], peer_blind[32];
    if (b64_decode(eph_b64, strlen(eph_b64), peer_eph_pub, 32) != 32)
        { free(buf); return -1; }
    if (b64_decode(blind_b64, strlen(blind_b64), peer_blind, 32) != 32)
        { free(buf); return -1; }

    if (pigeon_sas_commit_verify(peer_eph_pub, peer_blind, peer_commit) != 0) {
        (void)pigeon_pair_driver_acceptor_on_commit_fail(&m);
        free(buf);
        return -1;
    }

    if (pigeon_pair_driver_acceptor_on_reveal_ok(&m) != 0) { free(buf); return -1; }
    if (pigeon_pair_driver_acceptor_after_code_derived(&m) != 0) { free(buf); return -1; }

    // --- Derive confirmation code (only after commit verified) ---
    if (pigeon_derive_confirmation_code(local_eph_pub, peer_eph_pub, out_code) != 0)
        { free(buf); return -1; }

    // --- Ask local user to confirm ---
    if (confirm_fn(userdata, out_code) != 1) { free(buf); return -1; }

    if (pigeon_pair_driver_acceptor_after_user_confirm(&m) != 0) { free(buf); return -1; }

    // --- Send confirm ---
    int clen = build_confirm(buf, PIGEON_MAX_MSG);
    if (clen < 0) { free(buf); return -1; }
    if (pair_send(transport, stream, buf, (size_t)clen) != 0) { free(buf); return -1; }

    // --- Read peer confirm ---
    got = 0;
    if (pair_recv(transport, stream, buf, PIGEON_MAX_MSG, &got) != 0) { free(buf); return -1; }
    buf[got < PIGEON_MAX_MSG ? got : PIGEON_MAX_MSG - 1] = '\0';
    if (json_find_string_field((char *)buf, got, "kind", kind, sizeof(kind)) < 0
        || strcmp(kind, "confirm") != 0) { free(buf); return -1; }

    if (pigeon_pair_driver_acceptor_on_peer_confirm(&m) != 0) { free(buf); return -1; }

    // --- Build output record ---
    memset(out_record, 0, sizeof(*out_record));
    strncpy(out_record->peer_instance_id, peer_instance, sizeof(out_record->peer_instance_id) - 1);
    // relay_url is not available to the C driver; caller fills it if needed.
    memcpy(out_record->local_private_key, local_eph_priv, 32);
    memcpy(out_record->local_public_key,  local_eph_pub,  32);
    memcpy(out_record->peer_public_key,   peer_eph_pub,   32);

    free(buf);
    return 0;
}

// ---------------------------------------------------------------------------
// pigeon_pair_initiator
// ---------------------------------------------------------------------------

int pigeon_pair_initiator(
    const pigeon_transport *transport,
    const uint8_t *local_eph_priv,
    const uint8_t *local_eph_pub,
    const uint8_t *identity_pub,
    const char *instance_id,
    const uint8_t *acc_eph_pub,
    const char *acc_instance,
    int (*confirm_fn)(void *userdata, const char *code),
    void *userdata,
    pigeon_pairing_record *out_record,
    char *out_code)
{
    if (!transport || !local_eph_priv || !local_eph_pub ||
        !identity_pub || !instance_id || !acc_eph_pub || !acc_instance ||
        !confirm_fn || !out_record || !out_code) return -1;
    if (!transport->open_stream || !transport->send_on_stream || !transport->recv_on_stream)
        return -1;

    uint8_t *buf = (uint8_t *)malloc(PIGEON_MAX_MSG);
    if (!buf) return -1;

    // Open a stream toward the acceptor.
    pigeon_stream_handle *stream = NULL;
    if (transport->open_stream(transport->userdata, &stream) != 0) { free(buf); return -1; }

    // --- Drive FSM through setup phases ---
    pigeon_initiator_machine m;
    pigeon_initiator_machine_init(&m);
    if (pigeon_pair_driver_initiator_setup(&m) != 0) { free(buf); return -1; }

    // --- Mint SAS blind + commit before revealing eph (🎯T52) ---
    uint8_t blind[32], commit[32];
    pigeon_random_bytes(blind, 32);
    if (pigeon_sas_commit(local_eph_pub, blind, commit) != 0) { free(buf); return -1; }

    if (pigeon_pair_driver_initiator_before_hello(&m) != 0) { free(buf); return -1; }

    // --- Send hello (commitment only) ---
    int hlen = build_hello(commit, identity_pub, instance_id, buf, PIGEON_MAX_MSG);
    if (hlen < 0) { free(buf); return -1; }
    if (pair_send(transport, stream, buf, (size_t)hlen) != 0) { free(buf); return -1; }

    // --- Read welcome ---
    size_t got = 0;
    if (pair_recv(transport, stream, buf, PIGEON_MAX_MSG, &got) != 0) { free(buf); return -1; }
    buf[got < PIGEON_MAX_MSG ? got : PIGEON_MAX_MSG - 1] = '\0';

    char kind[32];
    if (json_find_string_field((char *)buf, got, "kind", kind, sizeof(kind)) < 0
        || strcmp(kind, "welcome") != 0) { free(buf); return -1; }

    char eph_b64[64];
    if (json_find_string_field((char *)buf, got, "eph_pub", eph_b64, sizeof(eph_b64)) < 0)
        { free(buf); return -1; }
    uint8_t peer_eph_pub[32];
    if (b64_decode(eph_b64, strlen(eph_b64), peer_eph_pub, 32) != 32)
        { free(buf); return -1; }

    // Welcome eph must match the OOB token; otherwise a MitM substituted
    // the acceptor key. Token value is authoritative for SAS + record.
    if (memcmp(peer_eph_pub, acc_eph_pub, 32) != 0) { free(buf); return -1; }

    char peer_instance[64] = "";
    json_find_string_field((char *)buf, got, "instance_id", peer_instance, sizeof(peer_instance));

    if (pigeon_pair_driver_initiator_on_welcome(&m) != 0) { free(buf); return -1; }

    // --- Reveal eph under the prior commit ---
    int rlen = build_reveal(local_eph_pub, blind, buf, PIGEON_MAX_MSG);
    if (rlen < 0) { free(buf); return -1; }
    if (pair_send(transport, stream, buf, (size_t)rlen) != 0) { free(buf); return -1; }

    if (pigeon_pair_driver_initiator_after_reveal_sent(&m) != 0) { free(buf); return -1; }

    // --- Derive confirmation code from token-bound acceptor eph + local eph ---
    if (pigeon_derive_confirmation_code(acc_eph_pub, local_eph_pub, out_code) != 0)
        { free(buf); return -1; }

    // --- Ask local user to confirm ---
    if (confirm_fn(userdata, out_code) != 1) { free(buf); return -1; }

    if (pigeon_pair_driver_initiator_after_user_confirm(&m) != 0) { free(buf); return -1; }

    // --- Send confirm ---
    int clen = build_confirm(buf, PIGEON_MAX_MSG);
    if (clen < 0) { free(buf); return -1; }
    if (pair_send(transport, stream, buf, (size_t)clen) != 0) { free(buf); return -1; }

    // --- Read peer confirm ---
    got = 0;
    if (pair_recv(transport, stream, buf, PIGEON_MAX_MSG, &got) != 0) { free(buf); return -1; }
    buf[got < PIGEON_MAX_MSG ? got : PIGEON_MAX_MSG - 1] = '\0';
    if (json_find_string_field((char *)buf, got, "kind", kind, sizeof(kind)) < 0
        || strcmp(kind, "confirm") != 0) { free(buf); return -1; }

    if (pigeon_pair_driver_initiator_on_peer_confirm(&m) != 0) { free(buf); return -1; }

    // --- Build output record ---
    memset(out_record, 0, sizeof(*out_record));
    strncpy(out_record->peer_instance_id, peer_instance[0] ? peer_instance : acc_instance,
            sizeof(out_record->peer_instance_id) - 1);
    memcpy(out_record->local_private_key, local_eph_priv, 32);
    memcpy(out_record->local_public_key,  local_eph_pub,  32);
    memcpy(out_record->peer_public_key,   acc_eph_pub,    32);

    free(buf);
    return 0;
}

// --- Multi-client listener ---

//
// Multi-client listener (T45 remote-Listen L1). Mirrors Go's
// pigeon.Register / pigeon.Listener.Accept in api.go.
//
// Under T45 each accepted client rides its OWN end-to-end QUIC pipe:
// the backend holds one register control connection open for the
// instance's lifetime, then dials a fresh `listen` connection per
// client. The relay matches each arriving client to a parked listen
// and bridges the two connections opaquely, so there is no shared
// connection and no per-client clientTag demux.
//
// The listener does not own the per-client transports directly. It
// holds a dial-listen callback that produces a fresh bridged listen
// transport on each accept (ngtcp2 dialer in production,
// loopback dialer in tests). pigeon_listener_accept:
//
//   1. dials a listen connection and waits for the relay to bridge a
//      client onto it;
//   2. runs T32.1's pigeon_run_backend_activation on the bridged
//      primary against the registered pairing callback;
//   3. derives an AEAD channel from the resolved PairingRecord and
//      builds a pigeon_session that ADOPTS the listen transport
//      (closing it on pigeon_session_close).
//
// Memory: each accepted session owns its listen transport; the caller
// owns the session and releases it with pigeon_session_close. The
// register control transport is owned by the listener and torn down by
// pigeon_listener_close.



// --- Per-listener state ---

struct pigeon_listener {
    // Register control transport. Kept open for the instance's
    // lifetime; no traffic flows on it.
    pigeon_transport          control;
    char                      instance_id[64];

    // Listen-dialer: produces a fresh bridged listen transport on each
    // accept. owner_close / owner_free tear down the adopted transport
    // when its session closes.
    pigeon_listen_dialer      dial_listen;
    void                     *dial_userdata;
    void                    (*dial_userdata_free)(void *); // optional
    pigeon_listen_owner_fn    owner_close;
    pigeon_listen_owner_fn    owner_free;

    // Pairing callback (device-id -> PairingRecord lookup) wired in
    // at init time. Invoked synchronously from the accept path.
    pigeon_resolve_device_fn  resolve;
    void                     *resolve_userdata;

    // Datagram channel definitions copied into each accepted session.
    pigeon_dgchannel_def      datagrams[PIGEON_MAX_DATAGRAM_CHANNELS];
    size_t                    datagram_count;

    // Optional owned register-control closer. When the high-level
    // pigeon_register wires up an ngtcp2 control transport on behalf of
    // the caller, it parks a closer + free callback here so
    // pigeon_listener_close tears the control connection down. NULL
    // when the caller owns the control transport (the low-level
    // pigeon_listener_init path).
    void  (*owned_control_close)(void *t);
    void  (*owned_control_free)(void *t);
    void   *owned_control;

    bool                      closed;
};

// --- Session lifecycle ---

// Allocate and initialise a pigeon_session for an activated client.
// The session ADOPTS `transport` (a fresh listen connection) and its
// owner cookie / teardown hooks. Returns NULL on failure.
static pigeon_session *make_session(pigeon_listener *l,
                                    const pigeon_transport *transport,
                                    pigeon_stream_handle *primary,
                                    void *owner,
                                    const pigeon_pairing_record *rec,
                                    const uint8_t *nonce)
{
    pigeon_session *s = (pigeon_session *)calloc(1, sizeof(*s));
    if (!s) return NULL;

    // Derive the session AEAD channel from the resolved PairingRecord.
    // Mirrors api.go's DeriveSessionChannel on the Listener side:
    // send=backend->client, recv=client->backend. The per-session nonce
    // (from the client's auth_request) is folded into the HKDF info so
    // concurrent sessions under one record derive distinct keys (🎯T44.1):
    // info = direction-label || nonce.
    uint8_t send_info[sizeof("backend->client") - 1 + PIGEON_AUTH_NONCE_LEN];
    uint8_t recv_info[sizeof("client->backend") - 1 + PIGEON_AUTH_NONCE_LEN];
    memcpy(send_info, "backend->client", sizeof("backend->client") - 1);
    memcpy(send_info + sizeof("backend->client") - 1, nonce, PIGEON_AUTH_NONCE_LEN);
    memcpy(recv_info, "client->backend", sizeof("client->backend") - 1);
    memcpy(recv_info + sizeof("client->backend") - 1, nonce, PIGEON_AUTH_NONCE_LEN);
    uint8_t send_key[32], recv_key[32];
    if (pigeon_derive_session_key(rec->local_private_key,
                                  rec->peer_public_key,
                                  send_info, sizeof(send_info),
                                  send_key) != 0) {
        free(s);
        return NULL;
    }
    if (pigeon_derive_session_key(rec->local_private_key,
                                  rec->peer_public_key,
                                  recv_info, sizeof(recv_info),
                                  recv_key) != 0) {
        free(s);
        return NULL;
    }
    pigeon_channel ch;
    pigeon_channel_init(&ch, send_key, recv_key, PIGEON_MODE_STRICT);

    if (pigeon_session_init(s, transport, &ch,
                            l->datagrams, l->datagram_count) != 0) {
        free(s);
        return NULL;
    }
    s->primary      = primary;
    s->owner        = owner;
    s->owner_close  = l->owner_close;
    s->owner_free   = l->owner_free;
    return s;
}

// --- Public API ---

int pigeon_listener_init(pigeon_listener **out,
                         const pigeon_transport *control,
                         const char *instance_id,
                         pigeon_listen_dialer dial_listen,
                         void *dial_userdata,
                         pigeon_listen_owner_fn owner_close,
                         pigeon_listen_owner_fn owner_free,
                         pigeon_resolve_device_fn pairing,
                         void *pairing_userdata,
                         const pigeon_dgchannel_def *datagrams,
                         size_t datagram_count)
{
    if (!out || !control || !dial_listen || !pairing) return -1;
    if (datagram_count > PIGEON_MAX_DATAGRAM_CHANNELS) return -1;

    pigeon_listener *l = (pigeon_listener *)calloc(1, sizeof(*l));
    if (!l) return -1;

    l->control          = *control;
    l->dial_listen      = dial_listen;
    l->dial_userdata    = dial_userdata;
    l->owner_close      = owner_close;
    l->owner_free       = owner_free;
    l->resolve          = pairing;
    l->resolve_userdata = pairing_userdata;
    if (instance_id) {
        size_t n = strlen(instance_id);
        if (n >= sizeof(l->instance_id)) n = sizeof(l->instance_id) - 1;
        memcpy(l->instance_id, instance_id, n);
        l->instance_id[n] = '\0';
    }

    // Validate + copy datagram channels with the same rules as
    // pigeon_session_init: no duplicate ids, no id==0, names bounded.
    for (size_t i = 0; i < datagram_count; i++) {
        if (datagrams[i].channel_id == 0) { free(l); return -1; }
        size_t nl = strlen(datagrams[i].name);
        if (nl == 0 || nl >= PIGEON_MAX_NAME_LEN) { free(l); return -1; }
        for (size_t j = 0; j < i; j++) {
            if (datagrams[j].channel_id == datagrams[i].channel_id) {
                free(l); return -1;
            }
        }
        l->datagrams[i] = datagrams[i];
    }
    l->datagram_count = datagram_count;

    *out = l;
    return 0;
}

const char *pigeon_listener_instance_id(const pigeon_listener *l)
{
    if (!l) return NULL;
    return l->instance_id;
}

int pigeon_listener_accept(pigeon_listener *l, pigeon_session **out_session)
{
    if (!l || !out_session) return -1;
    if (l->closed) return -1;

    *out_session = NULL;

    // 1. Dial a fresh listen connection and wait for the relay to
    //    bridge a client onto it.
    pigeon_transport      tr;
    pigeon_stream_handle *primary = NULL;
    void                 *owner   = NULL;
    if (l->dial_listen(l->dial_userdata, &tr, &primary, &owner) != 0) {
        return -1;
    }

    // 2. Run the activation handshake on the bridged primary against
    //    the listener's resolver. The client's auth_request is the
    //    first message on the bridged pipe, so it doubles as the
    //    "a client really matched" gate.
    pigeon_backend_machine machine;
    char     device_id[PIGEON_AUTH_MAX_DEVICE_ID + 1] = {0};
    pigeon_pairing_record  record;
    uint8_t  session_nonce[PIGEON_AUTH_NONCE_LEN];
    int rc = pigeon_run_backend_activation(&tr, primary,
                                           l->resolve,
                                           l->resolve_userdata,
                                           &machine,
                                           device_id, sizeof(device_id),
                                           &record,
                                           session_nonce,
                                           /*out_route=*/NULL, 0);
    if (rc != 0) {
        // -1 (wire failure) or 1 (decoded but rejected): tear down the
        // listen connection. Matches the Go-side behaviour: rejected
        // clients don't materialise a Session.
        if (l->owner_close && owner) l->owner_close(owner);
        if (l->owner_free  && owner) l->owner_free(owner);
        return -1;
    }

    // 3. Build the session, deriving its AEAD channel and adopting the
    //    listen transport (and its owner cookie).
    pigeon_session *sess = make_session(l, &tr, primary, owner, &record, session_nonce);
    if (!sess) {
        if (l->owner_close && owner) l->owner_close(owner);
        if (l->owner_free  && owner) l->owner_free(owner);
        return -1;
    }

    *out_session = sess;
    return 0;
}

void pigeon_listener_close(pigeon_listener *l)
{
    if (!l) return;
    l->closed = true;
    if (l->owned_control != NULL) {
        if (l->owned_control_close != NULL) {
            l->owned_control_close(l->owned_control);
        }
        if (l->owned_control_free != NULL) {
            l->owned_control_free(l->owned_control);
        }
        l->owned_control = NULL;
    }
    if (l->dial_userdata_free != NULL && l->dial_userdata != NULL) {
        l->dial_userdata_free(l->dial_userdata);
        l->dial_userdata = NULL;
    }
    free(l);
}

// Internal hook for pigeon_register (and any other control-transport-
// owning wrapper) to park the register control transport so
// pigeon_listener_close tears it down. Not declared in the public
// header — wrappers in this library forward-declare it.
void pigeon_listener_set_owned_control(
        pigeon_listener *l,
        void *transport,
        void (*close_fn)(void *),
        void (*free_fn)(void *))
{
    if (!l) return;
    l->owned_control       = transport;
    l->owned_control_close = close_fn;
    l->owned_control_free  = free_fn;
}

// Internal hook: park a free callback for the listen-dialer's userdata
// so pigeon_listener_close releases it. Not in the public header.
void pigeon_listener_set_dial_userdata_free(
        pigeon_listener *l,
        void (*free_fn)(void *))
{
    if (!l) return;
    l->dial_userdata_free = free_fn;
}

// --- Session-level: accept a peer-opened sub-stream by name ---
//
// Each session owns its own QUIC pipe, so this accepts directly from
// the session's transport. Streams whose name doesn't match are
// buffered into the session's incoming queue for a later matching call.

int pigeon_session_accept_incoming_stream(pigeon_session *s,
                                          const char *name,
                                          pigeon_stream *out_stream)
{
    if (!s || !name || !out_stream) return -1;

    // First, drain any previously-buffered sub-stream that matches.
    for (size_t i = 0; i < PIGEON_SESSION_MAX_INCOMING; i++) {
        if (s->incoming[i].in_use
                && strcmp(s->incoming[i].name, name) == 0) {
            out_stream->session = s;
            out_stream->handle  = s->incoming[i].handle;
            size_t nl = strlen(name);
            if (nl >= PIGEON_MAX_NAME_LEN) nl = PIGEON_MAX_NAME_LEN - 1;
            memcpy(out_stream->name, name, nl);
            out_stream->name[nl] = '\0';
            s->incoming[i].in_use = false;
            s->incoming[i].handle = NULL;
            return pigeon_stream_bind_aead(out_stream);
        }
    }

    if (!s->transport.accept_stream || !s->transport.recv_on_stream) {
        return -1;
    }

    // Pull streams off this session's transport until the requested
    // name arrives. Non-matching streams are buffered.
    for (;;) {
        pigeon_stream_handle *handle = NULL;
        if (s->transport.accept_stream(s->transport.userdata, &handle) != 0) {
            return -1;
        }
        uint8_t hdr[PIGEON_MAX_STREAM_HEADER];
        size_t  hdr_len = 0;
        if (s->transport.recv_on_stream(s->transport.userdata, handle,
                                        hdr, sizeof(hdr), &hdr_len) != 0) {
            if (s->transport.close_stream) {
                s->transport.close_stream(s->transport.userdata, handle);
            }
            continue;
        }
        char   sname[PIGEON_MAX_NAME_LEN] = {0};
        size_t sname_len = 0;
        if (pigeon_wire_stream_header_decode(hdr, hdr_len,
                                             sname, sizeof(sname),
                                             &sname_len) < 0) {
            if (s->transport.close_stream) {
                s->transport.close_stream(s->transport.userdata, handle);
            }
            continue;
        }
        if (strcmp(sname, name) == 0) {
            out_stream->session = s;
            out_stream->handle  = handle;
            memcpy(out_stream->name, sname, sname_len);
            out_stream->name[sname_len] = '\0';
            return pigeon_stream_bind_aead(out_stream);
        }
        // Different name: buffer it for a later matching call.
        bool buffered = false;
        for (size_t i = 0; i < PIGEON_SESSION_MAX_INCOMING; i++) {
            if (!s->incoming[i].in_use) {
                s->incoming[i].in_use = true;
                s->incoming[i].handle = handle;
                memcpy(s->incoming[i].name, sname, sname_len);
                s->incoming[i].name[sname_len] = '\0';
                buffered = true;
                break;
            }
        }
        if (!buffered) {
            // Queue full: drop the stream so the peer doesn't wedge.
            if (s->transport.close_stream) {
                s->transport.close_stream(s->transport.userdata, handle);
            }
        }
    }
}

// --- In-process loopback transport ---


#include "loopback.h"


#define LOOP_MAX_STREAMS 32
#define LOOP_MAX_PENDING 64

typedef struct loop_stream {
    int id;
    uint8_t *msgs[LOOP_MAX_PENDING]; // heap-allocated, sized PIGEON_MAX_MSG
    size_t   msg_lens[LOOP_MAX_PENDING];
    int      msg_head, msg_tail, msg_count;
    bool     in_use;
    bool     accepted;
    bool     write_closed; // peer saw STREAM FIN
    bool     reset;        // peer saw RESET_STREAM
} loop_stream;

struct pigeon_loopback_endpoint {
    loop_stream  streams[LOOP_MAX_STREAMS];

    // Inbound datagram ringbuffer.
    uint8_t *dgrams[LOOP_MAX_PENDING];   // heap-allocated, sized PIGEON_MAX_MSG + 64
    size_t   dgram_lens[LOOP_MAX_PENDING];
    int      dgram_head, dgram_tail, dgram_count;

    // Stream IDs awaiting accept.
    int accept_queue[LOOP_MAX_STREAMS];
    int accept_head, accept_tail, accept_count;

    struct pigeon_loopback_endpoint *peer;
};

static void free_stream(loop_stream *s)
{
    for (int i = 0; i < LOOP_MAX_PENDING; i++) {
        free(s->msgs[i]);
        s->msgs[i] = NULL;
    }
}

static loop_stream *lb_alloc_stream(pigeon_loopback_endpoint *e)
{
    for (int i = 0; i < LOOP_MAX_STREAMS; i++) {
        if (!e->streams[i].in_use) {
            free_stream(&e->streams[i]);
            memset(&e->streams[i], 0, sizeof(e->streams[i]));
            e->streams[i].in_use = true;
            e->streams[i].id = i;
            return &e->streams[i];
        }
    }
    return NULL;
}

static int lb_open_stream(void *ud, pigeon_stream_handle **out)
{
    pigeon_loopback_endpoint *e = (pigeon_loopback_endpoint *)ud;
    loop_stream *me = lb_alloc_stream(e);
    if (!me) return -1;
    pigeon_loopback_endpoint *p = e->peer;
    if (!p) return -1;
    if (p->streams[me->id].in_use) return -1;
    free_stream(&p->streams[me->id]);
    memset(&p->streams[me->id], 0, sizeof(p->streams[me->id]));
    p->streams[me->id].in_use = true;
    p->streams[me->id].id = me->id;
    p->accept_queue[p->accept_tail] = me->id;
    p->accept_tail = (p->accept_tail + 1) % LOOP_MAX_STREAMS;
    p->accept_count++;
    *out = (pigeon_stream_handle *)me;
    return 0;
}

static int lb_accept_stream(void *ud, pigeon_stream_handle **out)
{
    pigeon_loopback_endpoint *e = (pigeon_loopback_endpoint *)ud;
    if (e->accept_count == 0) return -1;
    int id = e->accept_queue[e->accept_head];
    e->accept_head = (e->accept_head + 1) % LOOP_MAX_STREAMS;
    e->accept_count--;
    if (id < 0 || id >= LOOP_MAX_STREAMS) return -1;
    if (!e->streams[id].in_use) return -1;
    e->streams[id].accepted = true;
    *out = (pigeon_stream_handle *)&e->streams[id];
    return 0;
}

static int lb_send_on_stream(void *ud, pigeon_stream_handle *h,
                             const uint8_t *data, size_t len)
{
    pigeon_loopback_endpoint *e = (pigeon_loopback_endpoint *)ud;
    loop_stream *me = (loop_stream *)h;
    if (!me || !me->in_use) return -1;
    if (!e->peer) return -1;
    loop_stream *peer = &e->peer->streams[me->id];
    if (!peer->in_use) return -1;
    if (me->write_closed || me->reset || peer->reset) return -1;
    if (peer->msg_count >= LOOP_MAX_PENDING) return -1;
    if (len > PIGEON_MAX_MSG) return -1;
    if (!peer->msgs[peer->msg_tail]) {
        peer->msgs[peer->msg_tail] = (uint8_t *)malloc(PIGEON_MAX_MSG);
        if (!peer->msgs[peer->msg_tail]) return -1;
    }
    memcpy(peer->msgs[peer->msg_tail], data, len);
    peer->msg_lens[peer->msg_tail] = len;
    peer->msg_tail = (peer->msg_tail + 1) % LOOP_MAX_PENDING;
    peer->msg_count++;
    return 0;
}

static int lb_recv_on_stream(void *ud, pigeon_stream_handle *h,
                             uint8_t *buf, size_t buf_len, size_t *out_len)
{
    (void)ud;
    loop_stream *me = (loop_stream *)h;
    if (!me || !me->in_use) return -1;
    if (me->reset) return -1;
    if (me->msg_count == 0) return -1;
    size_t n = me->msg_lens[me->msg_head];
    if (n > buf_len) return -1;
    memcpy(buf, me->msgs[me->msg_head], n);
    me->msg_head = (me->msg_head + 1) % LOOP_MAX_PENDING;
    me->msg_count--;
    *out_len = n;
    return 0;
}

static int lb_close_stream(void *ud, pigeon_stream_handle *h)
{
    pigeon_loopback_endpoint *e = (pigeon_loopback_endpoint *)ud;
    loop_stream *me = (loop_stream *)h;
    if (!me || !me->in_use) return -1;
    me->write_closed = true;
    if (e && e->peer && me->id >= 0 && me->id < LOOP_MAX_STREAMS) {
        e->peer->streams[me->id].write_closed = true;
    }
    return 0;
}

static int lb_reset_stream(void *ud, pigeon_stream_handle *h)
{
    pigeon_loopback_endpoint *e = (pigeon_loopback_endpoint *)ud;
    loop_stream *me = (loop_stream *)h;
    if (!me || !me->in_use) return -1;
    me->reset = true;
    if (e && e->peer && me->id >= 0 && me->id < LOOP_MAX_STREAMS) {
        loop_stream *peer = &e->peer->streams[me->id];
        peer->reset = true;
        free_stream(peer);
        peer->msg_head = peer->msg_tail = peer->msg_count = 0;
    }
    return 0;
}

static int lb_send_datagram(void *ud, const uint8_t *data, size_t len)
{
    pigeon_loopback_endpoint *e = (pigeon_loopback_endpoint *)ud;
    if (!e->peer) return -1;
    pigeon_loopback_endpoint *p = e->peer;
    if (p->dgram_count >= LOOP_MAX_PENDING) return -1;
    if (len > PIGEON_MAX_MSG + 64) return -1;
    if (!p->dgrams[p->dgram_tail]) {
        p->dgrams[p->dgram_tail] = (uint8_t *)malloc(PIGEON_MAX_MSG + 64);
        if (!p->dgrams[p->dgram_tail]) return -1;
    }
    memcpy(p->dgrams[p->dgram_tail], data, len);
    p->dgram_lens[p->dgram_tail] = len;
    p->dgram_tail = (p->dgram_tail + 1) % LOOP_MAX_PENDING;
    p->dgram_count++;
    return 0;
}

static int lb_recv_datagram(void *ud, uint8_t *buf, size_t buf_len, size_t *out_len)
{
    pigeon_loopback_endpoint *e = (pigeon_loopback_endpoint *)ud;
    if (e->dgram_count == 0) return -1;
    size_t n = e->dgram_lens[e->dgram_head];
    if (n > buf_len) return -1;
    memcpy(buf, e->dgrams[e->dgram_head], n);
    e->dgram_head = (e->dgram_head + 1) % LOOP_MAX_PENDING;
    e->dgram_count--;
    *out_len = n;
    return 0;
}

pigeon_loopback_endpoint *pigeon_loopback_new(void)
{
    return (pigeon_loopback_endpoint *)calloc(1, sizeof(pigeon_loopback_endpoint));
}

void pigeon_loopback_pair(pigeon_loopback_endpoint *a,
                          pigeon_loopback_endpoint *b)
{
    if (a) a->peer = b;
    if (b) b->peer = a;
}

void pigeon_loopback_fill_transport(pigeon_transport *t,
                                    pigeon_loopback_endpoint *e)
{
    memset(t, 0, sizeof(*t));
    t->userdata        = e;
    t->open_stream     = lb_open_stream;
    t->accept_stream   = lb_accept_stream;
    t->send_on_stream  = lb_send_on_stream;
    t->recv_on_stream  = lb_recv_on_stream;
    t->close_stream    = lb_close_stream;
    t->reset_stream    = lb_reset_stream;
    t->send_datagram   = lb_send_datagram;
    t->recv_datagram   = lb_recv_datagram;
}

int pigeon_loopback_accept_with_header(pigeon_loopback_endpoint *e,
                                       pigeon_stream_handle **out_handle,
                                       uint8_t *hdr, size_t hdr_len,
                                       size_t *hdr_out_len)
{
    pigeon_stream_handle *h = NULL;
    if (lb_accept_stream(e, &h) != 0) return -1;
    size_t n = 0;
    if (lb_recv_on_stream(e, h, hdr, hdr_len, &n) != 0) return -1;
    *out_handle = h;
    if (hdr_out_len) *hdr_out_len = n;
    return 0;
}

void pigeon_loopback_free(pigeon_loopback_endpoint *e)
{
    if (!e) return;
    for (int i = 0; i < LOOP_MAX_STREAMS; i++) {
        free_stream(&e->streams[i]);
    }
    for (int i = 0; i < LOOP_MAX_PENDING; i++) {
        free(e->dgrams[i]);
    }
    free(e);
}
