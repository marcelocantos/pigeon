// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Pigeon C client library — amalgamated source.
// Compile with -DPIGEON_CRYPTO_LIBSODIUM and link -lsodium.

#include "pigeon.h"
#include <string.h>

// --- Generated pairing-ceremony state machine ---




void pigeon_responder_machine_init(pigeon_responder_machine *m)
{
	memset(m, 0, sizeof(*m));
	m->state = PIGEON_RESPONDER_IDLE;
	m->responder_token_psk = "none";
	m->responder_psk_consumed = "false";
	m->responder_peer_static = "none";
	m->responder_peer_eph = "none";
	m->responder_secret = "none";
	m->responder_verdict = "none";
	m->responder_peer_verdict = "none";
}

int pigeon_responder_handle_message(pigeon_responder_machine *m, pairing_ceremony_msg_type msg)
{
	if (m->state == PIGEON_RESPONDER_WAITING_FOR_MESSAGE1 && msg == PIGEON_PAIRINGCEREMONY_MSG_MESSAGE1) {
		if (m->actions[PIGEON_PAIRINGCEREMONY_ACTION_WRITE_MESSAGE2]) {
			int err = m->actions[PIGEON_PAIRINGCEREMONY_ACTION_WRITE_MESSAGE2](m->userdata);
			if (err) return -err;
		}
		// responder_peer_static: recv_msg.static (set by action)
		// responder_peer_eph: recv_msg.eph (set by action)
		m->responder_secret = "pairing_secret";
		if (m->on_change) m->on_change("responder_secret", m->userdata);
		m->state = PIGEON_RESPONDER_AWAITING_CONFIRM;
		return 1;
	}
	if (m->state == PIGEON_RESPONDER_AWAITING_CONFIRM && msg == PIGEON_PAIRINGCEREMONY_MSG_CONFIRM) {
		if (m->actions[PIGEON_PAIRINGCEREMONY_ACTION_VERIFY_CONFIRM]) {
			int err = m->actions[PIGEON_PAIRINGCEREMONY_ACTION_VERIFY_CONFIRM](m->userdata);
			if (err) return -err;
		}
		m->responder_psk_consumed = "true";
		if (m->on_change) m->on_change("responder_psk_consumed", m->userdata);
		// responder_code: DeriveCode(HandshakeHash(responder_peer_static, responder_peer_eph, responder_static_pub, "responder_eph", responder_token_psk)) (set by action)
		m->state = PIGEON_RESPONDER_AWAITING_USER_VERDICT;
		return 1;
	}
	if (m->state == PIGEON_RESPONDER_AWAITING_PEER_VERDICT && msg == PIGEON_PAIRINGCEREMONY_MSG_ACCEPT_TO_RESPONDER) {
		if (m->actions[PIGEON_PAIRINGCEREMONY_ACTION_STORE_RECORD]) {
			int err = m->actions[PIGEON_PAIRINGCEREMONY_ACTION_STORE_RECORD](m->userdata);
			if (err) return -err;
		}
		m->responder_peer_verdict = "accept";
		if (m->on_change) m->on_change("responder_peer_verdict", m->userdata);
		m->state = PIGEON_RESPONDER_PAIRED;
		return 1;
	}
	if (m->state == PIGEON_RESPONDER_AWAITING_PEER_VERDICT && msg == PIGEON_PAIRINGCEREMONY_MSG_REJECT_TO_RESPONDER) {
		m->responder_peer_verdict = "reject";
		if (m->on_change) m->on_change("responder_peer_verdict", m->userdata);
		m->state = PIGEON_RESPONDER_REJECTED;
		return 1;
	}
	return 0;
}

int pigeon_responder_step(pigeon_responder_machine *m, pairing_ceremony_event_id event)
{
	if (m->state == PIGEON_RESPONDER_IDLE && event == PIGEON_PAIRINGCEREMONY_EVENT_PAIR_BEGIN) {
		if (m->actions[PIGEON_PAIRINGCEREMONY_ACTION_REGISTER_RELAY]) {
			int err = m->actions[PIGEON_PAIRINGCEREMONY_ACTION_REGISTER_RELAY](m->userdata);
			if (err) return -err;
		}
		m->state = PIGEON_RESPONDER_REGISTERING_RELAY;
		return 1;
	}
	if (m->state == PIGEON_RESPONDER_REGISTERING_RELAY && event == PIGEON_PAIRINGCEREMONY_EVENT_RELAY_REGISTERED) {
		if (m->actions[PIGEON_PAIRINGCEREMONY_ACTION_MINT_TOKEN]) {
			int err = m->actions[PIGEON_PAIRINGCEREMONY_ACTION_MINT_TOKEN](m->userdata);
			if (err) return -err;
		}
		m->responder_token_psk = "psk";
		if (m->on_change) m->on_change("responder_token_psk", m->userdata);
		m->state = PIGEON_RESPONDER_WAITING_FOR_MESSAGE1;
		return 1;
	}
	if (m->state == PIGEON_RESPONDER_AWAITING_USER_VERDICT && event == PIGEON_PAIRINGCEREMONY_EVENT_USER_ACCEPT) {
		m->responder_verdict = "accept";
		if (m->on_change) m->on_change("responder_verdict", m->userdata);
		m->state = PIGEON_RESPONDER_AWAITING_PEER_VERDICT;
		return 1;
	}
	if (m->state == PIGEON_RESPONDER_AWAITING_USER_VERDICT && event == PIGEON_PAIRINGCEREMONY_EVENT_USER_REJECT) {
		m->responder_verdict = "reject";
		if (m->on_change) m->on_change("responder_verdict", m->userdata);
		m->state = PIGEON_RESPONDER_REJECTED;
		return 1;
	}
	if (m->state == PIGEON_RESPONDER_REGISTERING_RELAY && event == PIGEON_PAIRINGCEREMONY_EVENT_ABORT) {
		m->state = PIGEON_RESPONDER_ABORTED;
		return 1;
	}
	if (m->state == PIGEON_RESPONDER_WAITING_FOR_MESSAGE1 && event == PIGEON_PAIRINGCEREMONY_EVENT_ABORT) {
		m->state = PIGEON_RESPONDER_ABORTED;
		return 1;
	}
	if (m->state == PIGEON_RESPONDER_AWAITING_CONFIRM && event == PIGEON_PAIRINGCEREMONY_EVENT_ABORT) {
		m->state = PIGEON_RESPONDER_ABORTED;
		return 1;
	}
	if (m->state == PIGEON_RESPONDER_AWAITING_USER_VERDICT && event == PIGEON_PAIRINGCEREMONY_EVENT_ABORT) {
		m->state = PIGEON_RESPONDER_ABORTED;
		return 1;
	}
	if (m->state == PIGEON_RESPONDER_AWAITING_PEER_VERDICT && event == PIGEON_PAIRINGCEREMONY_EVENT_ABORT) {
		m->state = PIGEON_RESPONDER_ABORTED;
		return 1;
	}
	return 0;
}

void pigeon_initiator_machine_init(pigeon_initiator_machine *m)
{
	memset(m, 0, sizeof(*m));
	m->state = PIGEON_INITIATOR_IDLE;
	m->initiator_token_static = "none";
	m->initiator_token_psk = "none";
	m->initiator_peer_eph = "none";
	m->initiator_secret = "none";
	m->initiator_verdict = "none";
	m->initiator_peer_verdict = "none";
}

int pigeon_initiator_handle_message(pigeon_initiator_machine *m, pairing_ceremony_msg_type msg)
{
	if (m->state == PIGEON_INITIATOR_AWAITING_MESSAGE2 && msg == PIGEON_PAIRINGCEREMONY_MSG_MESSAGE2) {
		if (m->actions[PIGEON_PAIRINGCEREMONY_ACTION_READ_MESSAGE2]) {
			int err = m->actions[PIGEON_PAIRINGCEREMONY_ACTION_READ_MESSAGE2](m->userdata);
			if (err) return -err;
		}
		// initiator_peer_eph: recv_msg.eph (set by action)
		// initiator_secret: recv_msg.secret (set by action)
		// initiator_code: DeriveCode(HandshakeHash(initiator_static_pub, "initiator_eph", initiator_token_static, recv_msg.eph, initiator_token_psk)) (set by action)
		m->state = PIGEON_INITIATOR_AWAITING_USER_VERDICT;
		return 1;
	}
	if (m->state == PIGEON_INITIATOR_AWAITING_PEER_VERDICT && msg == PIGEON_PAIRINGCEREMONY_MSG_ACCEPT_TO_INITIATOR) {
		if (m->actions[PIGEON_PAIRINGCEREMONY_ACTION_STORE_RECORD]) {
			int err = m->actions[PIGEON_PAIRINGCEREMONY_ACTION_STORE_RECORD](m->userdata);
			if (err) return -err;
		}
		m->initiator_peer_verdict = "accept";
		if (m->on_change) m->on_change("initiator_peer_verdict", m->userdata);
		m->state = PIGEON_INITIATOR_PAIRED;
		return 1;
	}
	if (m->state == PIGEON_INITIATOR_AWAITING_PEER_VERDICT && msg == PIGEON_PAIRINGCEREMONY_MSG_REJECT_TO_INITIATOR) {
		m->initiator_peer_verdict = "reject";
		if (m->on_change) m->on_change("initiator_peer_verdict", m->userdata);
		m->state = PIGEON_INITIATOR_REJECTED;
		return 1;
	}
	return 0;
}

int pigeon_initiator_step(pigeon_initiator_machine *m, pairing_ceremony_event_id event)
{
	if (m->state == PIGEON_INITIATOR_IDLE && event == PIGEON_PAIRINGCEREMONY_EVENT_TOKEN_ACCEPTED) {
		if (m->actions[PIGEON_PAIRINGCEREMONY_ACTION_DECODE_TOKEN]) {
			int err = m->actions[PIGEON_PAIRINGCEREMONY_ACTION_DECODE_TOKEN](m->userdata);
			if (err) return -err;
		}
		m->initiator_token_static = "responder_static";
		if (m->on_change) m->on_change("initiator_token_static", m->userdata);
		m->initiator_token_psk = "psk";
		if (m->on_change) m->on_change("initiator_token_psk", m->userdata);
		m->state = PIGEON_INITIATOR_CONNECTING_RELAY;
		return 1;
	}
	if (m->state == PIGEON_INITIATOR_IDLE && event == PIGEON_PAIRINGCEREMONY_EVENT_ABORT) {
		m->state = PIGEON_INITIATOR_ABORTED;
		return 1;
	}
	if (m->state == PIGEON_INITIATOR_CONNECTING_RELAY && event == PIGEON_PAIRINGCEREMONY_EVENT_RELAY_CONNECTED) {
		if (m->actions[PIGEON_PAIRINGCEREMONY_ACTION_WRITE_MESSAGE1]) {
			int err = m->actions[PIGEON_PAIRINGCEREMONY_ACTION_WRITE_MESSAGE1](m->userdata);
			if (err) return -err;
		}
		m->state = PIGEON_INITIATOR_AWAITING_MESSAGE2;
		return 1;
	}
	if (m->state == PIGEON_INITIATOR_AWAITING_USER_VERDICT && event == PIGEON_PAIRINGCEREMONY_EVENT_USER_ACCEPT) {
		m->initiator_verdict = "accept";
		if (m->on_change) m->on_change("initiator_verdict", m->userdata);
		m->state = PIGEON_INITIATOR_AWAITING_PEER_VERDICT;
		return 1;
	}
	if (m->state == PIGEON_INITIATOR_AWAITING_USER_VERDICT && event == PIGEON_PAIRINGCEREMONY_EVENT_USER_REJECT) {
		m->initiator_verdict = "reject";
		if (m->on_change) m->on_change("initiator_verdict", m->userdata);
		m->state = PIGEON_INITIATOR_REJECTED;
		return 1;
	}
	if (m->state == PIGEON_INITIATOR_CONNECTING_RELAY && event == PIGEON_PAIRINGCEREMONY_EVENT_ABORT) {
		m->state = PIGEON_INITIATOR_ABORTED;
		return 1;
	}
	if (m->state == PIGEON_INITIATOR_AWAITING_MESSAGE2 && event == PIGEON_PAIRINGCEREMONY_EVENT_ABORT) {
		m->state = PIGEON_INITIATOR_ABORTED;
		return 1;
	}
	if (m->state == PIGEON_INITIATOR_AWAITING_USER_VERDICT && event == PIGEON_PAIRINGCEREMONY_EVENT_ABORT) {
		m->state = PIGEON_INITIATOR_ABORTED;
		return 1;
	}
	if (m->state == PIGEON_INITIATOR_AWAITING_PEER_VERDICT && event == PIGEON_PAIRINGCEREMONY_EVENT_ABORT) {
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
// pigeon_v1_pairing_record. session_gen.h gives us the SessionMachine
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

// --- Protocol v1 internals (from v1_internal.h) ---


// Protocol v1 crypto that the not-yet-migrated v1 code still needs:
// the AES-256-GCM channel, the X25519+HKDF session-key derivation, and
// the legacy single-stream pigeon_ctx API.
//
// INTERNAL. These entry points take raw 32-byte keys, so they are not
// in c/include, dist/pigeon.h or Sources/CPigeon/include (🎯T73
// decision 7). The amalgamation inlines this header into dist/pigeon.c.
// Their remaining callers, and the targets that delete them:
//
//   * v1 activation key derivation (pigeon_connect_on_transport,
//     pigeon_v1_accept_on_transport in c/src/listener.c, cwire
//     activation)                                  -> 🎯T73.4
//   * the Go Session's per-stream AEAD (cwire.Channel, api.go) -> 🎯T73.6
//   * the Kotlin Channel (c/jni channel*)          -> 🎯T73.8
//   * c/test/test_pigeon.c v1 unit tests and vectors
//
// It names transport and keypair types defined in pigeon.h, so include
// it after pigeon.h (or dist/pigeon.h).

#ifndef PIGEON_V1_INTERNAL_H
#define PIGEON_V1_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    PIGEON_MODE_STRICT = 0,   // streams: reject gaps
    PIGEON_MODE_DATAGRAMS = 1 // datagrams: allow gaps, reject replays
} pigeon_channel_mode;

// A v1 AES-256-GCM channel: [8-byte LE seq][ciphertext + tag].
typedef struct {
    uint8_t send_key[32];
    uint8_t recv_key[32];
    uint64_t send_seq;
    uint64_t recv_seq;
    pigeon_channel_mode mode;
    bool established; // true after pigeon_channel_init / _init_symmetric
} pigeon_channel;

// Derive a 32-byte session key from local private key + peer public key.
// info/info_len provide HKDF context. Output written to out_key (32 bytes).
int pigeon_derive_session_key(const uint8_t *private_key,
                              const uint8_t *peer_public_key,
                              const uint8_t *info, size_t info_len,
                              uint8_t *out_key);

// HKDF-SHA256 diversify: out_key = HKDF(base_key, info). info_len <= 255.
int pigeon_diversify_key(const uint8_t *base_key,
                         const uint8_t *info, size_t info_len,
                         uint8_t *out_key);

// Initialise a channel with separate send/recv keys.
void pigeon_channel_init(pigeon_channel *ch,
                         const uint8_t *send_key,
                         const uint8_t *recv_key,
                         pigeon_channel_mode mode);

// Initialise a symmetric channel (both directions from one master key).
// is_server flips the send/recv direction labels.
int pigeon_channel_init_symmetric(pigeon_channel *ch,
                                  const uint8_t *master_key,
                                  bool is_server);

// Encrypt plaintext. Writes [8-byte seq LE][ciphertext+tag] to out.
// Returns total output length, or -1 on error.
int pigeon_channel_encrypt(pigeon_channel *ch,
                           const uint8_t *plaintext, size_t plaintext_len,
                           uint8_t *out, size_t out_len);

// Decrypt [8-byte seq LE][ciphertext+tag]. Writes plaintext to out.
// Returns plaintext length, or -1 on error.
int pigeon_channel_decrypt(pigeon_channel *ch,
                           const uint8_t *data, size_t data_len,
                           uint8_t *out, size_t out_len);

// --- Legacy single-stream context (v0.16 era) ---

typedef struct {
    pigeon_keypair keypair;
    uint8_t peer_pubkey[32];
    pigeon_channel stream_channel;
    pigeon_channel datagram_channel;
    uint8_t hkdf_scratch[96];
    pigeon_v1_pairing_record record;
    pigeon_transport transport;
    uint8_t read_buf[PIGEON_MAX_MSG];
    uint8_t write_buf[PIGEON_MAX_MSG];
} pigeon_ctx;

void pigeon_init(pigeon_ctx *ctx, const pigeon_transport *transport);
int pigeon_send(pigeon_ctx *ctx, const uint8_t *data, size_t len);
int pigeon_recv(pigeon_ctx *ctx, uint8_t *out, size_t out_len);
int pigeon_send_datagram(pigeon_ctx *ctx, const uint8_t *data, size_t len);
int pigeon_recv_datagram(pigeon_ctx *ctx, uint8_t *out, size_t out_len);

// v1 datagram framing: AEAD([varint channel-id][payload]).
int pigeon_encode_datagram(pigeon_channel *ch,
                           uint64_t channel_id,
                           const uint8_t *payload, size_t payload_len,
                           uint8_t *out, size_t out_len);
int pigeon_decode_datagram(pigeon_channel *ch,
                           const uint8_t *wire, size_t wire_len,
                           uint64_t *channel_id,
                           uint8_t *payload_buf, size_t payload_buf_len);

// --- v1 backend activation (c/src/listener.c) ---
//
// Run the v1 auth_request / auth_ok exchange on a bridged primary
// stream, derive v1 keys from the resolved record and build the
// backend's v2 session on them (which waits for the client's confirm
// record). Returns 0 with *out_session set, 1 when the device was
// decoded but rejected, -1 on any other failure. out_device_id and
// out_route may be NULL.
int pigeon_v1_accept_on_transport(const pigeon_transport *transport,
                                  pigeon_stream_handle *primary,
                                  pigeon_resolve_device_fn resolve,
                                  void *resolve_userdata,
                                  const pigeon_dgchannel_def *datagrams,
                                  size_t datagram_count,
                                  char *out_device_id, size_t out_device_id_cap,
                                  char *out_route, size_t out_route_cap,
                                  pigeon_session **out_session);

#ifdef __cplusplus
}
#endif

#endif // PIGEON_V1_INTERNAL_H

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

// PROTOCOL v1 ONLY (removed by 🎯T73.8): see pigeon.h.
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

// The role of the side that produced this result: true for the Noise
// initiator. The record layer takes the session role from here, so a
// caller cannot pair a result with the wrong role.
int pigeon_noise_result_is_initiator(const struct pigeon_noise_result *r, bool *out);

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

struct pigeon_noise_handshake;
static int noise_mix_static_dh(struct pigeon_noise_handshake *hs,
                               const uint8_t pub[PIGEON_NOISE_KEY_LEN]);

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
    // The static key: s_priv held here, or an identity store's DH
    // callback (external_static) when the private key stays outside.
    bool external_static;
    pigeon_noise_static_key external;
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
    bool initiator;
};

// Wipes every field and leaves the handshake unusable.
static void noise_handshake_end(pigeon_noise_handshake *hs)
{
    sodium_memzero(hs, sizeof(*hs));
    hs->state = NOISE_HS_ENDED;
}

// Exactly one of static_private and static_key is set.
static int noise_handshake_new(pigeon_noise_handshake **out, bool initiator,
                               const uint8_t *static_private,
                               const pigeon_noise_static_key *static_key,
                               const uint8_t *responder_static_public,
                               const uint8_t *prologue, size_t prologue_len)
{
    if (!out) return PIGEON_NOISE_ERR_ARGUMENT;
    *out = NULL;
    if ((static_private == NULL) == (static_key == NULL)) return PIGEON_NOISE_ERR_ARGUMENT;
    if (static_key && !static_key->dh) return PIGEON_NOISE_ERR_ARGUMENT;
    if (prologue_len > 0 && !prologue) return PIGEON_NOISE_ERR_ARGUMENT;
    if (initiator && !responder_static_public) return PIGEON_NOISE_ERR_ARGUMENT;

    // The library's first use: sodium_init is idempotent and thread-safe.
    if (sodium_init() < 0) return PIGEON_NOISE_ERR_INIT;

    pigeon_noise_handshake *hs = calloc(1, sizeof(*hs));
    if (!hs) return PIGEON_NOISE_ERR_NOMEM;
    hs->initiator = initiator;
    if (static_key) {
        hs->external_static = true;
        hs->external = *static_key;
        memcpy(hs->s_pub, static_key->public_key, PIGEON_NOISE_KEY_LEN);
    } else {
        memcpy(hs->s_priv, static_private, PIGEON_NOISE_KEY_LEN);
        if (crypto_scalarmult_base(hs->s_pub, hs->s_priv) != 0) {
            pigeon_noise_handshake_free(hs);
            return PIGEON_NOISE_ERR_DH;
        }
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
    if (!static_private) return PIGEON_NOISE_ERR_ARGUMENT;
    return noise_handshake_new(out, true, static_private, NULL, responder_static_public,
                               prologue, prologue_len);
}

int pigeon_noise_responder_new(pigeon_noise_handshake **out,
                               const uint8_t static_private[PIGEON_NOISE_KEY_LEN],
                               const uint8_t *prologue, size_t prologue_len)
{
    if (!static_private) return PIGEON_NOISE_ERR_ARGUMENT;
    return noise_handshake_new(out, false, static_private, NULL, NULL, prologue, prologue_len);
}

int pigeon_noise_initiator_new_with_static(pigeon_noise_handshake **out,
                                           const pigeon_noise_static_key *static_key,
                                           const uint8_t responder_static_public[PIGEON_NOISE_KEY_LEN],
                                           const uint8_t *prologue, size_t prologue_len)
{
    if (!static_key) return PIGEON_NOISE_ERR_ARGUMENT;
    return noise_handshake_new(out, true, NULL, static_key, responder_static_public,
                               prologue, prologue_len);
}

int pigeon_noise_responder_new_with_static(pigeon_noise_handshake **out,
                                           const pigeon_noise_static_key *static_key,
                                           const uint8_t *prologue, size_t prologue_len)
{
    if (!static_key) return PIGEON_NOISE_ERR_ARGUMENT;
    return noise_handshake_new(out, false, NULL, static_key, NULL, prologue, prologue_len);
}

// MixKey(DH(s, pub)) for this side's static key, through the identity
// store's callback when the private key is held outside. An all-zero
// result is rejected exactly as for an in-core key.
static int noise_mix_static_dh(pigeon_noise_handshake *hs,
                               const uint8_t pub[PIGEON_NOISE_KEY_LEN])
{
    if (!hs->external_static) return noise_mix_dh(&hs->ss, hs->s_priv, pub);
    uint8_t dh[NOISE_DHLEN];
    if (hs->external.dh(hs->external.userdata, pub, dh) != 0 ||
        sodium_is_zero(dh, sizeof(dh))) {
        sodium_memzero(dh, sizeof(dh));
        return PIGEON_NOISE_ERR_DH;
    }
    noise_mix_key(&hs->ss, dh);
    sodium_memzero(dh, sizeof(dh));
    return PIGEON_NOISE_OK;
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
    rv = noise_mix_static_dh(hs, hs->rs);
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
    rv = noise_mix_static_dh(hs, hs->re);
    if (rv != PIGEON_NOISE_OK) goto fail;

    // s
    rv = noise_decrypt_and_hash(&hs->ss, msg + NOISE_MSG1_STATIC_OFFSET, NOISE_ENCRYPTED_KEY_LEN,
                                hs->rs, sizeof(hs->rs), &n);
    if (rv != PIGEON_NOISE_OK) goto fail;
    hs->has_remote_static = true;

    // ss
    rv = noise_mix_static_dh(hs, hs->rs);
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
    sodium_memzero(&hs->external, sizeof(hs->external)); // last use of the static key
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
    rv = noise_mix_static_dh(hs, hs->re);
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
    sodium_memzero(&hs->external, sizeof(hs->external)); // last use of the static key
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
    r->initiator = hs->initiator;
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

int pigeon_noise_result_is_initiator(const pigeon_noise_result *r, bool *out)
{
    if (!r || !out) return PIGEON_NOISE_ERR_ARGUMENT;
    *out = r->initiator;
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

// --- Record layer internals (from record_internal.h) ---


// The pigeon v2 record layer (docs/protocol-v2.md sections 11 and 12):
// key derivation, stream records, the stream-open body, the replay
// window shared by stream numbers and datagrams, and datagram records.
//
// Internal: not installed and not part of dist/pigeon.h. The
// amalgamation inlines it into dist/pigeon.c, after noise_internal.h.
// Its callers are the session object (session.c) and the C tests.
//
// Everything here is pure byte manipulation with no locking. The
// session serialises access to each piece of state.

#ifndef PIGEON_RECORD_INTERNAL_H
#define PIGEON_RECORD_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PIGEON_RECORD_KEY_LEN 32
#define PIGEON_RECORD_TAG_LEN 16

// Role bytes (section 1).
#define PIGEON_RECORD_ROLE_INITIATOR 0x01
#define PIGEON_RECORD_ROLE_RESPONDER 0x02

// Record types (section 11.3). The type byte is cleartext and is the
// record's associated data.
#define PIGEON_RECORD_TYPE_DATA  0x01
#define PIGEON_RECORD_TYPE_CLOSE 0x02
#define PIGEON_RECORD_TYPE_LEN   1

// A record is type || ciphertext || tag.
#define PIGEON_RECORD_OVERHEAD (PIGEON_RECORD_TYPE_LEN + PIGEON_RECORD_TAG_LEN)

// Stream numbers are LE64 on the wire; number 0 is the primary stream.
#define PIGEON_RECORD_STREAM_NUMBER_LEN 8
#define PIGEON_RECORD_PRIMARY_STREAM_NUMBER 0
#define PIGEON_RECORD_FIRST_STREAM_NUMBER 1

// Neither a counter, a stream number nor a datagram sequence may take
// this value (sections 11.9 and 12.5).
#define PIGEON_RECORD_COUNTER_RESERVED UINT64_MAX

// Stream names (section 11.5).
#define PIGEON_RECORD_NAME_MIN 1
#define PIGEON_RECORD_NAME_MAX 64
#define PIGEON_RECORD_NAME_LEN_LEN 1
#define PIGEON_RECORD_OPEN_BODY_MAX (PIGEON_RECORD_NAME_LEN_LEN + PIGEON_RECORD_NAME_MAX)

// The first frame of a non-primary stream: LE64(N) || record(open body).
// For a name of L bytes it is 26 + L bytes.
#define PIGEON_RECORD_OPEN_FRAME_OVERHEAD \
    (PIGEON_RECORD_STREAM_NUMBER_LEN + PIGEON_RECORD_OVERHEAD + PIGEON_RECORD_NAME_LEN_LEN)
#define PIGEON_RECORD_OPEN_FRAME_MAX (PIGEON_RECORD_OPEN_FRAME_OVERHEAD + PIGEON_RECORD_NAME_MAX)

// Replay windows (sections 11.6 and 12.4).
#define PIGEON_RECORD_WINDOW_WORD_BITS 64
#define PIGEON_RECORD_DATAGRAM_WINDOW 64
#define PIGEON_RECORD_STREAM_NUMBER_WINDOW 1024
#define PIGEON_RECORD_WINDOW_MAX_WORDS \
    (PIGEON_RECORD_STREAM_NUMBER_WINDOW / PIGEON_RECORD_WINDOW_WORD_BITS)

// Datagram wire layout (section 12.2) and plaintext header (12.3).
#define PIGEON_RECORD_DATAGRAM_SEQ_LEN 8
#define PIGEON_RECORD_DATAGRAM_HEADER_LEN 16 // channel ID 8, message ID 4, index 2, total 2
#define PIGEON_RECORD_DATAGRAM_OVERHEAD \
    (PIGEON_RECORD_DATAGRAM_SEQ_LEN + PIGEON_RECORD_DATAGRAM_HEADER_LEN + PIGEON_RECORD_TAG_LEN)
#define PIGEON_RECORD_DATAGRAM_MAX_PARTS UINT16_MAX

// Status codes for this layer. The session maps them onto the public
// PIGEON_ERR_* codes.
typedef enum {
    PIGEON_RECORD_OK = 0,
    PIGEON_RECORD_ERR_ARGUMENT = -1,  // NULL pointer or buffer too small
    PIGEON_RECORD_ERR_EXHAUSTED = -2, // counter would reach 2^64-1
    PIGEON_RECORD_ERR_AUTH = -3,      // tag did not verify
    PIGEON_RECORD_ERR_PROTOCOL = -4,  // malformed record, unknown type, bad body
    PIGEON_RECORD_ERR_REPLAY = -5,    // window rejected the number or sequence
} pigeon_record_status;

// KDF(ikm, info) of section 2: HKDF-SHA256 with an empty salt and one
// 32-byte output block. info_len is at most PIGEON_RECORD_KDF_INFO_MAX.
#define PIGEON_RECORD_KDF_INFO_MAX 64
int pigeon_record_kdf(const uint8_t ikm[PIGEON_RECORD_KEY_LEN],
                      const uint8_t *info, size_t info_len,
                      uint8_t out[PIGEON_RECORD_KEY_LEN]);

// One direction of one stream: a key and the record counter (section
// 11.2). The same layout as a Noise CipherState, whose nonce
// construction the record layer shares.
typedef struct {
    uint8_t key[PIGEON_RECORD_KEY_LEN];
    uint64_t counter;
} pigeon_record_cipher;

void pigeon_record_cipher_wipe(pigeon_record_cipher *c);

// Section 11.1: both directions of stream (opener_role, number), keyed
// from this side's send and recv masters. Counters start at 0.
int pigeon_record_stream_ciphers(const uint8_t send_master[PIGEON_RECORD_KEY_LEN],
                                 const uint8_t recv_master[PIGEON_RECORD_KEY_LEN],
                                 uint8_t opener_role, uint64_t number,
                                 pigeon_record_cipher *send,
                                 pigeon_record_cipher *recv);

// Section 12.1: the datagram key for one direction.
int pigeon_record_datagram_key(const uint8_t master[PIGEON_RECORD_KEY_LEN],
                               uint8_t out[PIGEON_RECORD_KEY_LEN]);

// Seals type || ENCRYPT(key, counter, ad = type, p) into out. Needs
// out_cap >= p_len + PIGEON_RECORD_OVERHEAD. Advances the counter on
// success; refuses with EXHAUSTED when the counter is 2^64-1.
int pigeon_record_seal(pigeon_record_cipher *c, uint8_t type,
                       const uint8_t *p, size_t p_len,
                       uint8_t *out, size_t out_cap, size_t *out_len);

// Opens one record. An unknown type byte or a too-short record is
// PROTOCOL; a bad tag is AUTH. The counter advances only when the tag
// verifies. Needs out_cap >= rec_len - PIGEON_RECORD_OVERHEAD.
int pigeon_record_open(pigeon_record_cipher *c,
                       const uint8_t *rec, size_t rec_len,
                       uint8_t *out_type,
                       uint8_t *out, size_t out_cap, size_t *out_len);

// Strict UTF-8 (RFC 3629): no overlong forms, no surrogates, nothing
// above U+10FFFF. Shared with the pairing token and record decoders.
bool pigeon_record_utf8_valid(const uint8_t *s, size_t len);

// Application stream names: 1..64 bytes of UTF-8 without a 0x00 byte.
bool pigeon_record_app_name_valid(const uint8_t *name, size_t len);

// Reserved library names: 0x00 || one of the labels in section 11.5.
bool pigeon_record_reserved_name(const uint8_t *name, size_t len);

// Writes the first frame of stream N: LE64(N) || seal(counter 0, data,
// open body). The name must already be valid. Needs out_cap >=
// PIGEON_RECORD_OPEN_FRAME_OVERHEAD + name_len.
int pigeon_record_open_frame_seal(pigeon_record_cipher *send, uint64_t number,
                                  const uint8_t *name, size_t name_len,
                                  uint8_t *out, size_t out_cap, size_t *out_len);

// Reads the stream number from a first frame without decrypting it.
int pigeon_record_open_frame_number(const uint8_t *frame, size_t frame_len,
                                    uint64_t *out_number);

// Opens the record of a first frame with the peer's send key for the
// stream (this side's recv cipher) and checks the body: a valid
// application name or a reserved name. Writes the name (not
// NUL-terminated) into name_out (PIGEON_RECORD_NAME_MAX bytes).
int pigeon_record_open_frame_open(pigeon_record_cipher *recv,
                                  const uint8_t *frame, size_t frame_len,
                                  uint8_t name_out[PIGEON_RECORD_NAME_MAX],
                                  size_t *name_len);

// The sliding replay window of section 12.4, sized 64 for datagrams and
// 1024 for stream numbers (section 11.6). Bit i set means number
// top - i was accepted.
typedef struct {
    uint64_t top;
    uint64_t bitmap[PIGEON_RECORD_WINDOW_MAX_WORDS];
    unsigned size; // entries: a multiple of 64, at most 1024
} pigeon_record_window;

void pigeon_record_window_init(pigeon_record_window *w, unsigned size);

// check() never changes state; commit() runs only after the tag has
// verified. commit() repeats check() and returns false (leaving the
// state alone) when the number is no longer acceptable.
bool pigeon_record_window_check(const pigeon_record_window *w, uint64_t q);
bool pigeon_record_window_commit(pigeon_record_window *w, uint64_t q);

// The datagram plaintext header (section 12.3).
typedef struct {
    uint64_t channel_id;
    uint32_t msg_id;
    uint16_t index;
    uint16_t total;
} pigeon_record_datagram_header;

// Seals LE64(q) || ENCRYPT(key, q, ad = LE64(q), header || chunk).
// Refuses q == 2^64-1. Needs out_cap >= chunk_len +
// PIGEON_RECORD_DATAGRAM_OVERHEAD.
int pigeon_record_datagram_seal(const uint8_t key[PIGEON_RECORD_KEY_LEN], uint64_t q,
                                const pigeon_record_datagram_header *hdr,
                                const uint8_t *chunk, size_t chunk_len,
                                uint8_t *out, size_t out_cap, size_t *out_len);

// check(q), decrypt, commit(q), then validate the header. The window
// changes only after the tag verifies. REPLAY: rejected by the window;
// AUTH: bad tag; PROTOCOL: short datagram or invalid header (the
// sequence is still committed, since the tag verified). The chunk is
// written to chunk_out (needs chunk_cap >= in_len -
// PIGEON_RECORD_DATAGRAM_OVERHEAD).
int pigeon_record_datagram_open(const uint8_t key[PIGEON_RECORD_KEY_LEN],
                                pigeon_record_window *w,
                                const uint8_t *in, size_t in_len,
                                pigeon_record_datagram_header *hdr_out,
                                uint8_t *chunk_out, size_t chunk_cap,
                                size_t *chunk_len);

// Little-endian helpers (section 1: every v2 integer is little-endian).
void pigeon_record_put_le64(uint8_t *out, uint64_t v);
uint64_t pigeon_record_get_le64(const uint8_t *in);

#endif // PIGEON_RECORD_INTERNAL_H

// --- Record layer ---


// The pigeon v2 record layer (docs/protocol-v2.md sections 11 and 12)
// on libsodium. See record_internal.h for the interface.


#include <sodium.h>
#include <stdlib.h>
#include <string.h>

// Labels (section 1).
static const char k_record_stream_label[] = "pigeon/v2/stream";
static const char k_record_datagram_label[] = "pigeon/v2/datagram";
#define RECORD_STREAM_LABEL_LEN (sizeof(k_record_stream_label) - 1)
#define RECORD_DATAGRAM_LABEL_LEN (sizeof(k_record_datagram_label) - 1)

// info(O, N) = "pigeon/v2/stream" || O || LE64(N): 25 bytes.
#define RECORD_STREAM_INFO_LEN (RECORD_STREAM_LABEL_LEN + 1 + PIGEON_RECORD_STREAM_NUMBER_LEN)

// HKDF expand block counter for the single 32-byte output block.
#define RECORD_KDF_BLOCK1 0x01

// The 96-bit ChaChaPoly nonce is 0^4 || LE64(n), as in Noise.
#define RECORD_NONCE_LEN crypto_aead_chacha20poly1305_ietf_NPUBBYTES
#define RECORD_NONCE_COUNTER_OFFSET 4

// Datagram plaintext header field offsets (section 12.3).
#define DG_HDR_CHANNEL_OFFSET 0
#define DG_HDR_MSG_ID_OFFSET 8
#define DG_HDR_INDEX_OFFSET 12
#define DG_HDR_TOTAL_OFFSET 14

// Reserved stream names (section 11.5): 0x00 || label.
#define RECORD_RESERVED_NAME_PREFIX 0x00
static const char *const k_record_reserved_labels[] = {
    "pigeon.enumerate",
    "pigeon.lan",
    "pigeon.goaway",
};
#define RECORD_RESERVED_LABEL_COUNT \
    (sizeof(k_record_reserved_labels) / sizeof(k_record_reserved_labels[0]))

_Static_assert(crypto_aead_chacha20poly1305_ietf_KEYBYTES == PIGEON_RECORD_KEY_LEN, "key size");
_Static_assert(crypto_aead_chacha20poly1305_ietf_ABYTES == PIGEON_RECORD_TAG_LEN, "tag size");
_Static_assert(crypto_auth_hmacsha256_BYTES == PIGEON_RECORD_KEY_LEN, "HMAC output size");
_Static_assert(RECORD_NONCE_COUNTER_OFFSET + sizeof(uint64_t) == RECORD_NONCE_LEN, "nonce layout");
_Static_assert(RECORD_STREAM_INFO_LEN == 25, "section 11.1 info is 25 bytes");
_Static_assert(PIGEON_RECORD_OPEN_FRAME_OVERHEAD == 26, "section 11.5 first frame is 26 + L bytes");
_Static_assert(PIGEON_RECORD_DATAGRAM_OVERHEAD == 40, "section 12.6 datagram overhead");
_Static_assert(PIGEON_RECORD_STREAM_NUMBER_WINDOW % PIGEON_RECORD_WINDOW_WORD_BITS == 0,
               "windows are whole words");

// A non-NULL stand-in for zero-length buffers handed to libsodium.
static const uint8_t k_record_empty[1] = {0};

static const uint8_t *record_nonnull(const uint8_t *p, size_t len)
{
    return len > 0 ? p : k_record_empty;
}

void pigeon_record_put_le64(uint8_t *out, uint64_t v)
{
    for (size_t i = 0; i < sizeof(v); i++) out[i] = (uint8_t)(v >> (8 * i));
}

uint64_t pigeon_record_get_le64(const uint8_t *in)
{
    uint64_t v = 0;
    for (size_t i = 0; i < sizeof(v); i++) v |= (uint64_t)in[i] << (8 * i);
    return v;
}

static void record_put_le32(uint8_t *out, uint32_t v)
{
    for (size_t i = 0; i < sizeof(v); i++) out[i] = (uint8_t)(v >> (8 * i));
}

static uint32_t record_get_le32(const uint8_t *in)
{
    uint32_t v = 0;
    for (size_t i = 0; i < sizeof(v); i++) v |= (uint32_t)in[i] << (8 * i);
    return v;
}

static void record_put_le16(uint8_t *out, uint16_t v)
{
    out[0] = (uint8_t)v;
    out[1] = (uint8_t)(v >> 8);
}

static uint16_t record_get_le16(const uint8_t *in)
{
    return (uint16_t)(in[0] | ((uint16_t)in[1] << 8));
}

static void record_nonce(uint8_t nonce[RECORD_NONCE_LEN], uint64_t n)
{
    memset(nonce, 0, RECORD_NONCE_LEN);
    pigeon_record_put_le64(nonce + RECORD_NONCE_COUNTER_OFFSET, n);
}

// --- KDF (section 2) ---

int pigeon_record_kdf(const uint8_t ikm[PIGEON_RECORD_KEY_LEN],
                      const uint8_t *info, size_t info_len,
                      uint8_t out[PIGEON_RECORD_KEY_LEN])
{
    if (!ikm || !out || (info_len > 0 && !info)) return PIGEON_RECORD_ERR_ARGUMENT;
    if (info_len > PIGEON_RECORD_KDF_INFO_MAX) return PIGEON_RECORD_ERR_ARGUMENT;

    // PRK = HMAC(0^32, ikm)
    static const uint8_t zero_salt[PIGEON_RECORD_KEY_LEN] = {0};
    uint8_t prk[PIGEON_RECORD_KEY_LEN];
    crypto_auth_hmacsha256_state st;
    crypto_auth_hmacsha256_init(&st, zero_salt, sizeof(zero_salt));
    crypto_auth_hmacsha256_update(&st, ikm, PIGEON_RECORD_KEY_LEN);
    crypto_auth_hmacsha256_final(&st, prk);

    // OKM = HMAC(PRK, info || 0x01)
    const uint8_t block = RECORD_KDF_BLOCK1;
    crypto_auth_hmacsha256_init(&st, prk, sizeof(prk));
    crypto_auth_hmacsha256_update(&st, record_nonnull(info, info_len), info_len);
    crypto_auth_hmacsha256_update(&st, &block, 1);
    crypto_auth_hmacsha256_final(&st, out);

    sodium_memzero(prk, sizeof(prk));
    sodium_memzero(&st, sizeof(st));
    return PIGEON_RECORD_OK;
}

void pigeon_record_cipher_wipe(pigeon_record_cipher *c)
{
    if (c) sodium_memzero(c, sizeof(*c));
}

int pigeon_record_stream_ciphers(const uint8_t send_master[PIGEON_RECORD_KEY_LEN],
                                 const uint8_t recv_master[PIGEON_RECORD_KEY_LEN],
                                 uint8_t opener_role, uint64_t number,
                                 pigeon_record_cipher *send,
                                 pigeon_record_cipher *recv)
{
    if (!send_master || !recv_master || !send || !recv) return PIGEON_RECORD_ERR_ARGUMENT;
    if (opener_role != PIGEON_RECORD_ROLE_INITIATOR &&
        opener_role != PIGEON_RECORD_ROLE_RESPONDER) {
        return PIGEON_RECORD_ERR_ARGUMENT;
    }

    uint8_t info[RECORD_STREAM_INFO_LEN];
    memcpy(info, k_record_stream_label, RECORD_STREAM_LABEL_LEN);
    info[RECORD_STREAM_LABEL_LEN] = opener_role;
    pigeon_record_put_le64(info + RECORD_STREAM_LABEL_LEN + 1, number);

    int rv = pigeon_record_kdf(send_master, info, sizeof(info), send->key);
    if (rv == PIGEON_RECORD_OK) rv = pigeon_record_kdf(recv_master, info, sizeof(info), recv->key);
    send->counter = 0;
    recv->counter = 0;
    if (rv != PIGEON_RECORD_OK) {
        pigeon_record_cipher_wipe(send);
        pigeon_record_cipher_wipe(recv);
    }
    return rv;
}

int pigeon_record_datagram_key(const uint8_t master[PIGEON_RECORD_KEY_LEN],
                               uint8_t out[PIGEON_RECORD_KEY_LEN])
{
    return pigeon_record_kdf(master, (const uint8_t *)k_record_datagram_label,
                             RECORD_DATAGRAM_LABEL_LEN, out);
}

// --- Stream records (section 11.3) ---

static bool record_type_known(uint8_t type)
{
    return type == PIGEON_RECORD_TYPE_DATA || type == PIGEON_RECORD_TYPE_CLOSE;
}

int pigeon_record_seal(pigeon_record_cipher *c, uint8_t type,
                       const uint8_t *p, size_t p_len,
                       uint8_t *out, size_t out_cap, size_t *out_len)
{
    if (!c || !out || !out_len || (p_len > 0 && !p)) return PIGEON_RECORD_ERR_ARGUMENT;
    if (!record_type_known(type)) return PIGEON_RECORD_ERR_ARGUMENT;
    if (out_cap < PIGEON_RECORD_OVERHEAD || out_cap - PIGEON_RECORD_OVERHEAD < p_len) {
        return PIGEON_RECORD_ERR_ARGUMENT;
    }
    if (c->counter == PIGEON_RECORD_COUNTER_RESERVED) return PIGEON_RECORD_ERR_EXHAUSTED;

    uint8_t nonce[RECORD_NONCE_LEN];
    record_nonce(nonce, c->counter);
    out[0] = type;
    unsigned long long c_len = 0;
    crypto_aead_chacha20poly1305_ietf_encrypt(out + PIGEON_RECORD_TYPE_LEN, &c_len,
                                              record_nonnull(p, p_len), p_len,
                                              out, PIGEON_RECORD_TYPE_LEN,
                                              NULL, nonce, c->key);
    c->counter++;
    *out_len = PIGEON_RECORD_TYPE_LEN + (size_t)c_len;
    return PIGEON_RECORD_OK;
}

int pigeon_record_open(pigeon_record_cipher *c,
                       const uint8_t *rec, size_t rec_len,
                       uint8_t *out_type,
                       uint8_t *out, size_t out_cap, size_t *out_len)
{
    if (!c || !rec || !out_type || !out_len) return PIGEON_RECORD_ERR_ARGUMENT;
    if (rec_len < PIGEON_RECORD_OVERHEAD) return PIGEON_RECORD_ERR_PROTOCOL;
    uint8_t type = rec[0];
    if (!record_type_known(type)) return PIGEON_RECORD_ERR_PROTOCOL;
    // A receiver aborts on a record that would need counter 2^64-1.
    if (c->counter == PIGEON_RECORD_COUNTER_RESERVED) return PIGEON_RECORD_ERR_EXHAUSTED;

    size_t p_len = rec_len - PIGEON_RECORD_OVERHEAD;
    if (out_cap < p_len || (p_len > 0 && !out)) return PIGEON_RECORD_ERR_ARGUMENT;

    // libsodium writes nothing for an empty plaintext but still wants a
    // destination pointer.
    uint8_t scratch[1];
    uint8_t *dest = p_len > 0 ? out : scratch;
    uint8_t nonce[RECORD_NONCE_LEN];
    record_nonce(nonce, c->counter);
    unsigned long long m_len = 0;
    if (crypto_aead_chacha20poly1305_ietf_decrypt(dest, &m_len, NULL,
                                                  rec + PIGEON_RECORD_TYPE_LEN,
                                                  rec_len - PIGEON_RECORD_TYPE_LEN,
                                                  rec, PIGEON_RECORD_TYPE_LEN,
                                                  nonce, c->key) != 0) {
        if (p_len > 0) sodium_memzero(out, p_len);
        return PIGEON_RECORD_ERR_AUTH;
    }
    c->counter++;
    *out_type = type;
    *out_len = (size_t)m_len;
    return PIGEON_RECORD_OK;
}

// --- Names (section 11.5) ---

// Strict UTF-8 (RFC 3629): no overlong forms, no surrogates, nothing
// above U+10FFFF.
bool pigeon_record_utf8_valid(const uint8_t *s, size_t len)
{
    size_t i = 0;
    while (i < len) {
        uint8_t b = s[i];
        size_t extra;
        uint32_t cp;
        uint32_t min;
        if (b < 0x80) { i++; continue; }
        if ((b & 0xE0) == 0xC0)      { extra = 1; cp = b & 0x1F; min = 0x80; }
        else if ((b & 0xF0) == 0xE0) { extra = 2; cp = b & 0x0F; min = 0x800; }
        else if ((b & 0xF8) == 0xF0) { extra = 3; cp = b & 0x07; min = 0x10000; }
        else return false;
        if (len - i <= extra) return false;
        for (size_t k = 1; k <= extra; k++) {
            uint8_t cb = s[i + k];
            if ((cb & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (cb & 0x3F);
        }
        if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
        i += extra + 1;
    }
    return true;
}

bool pigeon_record_app_name_valid(const uint8_t *name, size_t len)
{
    if (!name || len < PIGEON_RECORD_NAME_MIN || len > PIGEON_RECORD_NAME_MAX) return false;
    if (memchr(name, 0x00, len) != NULL) return false;
    return pigeon_record_utf8_valid(name, len);
}

bool pigeon_record_reserved_name(const uint8_t *name, size_t len)
{
    if (!name || len < 1 || name[0] != RECORD_RESERVED_NAME_PREFIX) return false;
    for (size_t i = 0; i < RECORD_RESERVED_LABEL_COUNT; i++) {
        size_t label_len = strlen(k_record_reserved_labels[i]);
        if (len == 1 + label_len && memcmp(name + 1, k_record_reserved_labels[i], label_len) == 0) {
            return true;
        }
    }
    return false;
}

// --- Stream-open frame (section 11.5) ---

int pigeon_record_open_frame_seal(pigeon_record_cipher *send, uint64_t number,
                                  const uint8_t *name, size_t name_len,
                                  uint8_t *out, size_t out_cap, size_t *out_len)
{
    if (!send || !name || !out || !out_len) return PIGEON_RECORD_ERR_ARGUMENT;
    if (name_len < PIGEON_RECORD_NAME_MIN || name_len > PIGEON_RECORD_NAME_MAX) {
        return PIGEON_RECORD_ERR_ARGUMENT;
    }
    if (out_cap < PIGEON_RECORD_OPEN_FRAME_OVERHEAD + name_len) return PIGEON_RECORD_ERR_ARGUMENT;
    if (send->counter != 0) return PIGEON_RECORD_ERR_ARGUMENT; // the open body is counter 0

    uint8_t body[PIGEON_RECORD_OPEN_BODY_MAX];
    body[0] = (uint8_t)name_len;
    memcpy(body + PIGEON_RECORD_NAME_LEN_LEN, name, name_len);

    pigeon_record_put_le64(out, number);
    size_t rec_len = 0;
    int rv = pigeon_record_seal(send, PIGEON_RECORD_TYPE_DATA,
                                body, PIGEON_RECORD_NAME_LEN_LEN + name_len,
                                out + PIGEON_RECORD_STREAM_NUMBER_LEN,
                                out_cap - PIGEON_RECORD_STREAM_NUMBER_LEN, &rec_len);
    sodium_memzero(body, sizeof(body));
    if (rv != PIGEON_RECORD_OK) return rv;
    *out_len = PIGEON_RECORD_STREAM_NUMBER_LEN + rec_len;
    return PIGEON_RECORD_OK;
}

int pigeon_record_open_frame_number(const uint8_t *frame, size_t frame_len,
                                    uint64_t *out_number)
{
    if (!frame || !out_number) return PIGEON_RECORD_ERR_ARGUMENT;
    if (frame_len < PIGEON_RECORD_OPEN_FRAME_OVERHEAD + PIGEON_RECORD_NAME_MIN ||
        frame_len > PIGEON_RECORD_OPEN_FRAME_MAX) {
        return PIGEON_RECORD_ERR_PROTOCOL;
    }
    *out_number = pigeon_record_get_le64(frame);
    return PIGEON_RECORD_OK;
}

int pigeon_record_open_frame_open(pigeon_record_cipher *recv,
                                  const uint8_t *frame, size_t frame_len,
                                  uint8_t name_out[PIGEON_RECORD_NAME_MAX],
                                  size_t *name_len)
{
    if (!recv || !frame || !name_out || !name_len) return PIGEON_RECORD_ERR_ARGUMENT;
    uint64_t number = 0;
    int rv = pigeon_record_open_frame_number(frame, frame_len, &number);
    if (rv != PIGEON_RECORD_OK) return rv;
    if (frame[PIGEON_RECORD_STREAM_NUMBER_LEN] != PIGEON_RECORD_TYPE_DATA) {
        return PIGEON_RECORD_ERR_PROTOCOL;
    }

    uint8_t body[PIGEON_RECORD_OPEN_BODY_MAX];
    uint8_t type = 0;
    size_t body_len = 0;
    rv = pigeon_record_open(recv, frame + PIGEON_RECORD_STREAM_NUMBER_LEN,
                            frame_len - PIGEON_RECORD_STREAM_NUMBER_LEN,
                            &type, body, sizeof(body), &body_len);
    if (rv != PIGEON_RECORD_OK) return rv;

    rv = PIGEON_RECORD_ERR_PROTOCOL;
    size_t len = body[0];
    if (body_len == PIGEON_RECORD_NAME_LEN_LEN + len) {
        const uint8_t *name = body + PIGEON_RECORD_NAME_LEN_LEN;
        if (pigeon_record_app_name_valid(name, len) || pigeon_record_reserved_name(name, len)) {
            memcpy(name_out, name, len);
            *name_len = len;
            rv = PIGEON_RECORD_OK;
        }
    }
    sodium_memzero(body, sizeof(body));
    return rv;
}

// --- Replay window (sections 11.6 and 12.4) ---

void pigeon_record_window_init(pigeon_record_window *w, unsigned size)
{
    memset(w, 0, sizeof(*w));
    w->size = size;
}

static unsigned window_words(const pigeon_record_window *w)
{
    return w->size / PIGEON_RECORD_WINDOW_WORD_BITS;
}

static bool window_bit(const pigeon_record_window *w, uint64_t d)
{
    return (w->bitmap[d / PIGEON_RECORD_WINDOW_WORD_BITS] >>
            (d % PIGEON_RECORD_WINDOW_WORD_BITS)) & 1u;
}

bool pigeon_record_window_check(const pigeon_record_window *w, uint64_t q)
{
    if (q == PIGEON_RECORD_COUNTER_RESERVED) return false;
    if (q > w->top) return true;
    uint64_t d = w->top - q;
    if (d >= w->size) return false; // too old
    return !window_bit(w, d);       // a set bit is a duplicate
}

// bitmap <<= s, for 0 < s < size. Bit i moves to bit i + s.
static void window_shift(pigeon_record_window *w, uint64_t s)
{
    unsigned words = window_words(w);
    unsigned word_shift = (unsigned)(s / PIGEON_RECORD_WINDOW_WORD_BITS);
    unsigned bit_shift = (unsigned)(s % PIGEON_RECORD_WINDOW_WORD_BITS);
    for (unsigned j = words; j-- > 0;) {
        uint64_t v = 0;
        if (j >= word_shift) {
            unsigned src = j - word_shift;
            v = w->bitmap[src] << bit_shift;
            if (bit_shift != 0 && src > 0) {
                v |= w->bitmap[src - 1] >> (PIGEON_RECORD_WINDOW_WORD_BITS - bit_shift);
            }
        }
        w->bitmap[j] = v;
    }
}

bool pigeon_record_window_commit(pigeon_record_window *w, uint64_t q)
{
    if (!pigeon_record_window_check(w, q)) return false;
    if (q > w->top) {
        uint64_t s = q - w->top;
        if (s >= w->size) {
            memset(w->bitmap, 0, sizeof(w->bitmap));
        } else {
            window_shift(w, s);
        }
        w->bitmap[0] |= 1u;
        w->top = q;
    } else {
        uint64_t d = w->top - q;
        w->bitmap[d / PIGEON_RECORD_WINDOW_WORD_BITS] |=
            (uint64_t)1 << (d % PIGEON_RECORD_WINDOW_WORD_BITS);
    }
    return true;
}

// --- Datagrams (section 12) ---

int pigeon_record_datagram_seal(const uint8_t key[PIGEON_RECORD_KEY_LEN], uint64_t q,
                                const pigeon_record_datagram_header *hdr,
                                const uint8_t *chunk, size_t chunk_len,
                                uint8_t *out, size_t out_cap, size_t *out_len)
{
    if (!key || !hdr || !out || !out_len || (chunk_len > 0 && !chunk)) {
        return PIGEON_RECORD_ERR_ARGUMENT;
    }
    if (out_cap < PIGEON_RECORD_DATAGRAM_OVERHEAD ||
        out_cap - PIGEON_RECORD_DATAGRAM_OVERHEAD < chunk_len) {
        return PIGEON_RECORD_ERR_ARGUMENT;
    }
    if (q == PIGEON_RECORD_COUNTER_RESERVED) return PIGEON_RECORD_ERR_EXHAUSTED;

    // Lay the plaintext out after the sequence number and the header,
    // then encrypt it in one call from a separate buffer: libsodium's
    // AEAD output must not overlap its input.
    size_t p_len = PIGEON_RECORD_DATAGRAM_HEADER_LEN + chunk_len;
    uint8_t *plain = (uint8_t *)malloc(p_len);
    if (!plain) return PIGEON_RECORD_ERR_ARGUMENT;
    pigeon_record_put_le64(plain + DG_HDR_CHANNEL_OFFSET, hdr->channel_id);
    record_put_le32(plain + DG_HDR_MSG_ID_OFFSET, hdr->msg_id);
    record_put_le16(plain + DG_HDR_INDEX_OFFSET, hdr->index);
    record_put_le16(plain + DG_HDR_TOTAL_OFFSET, hdr->total);
    if (chunk_len > 0) memcpy(plain + PIGEON_RECORD_DATAGRAM_HEADER_LEN, chunk, chunk_len);

    pigeon_record_put_le64(out, q);
    uint8_t nonce[RECORD_NONCE_LEN];
    record_nonce(nonce, q);
    unsigned long long c_len = 0;
    crypto_aead_chacha20poly1305_ietf_encrypt(out + PIGEON_RECORD_DATAGRAM_SEQ_LEN, &c_len,
                                              plain, p_len,
                                              out, PIGEON_RECORD_DATAGRAM_SEQ_LEN,
                                              NULL, nonce, key);
    sodium_memzero(plain, p_len);
    free(plain);
    *out_len = PIGEON_RECORD_DATAGRAM_SEQ_LEN + (size_t)c_len;
    return PIGEON_RECORD_OK;
}

// Section 12.3 rules, checked after the tag verifies.
static bool datagram_header_valid(const pigeon_record_datagram_header *h)
{
    if (h->channel_id == 0 || h->total == 0) return false;
    if (h->total == 1) return h->index == 0 && h->msg_id == 0;
    return h->index < h->total && h->msg_id != 0;
}

int pigeon_record_datagram_open(const uint8_t key[PIGEON_RECORD_KEY_LEN],
                                pigeon_record_window *w,
                                const uint8_t *in, size_t in_len,
                                pigeon_record_datagram_header *hdr_out,
                                uint8_t *chunk_out, size_t chunk_cap,
                                size_t *chunk_len)
{
    if (!key || !w || !in || !hdr_out || !chunk_len) return PIGEON_RECORD_ERR_ARGUMENT;
    if (in_len < PIGEON_RECORD_DATAGRAM_SEQ_LEN + PIGEON_RECORD_TAG_LEN) {
        return PIGEON_RECORD_ERR_PROTOCOL;
    }
    uint64_t q = pigeon_record_get_le64(in);
    if (!pigeon_record_window_check(w, q)) return PIGEON_RECORD_ERR_REPLAY;

    size_t c_len = in_len - PIGEON_RECORD_DATAGRAM_SEQ_LEN;
    size_t p_len = c_len - PIGEON_RECORD_TAG_LEN;
    size_t want_chunk = p_len >= PIGEON_RECORD_DATAGRAM_HEADER_LEN
                            ? p_len - PIGEON_RECORD_DATAGRAM_HEADER_LEN : 0;
    if (want_chunk > chunk_cap || (want_chunk > 0 && !chunk_out)) return PIGEON_RECORD_ERR_ARGUMENT;

    uint8_t *plain = (uint8_t *)malloc(p_len > 0 ? p_len : 1);
    if (!plain) return PIGEON_RECORD_ERR_ARGUMENT;
    uint8_t nonce[RECORD_NONCE_LEN];
    record_nonce(nonce, q);
    unsigned long long m_len = 0;
    if (crypto_aead_chacha20poly1305_ietf_decrypt(plain, &m_len, NULL,
                                                  in + PIGEON_RECORD_DATAGRAM_SEQ_LEN, c_len,
                                                  in, PIGEON_RECORD_DATAGRAM_SEQ_LEN,
                                                  nonce, key) != 0) {
        free(plain); // nothing was written: the tag did not verify
        return PIGEON_RECORD_ERR_AUTH;
    }
    // The tag verified: only now may the window change. commit() repeats
    // the check, so a copy that raced ahead of this one is still caught.
    if (!pigeon_record_window_commit(w, q)) {
        sodium_memzero(plain, p_len);
        free(plain);
        return PIGEON_RECORD_ERR_REPLAY;
    }

    int rv = PIGEON_RECORD_ERR_PROTOCOL;
    if (p_len >= PIGEON_RECORD_DATAGRAM_HEADER_LEN) {
        pigeon_record_datagram_header h;
        h.channel_id = pigeon_record_get_le64(plain + DG_HDR_CHANNEL_OFFSET);
        h.msg_id = record_get_le32(plain + DG_HDR_MSG_ID_OFFSET);
        h.index = record_get_le16(plain + DG_HDR_INDEX_OFFSET);
        h.total = record_get_le16(plain + DG_HDR_TOTAL_OFFSET);
        if (datagram_header_valid(&h)) {
            *hdr_out = h;
            if (want_chunk > 0) {
                memcpy(chunk_out, plain + PIGEON_RECORD_DATAGRAM_HEADER_LEN, want_chunk);
            }
            *chunk_len = want_chunk;
            rv = PIGEON_RECORD_OK;
        }
    }
    sodium_memzero(plain, p_len);
    free(plain);
    return rv;
}

// --- Session internals (from session_internal.h) ---


// The v2 session object (docs/protocol-v2.md sections 7, 11-14):
// struct layouts and the internal constructor.
//
// Internal: not installed and not part of dist/pigeon.h. The
// amalgamation inlines it into dist/pigeon.c after record_internal.h.
// Include it after pigeon.h and record_internal.h.

#ifndef PIGEON_SESSION_INTERNAL_H
#define PIGEON_SESSION_INTERNAL_H

#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct pigeon_stream {
    pigeon_session       *session;
    pigeon_stream_handle *handle;
    char                  name[PIGEON_MAX_STREAM_NAME_LEN + 1]; // NUL-terminated
    uint8_t               opener_role;
    uint64_t              number;

    // Send side: the counter is taken and the record sent under one
    // lock, so records reach the wire in counter order.
    pthread_mutex_t       send_mu;
    pigeon_record_cipher  send;
    bool                  send_closed; // close record sent

    // Receive side.
    pthread_mutex_t       recv_mu;
    pigeon_record_cipher  recv;
    bool                  recv_closed; // verified close record received
    int                   recv_error;  // nonzero: every later recv returns it
};

struct pigeon_session {
    uint8_t               role;      // PIGEON_RECORD_ROLE_*
    uint8_t               peer_role;
    atomic_bool           aborted;

    // Split() masters (section 6.8). Read only while deriving stream
    // ciphers, under masters_mu; wiped on abort and free.
    pthread_mutex_t       masters_mu;
    uint8_t               send_master[PIGEON_RECORD_KEY_LEN];
    uint8_t               recv_master[PIGEON_RECORD_KEY_LEN];

    pigeon_transport      transport;

    // The primary stream (section 11.4): O = initiator, N = 0, no
    // header and no open record. The library owns its records.
    pigeon_stream_handle *primary;
    pthread_mutex_t       primary_send_mu;
    pigeon_record_cipher  primary_send;
    bool                  primary_close_sent;
    pthread_mutex_t       primary_recv_mu;
    pigeon_record_cipher  primary_recv;

    // Streams this side opens: numbers from 1 (section 11.5). The
    // number is taken and the first frame written under one lock, so
    // numbers reach the peer in nearly increasing order.
    pthread_mutex_t       open_mu;
    uint64_t              next_stream_number;

    // Streams the peer opens: the seen-number window (section 11.6)
    // and the by-name buffer of streams nobody has asked for yet.
    pthread_mutex_t       accept_mu;
    pigeon_record_window  seen;
    pigeon_stream        *incoming[PIGEON_SESSION_MAX_INCOMING];

    // Datagrams (section 12).
    pigeon_dgchannel_def  datagrams[PIGEON_MAX_DATAGRAM_CHANNELS];
    size_t                datagram_count;
    size_t                max_dg_payload;

    pthread_mutex_t       dg_send_mu;
    uint8_t               dg_send_key[PIGEON_RECORD_KEY_LEN];
    uint64_t              dg_next_seq;
    uint32_t              dg_next_msg_id; // per-session, from 1, skips 0

    pthread_mutex_t       dg_recv_mu;
    uint8_t               dg_recv_key[PIGEON_RECORD_KEY_LEN];
    pigeon_record_window  dg_window;
    atomic_uint_fast64_t  dg_dropped;

    // An adopted listen transport (pigeon_listener_accept): closed and
    // freed by pigeon_session_free.
    void                 *owner;
    pigeon_listen_owner_fn owner_close;
    pigeon_listen_owner_fn owner_free;
};

typedef struct {
    uint8_t                     role; // PIGEON_RECORD_ROLE_*
    const uint8_t              *send_master; // PIGEON_RECORD_KEY_LEN bytes
    const uint8_t              *recv_master; // PIGEON_RECORD_KEY_LEN bytes
    const pigeon_transport     *transport;
    pigeon_stream_handle       *primary;
    const pigeon_dgchannel_def *datagrams;
    size_t                      datagram_count;
} pigeon_session_masters_args;

// The one constructor behind pigeon_session_new: builds a session from
// directional master keys and runs key confirmation (section 7). The
// caller wipes its copies of the masters.
//
// Its only other callers are the v1 activation paths
// (pigeon_connect_on_transport, c/src/listener.c), which derive the
// masters from a v1 pairing record until 🎯T73.4 replaces them with
// the session handshake.
int pigeon_session_new_from_masters(const pigeon_session_masters_args *args,
                                    pigeon_session **out);

#endif // PIGEON_SESSION_INTERNAL_H

// --- Session ---


// The v2 session object: streams and datagrams on the record layer
// (docs/protocol-v2.md sections 7, 11-14). A session is built only from
// a finished Noise handshake (pigeon_session_new) and always encrypts:
// there is no key-less mode.


#include <sodium.h>
#include <stdlib.h>
#include <string.h>

// MaxDatagramPayload (section 12.6).
#define SESSION_DEFAULT_MAX_DATAGRAM_PAYLOAD 1200

// Message IDs group the parts of a split datagram; 0 marks a whole one.
#define SESSION_FIRST_MSG_ID 1

// The confirm record (section 7) is a data record with an empty body.
#define SESSION_CONFIRM_FRAME_LEN PIGEON_RECORD_OVERHEAD

// Every received stream frame lands in a buffer this size.
#define SESSION_FRAME_CAP PIGEON_MAX_MSG

// Datagrams up to this size are read from the transport.
#define SESSION_DATAGRAM_CAP (PIGEON_MAX_MSG + PIGEON_RECORD_DATAGRAM_OVERHEAD)

// --- Abort (section 14) ---

// Marks the session aborted and wipes every session-level key. Callers
// must not hold any session lock. Stream keys are wiped by each stream
// the next time it is used, and by pigeon_stream_free.
static void session_abort(pigeon_session *s)
{
    if (atomic_exchange(&s->aborted, true)) return;
    pthread_mutex_lock(&s->masters_mu);
    sodium_memzero(s->send_master, sizeof(s->send_master));
    sodium_memzero(s->recv_master, sizeof(s->recv_master));
    pthread_mutex_unlock(&s->masters_mu);
    pthread_mutex_lock(&s->primary_send_mu);
    pigeon_record_cipher_wipe(&s->primary_send);
    pthread_mutex_unlock(&s->primary_send_mu);
    pthread_mutex_lock(&s->primary_recv_mu);
    pigeon_record_cipher_wipe(&s->primary_recv);
    pthread_mutex_unlock(&s->primary_recv_mu);
    pthread_mutex_lock(&s->dg_send_mu);
    sodium_memzero(s->dg_send_key, sizeof(s->dg_send_key));
    pthread_mutex_unlock(&s->dg_send_mu);
    pthread_mutex_lock(&s->dg_recv_mu);
    sodium_memzero(s->dg_recv_key, sizeof(s->dg_recv_key));
    pthread_mutex_unlock(&s->dg_recv_mu);
}

static bool session_is_aborted(const pigeon_session *s)
{
    return atomic_load(&((pigeon_session *)s)->aborted);
}

// Maps a record-layer failure on a reliable stream to the public code.
// Every such failure aborts the session (sections 11.8 and 14).
static int stream_failure_code(int record_status)
{
    switch (record_status) {
    case PIGEON_RECORD_ERR_AUTH:      return PIGEON_ERR_AUTH;
    case PIGEON_RECORD_ERR_EXHAUSTED: return PIGEON_ERR_EXHAUSTED;
    default:                          return PIGEON_ERR_PROTOCOL;
    }
}

// --- Streams ---

static pigeon_stream *stream_alloc(pigeon_session *s, pigeon_stream_handle *handle,
                                   uint8_t opener_role, uint64_t number)
{
    pigeon_stream *st = (pigeon_stream *)calloc(1, sizeof(*st));
    if (!st) return NULL;
    st->session = s;
    st->handle = handle;
    st->opener_role = opener_role;
    st->number = number;
    pthread_mutex_init(&st->send_mu, NULL);
    pthread_mutex_init(&st->recv_mu, NULL);
    return st;
}

static void stream_destroy(pigeon_stream *st)
{
    pigeon_record_cipher_wipe(&st->send);
    pigeon_record_cipher_wipe(&st->recv);
    pthread_mutex_destroy(&st->send_mu);
    pthread_mutex_destroy(&st->recv_mu);
    sodium_memzero(st, sizeof(*st));
    free(st);
}

// Derives both directions of stream (opener_role, number) from the
// session masters.
static int stream_derive(pigeon_session *s, pigeon_stream *st)
{
    int rv = PIGEON_ERR_ABORTED;
    pthread_mutex_lock(&s->masters_mu);
    if (!session_is_aborted(s)) {
        rv = pigeon_record_stream_ciphers(s->send_master, s->recv_master,
                                          st->opener_role, st->number,
                                          &st->send, &st->recv) == PIGEON_RECORD_OK
                 ? PIGEON_OK : PIGEON_ERR;
    }
    pthread_mutex_unlock(&s->masters_mu);
    return rv;
}

static void transport_reset(pigeon_session *s, pigeon_stream_handle *h)
{
    if (s->transport.reset_stream) {
        (void)s->transport.reset_stream(s->transport.userdata, h);
    } else if (s->transport.close_stream) {
        (void)s->transport.close_stream(s->transport.userdata, h);
    }
}

static size_t bounded_name_len(const char *name)
{
    size_t n = 0;
    while (n <= PIGEON_MAX_STREAM_NAME_LEN && name[n] != '\0') n++;
    return n;
}

const char *pigeon_stream_name(const pigeon_stream *st)
{
    return st ? st->name : NULL;
}

int pigeon_session_open_stream(pigeon_session *s, const char *name,
                               pigeon_stream **out_stream)
{
    if (!s || !name || !out_stream) return PIGEON_ERR;
    *out_stream = NULL;
    size_t name_len = bounded_name_len(name);
    if (!pigeon_record_app_name_valid((const uint8_t *)name, name_len)) return PIGEON_ERR_NAME;
    if (!s->transport.open_stream || !s->transport.send_on_stream) return PIGEON_ERR;
    if (session_is_aborted(s)) return PIGEON_ERR_ABORTED;

    pthread_mutex_lock(&s->open_mu);
    if (s->next_stream_number == PIGEON_RECORD_COUNTER_RESERVED) {
        pthread_mutex_unlock(&s->open_mu);
        return PIGEON_ERR_EXHAUSTED;
    }
    pigeon_stream_handle *h = NULL;
    if (s->transport.open_stream(s->transport.userdata, &h) != 0) {
        pthread_mutex_unlock(&s->open_mu);
        return PIGEON_ERR;
    }
    pigeon_stream *st = stream_alloc(s, h, s->role, s->next_stream_number);
    if (!st) {
        transport_reset(s, h);
        pthread_mutex_unlock(&s->open_mu);
        return PIGEON_ERR;
    }
    s->next_stream_number++;
    memcpy(st->name, name, name_len);
    st->name[name_len] = '\0';

    int rv = stream_derive(s, st);
    uint8_t frame[PIGEON_RECORD_OPEN_FRAME_MAX];
    size_t frame_len = 0;
    if (rv == PIGEON_OK &&
        pigeon_record_open_frame_seal(&st->send, st->number,
                                      (const uint8_t *)name, name_len,
                                      frame, sizeof(frame), &frame_len) != PIGEON_RECORD_OK) {
        rv = PIGEON_ERR;
    }
    if (rv == PIGEON_OK &&
        s->transport.send_on_stream(s->transport.userdata, h, frame, frame_len) != 0) {
        rv = PIGEON_ERR;
    }
    pthread_mutex_unlock(&s->open_mu);

    if (rv != PIGEON_OK) {
        transport_reset(s, h);
        stream_destroy(st);
        return rv;
    }
    *out_stream = st;
    return PIGEON_OK;
}

// Outcome of reading one peer-opened stream's first frame.
typedef enum {
    FIRST_FRAME_OK,
    FIRST_FRAME_DISCARD, // ended early or reserved name: reset, no abort
} first_frame_outcome;

// Checks the stream number against the seen window, decrypts the open
// record and marks the number seen (section 11.6). Returns PIGEON_OK
// with *out set, FIRST_FRAME_DISCARD via *outcome, or an aborting code.
static int accept_first_frame(pigeon_session *s, pigeon_stream_handle *h,
                              const uint8_t *frame, size_t frame_len,
                              first_frame_outcome *outcome, pigeon_stream **out)
{
    *outcome = FIRST_FRAME_DISCARD;
    uint64_t number = 0;
    if (pigeon_record_open_frame_number(frame, frame_len, &number) != PIGEON_RECORD_OK) {
        return PIGEON_ERR_PROTOCOL;
    }
    if (number == PIGEON_RECORD_PRIMARY_STREAM_NUMBER || number == PIGEON_RECORD_COUNTER_RESERVED) {
        return PIGEON_ERR_PROTOCOL;
    }
    pigeon_stream *st = stream_alloc(s, h, s->peer_role, number);
    if (!st) return PIGEON_ERR;
    int rv = stream_derive(s, st);
    if (rv != PIGEON_OK) {
        stream_destroy(st);
        return rv;
    }

    uint8_t name[PIGEON_RECORD_NAME_MAX];
    size_t name_len = 0;
    pthread_mutex_lock(&s->accept_mu);
    int rec = PIGEON_RECORD_ERR_REPLAY;
    if (pigeon_record_window_check(&s->seen, number)) {
        rec = pigeon_record_open_frame_open(&st->recv, frame, frame_len, name, &name_len);
        if (rec == PIGEON_RECORD_OK) (void)pigeon_record_window_commit(&s->seen, number);
    }
    pthread_mutex_unlock(&s->accept_mu);

    if (rec != PIGEON_RECORD_OK) {
        stream_destroy(st);
        return stream_failure_code(rec);
    }
    if (pigeon_record_reserved_name(name, name_len)) {
        // A valid library name this C core has no handler for: refused
        // by local stream policy with a reset (section 11.5).
        stream_destroy(st);
        return PIGEON_OK;
    }
    memcpy(st->name, name, name_len);
    st->name[name_len] = '\0';
    *outcome = FIRST_FRAME_OK;
    *out = st;
    return PIGEON_OK;
}

// Takes a buffered stream with this name (any name when name is NULL).
static pigeon_stream *take_buffered(pigeon_session *s, const char *name)
{
    pigeon_stream *found = NULL;
    pthread_mutex_lock(&s->accept_mu);
    for (size_t i = 0; i < PIGEON_SESSION_MAX_INCOMING; i++) {
        if (s->incoming[i] && (!name || strcmp(s->incoming[i]->name, name) == 0)) {
            found = s->incoming[i];
            s->incoming[i] = NULL;
            break;
        }
    }
    pthread_mutex_unlock(&s->accept_mu);
    return found;
}

static bool put_buffered(pigeon_session *s, pigeon_stream *st)
{
    bool stored = false;
    pthread_mutex_lock(&s->accept_mu);
    for (size_t i = 0; i < PIGEON_SESSION_MAX_INCOMING && !stored; i++) {
        if (!s->incoming[i]) {
            s->incoming[i] = st;
            stored = true;
        }
    }
    pthread_mutex_unlock(&s->accept_mu);
    return stored;
}

// Accepts the next peer-opened stream named `name`, or any stream when
// name is NULL.
static int session_accept(pigeon_session *s, const char *name, pigeon_stream **out_stream)
{
    if (session_is_aborted(s)) return PIGEON_ERR_ABORTED;

    pigeon_stream *st = take_buffered(s, name);
    if (st) {
        *out_stream = st;
        return PIGEON_OK;
    }
    if (!s->transport.accept_stream || !s->transport.recv_on_stream) return PIGEON_ERR;

    uint8_t *frame = (uint8_t *)malloc(SESSION_FRAME_CAP);
    if (!frame) return PIGEON_ERR;
    int rv = PIGEON_ERR;
    for (;;) {
        if (session_is_aborted(s)) { rv = PIGEON_ERR_ABORTED; break; }
        pigeon_stream_handle *h = NULL;
        if (s->transport.accept_stream(s->transport.userdata, &h) != 0) { rv = PIGEON_ERR; break; }
        size_t got = 0;
        if (s->transport.recv_on_stream(s->transport.userdata, h, frame,
                                        SESSION_FRAME_CAP, &got) != 0) {
            // The stream ended before its first frame was complete:
            // discard it without touching the seen-number state.
            transport_reset(s, h);
            continue;
        }
        first_frame_outcome outcome = FIRST_FRAME_DISCARD;
        pigeon_stream *in = NULL;
        rv = accept_first_frame(s, h, frame, got, &outcome, &in);
        if (rv != PIGEON_OK) {
            transport_reset(s, h);
            if (rv != PIGEON_ERR) session_abort(s);
            break;
        }
        if (outcome == FIRST_FRAME_DISCARD) {
            transport_reset(s, h);
            continue;
        }
        if (!name || strcmp(in->name, name) == 0) {
            *out_stream = in;
            break;
        }
        if (!put_buffered(s, in)) {
            transport_reset(s, h);
            stream_destroy(in);
        }
    }
    free(frame);
    return rv;
}

int pigeon_session_accept_incoming_stream(pigeon_session *s, const char *name,
                                          pigeon_stream **out_stream)
{
    if (!s || !name || !out_stream) return PIGEON_ERR;
    *out_stream = NULL;
    size_t name_len = bounded_name_len(name);
    if (!pigeon_record_app_name_valid((const uint8_t *)name, name_len)) return PIGEON_ERR_NAME;
    return session_accept(s, name, out_stream);
}

int pigeon_session_accept_next_stream(pigeon_session *s, pigeon_stream **out_stream)
{
    if (!s || !out_stream) return PIGEON_ERR;
    *out_stream = NULL;
    return session_accept(s, NULL, out_stream);
}

int pigeon_stream_send(pigeon_stream *st, const uint8_t *msg, size_t msg_len)
{
    if (!st || !st->session || (msg_len > 0 && !msg)) return PIGEON_ERR;
    if (msg_len > PIGEON_MAX_RECORD_PLAINTEXT) return PIGEON_ERR_TOO_LARGE;
    pigeon_session *s = st->session;
    if (!s->transport.send_on_stream) return PIGEON_ERR;

    size_t cap = msg_len + PIGEON_RECORD_OVERHEAD;
    uint8_t *rec = (uint8_t *)malloc(cap);
    if (!rec) return PIGEON_ERR;

    int rv = PIGEON_OK;
    pthread_mutex_lock(&st->send_mu);
    if (session_is_aborted(s)) {
        pigeon_record_cipher_wipe(&st->send);
        rv = PIGEON_ERR_ABORTED;
    } else if (st->send_closed) {
        rv = PIGEON_ERR;
    } else {
        size_t rec_len = 0;
        int r = pigeon_record_seal(&st->send, PIGEON_RECORD_TYPE_DATA, msg, msg_len,
                                   rec, cap, &rec_len);
        if (r == PIGEON_RECORD_ERR_EXHAUSTED) {
            rv = PIGEON_ERR_EXHAUSTED;
        } else if (r != PIGEON_RECORD_OK ||
                   s->transport.send_on_stream(s->transport.userdata, st->handle,
                                               rec, rec_len) != 0) {
            rv = PIGEON_ERR;
        }
    }
    pthread_mutex_unlock(&st->send_mu);
    free(rec); // ciphertext only
    return rv;
}

int pigeon_stream_recv(pigeon_stream *st, uint8_t *buf, size_t buf_len)
{
    if (!st || !st->session || (buf_len > 0 && !buf)) return PIGEON_ERR;
    pigeon_session *s = st->session;
    if (!s->transport.recv_on_stream) return PIGEON_ERR;

    uint8_t *frame = (uint8_t *)malloc(SESSION_FRAME_CAP);
    if (!frame) return PIGEON_ERR;

    int rv = PIGEON_ERR;
    bool abort_session = false;
    pthread_mutex_lock(&st->recv_mu);
    if (session_is_aborted(s)) {
        pigeon_record_cipher_wipe(&st->recv);
        rv = PIGEON_ERR_ABORTED;
    } else if (st->recv_error != 0) {
        rv = st->recv_error;
    } else {
        size_t got = 0;
        int t = s->transport.recv_on_stream(s->transport.userdata, st->handle,
                                            frame, SESSION_FRAME_CAP, &got);
        if (t != 0) {
            // The transport ended the stream. Only a verified close
            // record makes that a clean end (section 11.7).
            if (st->recv_closed) {
                rv = PIGEON_ERR_EOF;
            } else {
                rv = t == PIGEON_TRANSPORT_STREAM_END ? PIGEON_ERR_TRUNCATED : PIGEON_ERR_RESET;
            }
        } else if (st->recv_closed || got < PIGEON_RECORD_OVERHEAD) {
            // Bytes after a close record, or a frame too short to be a
            // record, abort the session.
            rv = PIGEON_ERR_PROTOCOL;
            abort_session = true;
        } else if (got - PIGEON_RECORD_OVERHEAD > buf_len) {
            // The caller's buffer cannot hold the message. The stream
            // cannot resynchronise past an unread record, so it stops.
            st->recv_error = PIGEON_ERR_TOO_LARGE;
            rv = PIGEON_ERR_TOO_LARGE;
        } else {
            uint8_t type = 0;
            size_t p_len = 0;
            int r = pigeon_record_open(&st->recv, frame, got, &type, buf, buf_len, &p_len);
            if (r != PIGEON_RECORD_OK) {
                rv = stream_failure_code(r);
                abort_session = true;
            } else if (type == PIGEON_RECORD_TYPE_CLOSE) {
                if (p_len != 0) {
                    rv = PIGEON_ERR_PROTOCOL;
                    abort_session = true;
                } else {
                    st->recv_closed = true;
                    rv = PIGEON_ERR_EOF;
                }
            } else {
                rv = (int)p_len;
            }
        }
    }
    pthread_mutex_unlock(&st->recv_mu);
    free(frame); // ciphertext only
    if (abort_session) session_abort(s);
    return rv;
}

int pigeon_stream_close_write(pigeon_stream *st)
{
    if (!st || !st->session) return PIGEON_ERR;
    pigeon_session *s = st->session;
    if (!s->transport.send_on_stream) return PIGEON_ERR;

    int rv = PIGEON_OK;
    pthread_mutex_lock(&st->send_mu);
    if (session_is_aborted(s)) {
        pigeon_record_cipher_wipe(&st->send);
        rv = PIGEON_ERR_ABORTED;
    } else if (!st->send_closed) {
        uint8_t rec[PIGEON_RECORD_OVERHEAD];
        size_t rec_len = 0;
        int r = pigeon_record_seal(&st->send, PIGEON_RECORD_TYPE_CLOSE, NULL, 0,
                                   rec, sizeof(rec), &rec_len);
        if (r == PIGEON_RECORD_ERR_EXHAUSTED) {
            rv = PIGEON_ERR_EXHAUSTED;
        } else if (r != PIGEON_RECORD_OK ||
                   s->transport.send_on_stream(s->transport.userdata, st->handle,
                                               rec, rec_len) != 0) {
            rv = PIGEON_ERR;
        }
        st->send_closed = true;
        if (s->transport.close_stream &&
            s->transport.close_stream(s->transport.userdata, st->handle) != 0 &&
            rv == PIGEON_OK) {
            rv = PIGEON_ERR;
        }
    }
    pthread_mutex_unlock(&st->send_mu);
    return rv;
}

int pigeon_stream_close(pigeon_stream *st)
{
    return pigeon_stream_close_write(st);
}

int pigeon_stream_reset(pigeon_stream *st)
{
    if (!st || !st->session) return PIGEON_ERR;
    pigeon_session *s = st->session;
    pthread_mutex_lock(&st->send_mu);
    st->send_closed = true;
    pthread_mutex_unlock(&st->send_mu);
    // Not under send_mu: a reset must be able to interrupt a sender that
    // is blocked in the transport.
    int rv = PIGEON_OK;
    if (s->transport.reset_stream) {
        rv = s->transport.reset_stream(s->transport.userdata, st->handle) == 0 ? PIGEON_OK : PIGEON_ERR;
    } else if (s->transport.close_stream) {
        rv = s->transport.close_stream(s->transport.userdata, st->handle) == 0 ? PIGEON_OK : PIGEON_ERR;
    }
    return rv;
}

void pigeon_stream_free(pigeon_stream *st)
{
    if (st) stream_destroy(st);
}

// --- The primary stream (section 11.4) ---

static int primary_send(pigeon_session *s, uint8_t type)
{
    int rv = PIGEON_OK;
    uint8_t rec[PIGEON_RECORD_OVERHEAD];
    size_t rec_len = 0;
    pthread_mutex_lock(&s->primary_send_mu);
    if (session_is_aborted(s)) {
        rv = PIGEON_ERR_ABORTED;
    } else if (pigeon_record_seal(&s->primary_send, type, NULL, 0,
                                  rec, sizeof(rec), &rec_len) != PIGEON_RECORD_OK ||
               s->transport.send_on_stream(s->transport.userdata, s->primary,
                                           rec, rec_len) != 0) {
        rv = PIGEON_ERR;
    }
    pthread_mutex_unlock(&s->primary_send_mu);
    return rv;
}

// Reads one primary record, which must have the given type and an empty
// body. Returns PIGEON_OK, PIGEON_ERR_SESSION_LOST if the stream ended,
// or an aborting code (the caller aborts).
static int primary_recv_empty(pigeon_session *s, uint8_t want_type)
{
    uint8_t *frame = (uint8_t *)malloc(SESSION_FRAME_CAP);
    if (!frame) return PIGEON_ERR;
    int rv = PIGEON_ERR_PROTOCOL;
    pthread_mutex_lock(&s->primary_recv_mu);
    size_t got = 0;
    if (session_is_aborted(s)) {
        rv = PIGEON_ERR_ABORTED;
    } else if (s->transport.recv_on_stream(s->transport.userdata, s->primary,
                                           frame, SESSION_FRAME_CAP, &got) != 0) {
        rv = PIGEON_ERR_SESSION_LOST;
    } else if (got == SESSION_CONFIRM_FRAME_LEN) {
        uint8_t type = 0;
        size_t p_len = 0;
        uint8_t none[1];
        int r = pigeon_record_open(&s->primary_recv, frame, got, &type, none, 0, &p_len);
        if (r != PIGEON_RECORD_OK) {
            rv = stream_failure_code(r);
        } else if (type == want_type && p_len == 0) {
            rv = PIGEON_OK;
        }
    }
    pthread_mutex_unlock(&s->primary_recv_mu);
    free(frame);
    return rv;
}

int pigeon_session_close(pigeon_session *s)
{
    if (!s) return PIGEON_ERR;
    int rv = PIGEON_OK;
    bool sent_now = false;
    pthread_mutex_lock(&s->primary_send_mu);
    if (session_is_aborted(s)) {
        rv = PIGEON_ERR_ABORTED;
    } else if (!s->primary_close_sent) {
        uint8_t rec[PIGEON_RECORD_OVERHEAD];
        size_t rec_len = 0;
        if (pigeon_record_seal(&s->primary_send, PIGEON_RECORD_TYPE_CLOSE, NULL, 0,
                               rec, sizeof(rec), &rec_len) != PIGEON_RECORD_OK ||
            s->transport.send_on_stream(s->transport.userdata, s->primary,
                                        rec, rec_len) != 0) {
            rv = PIGEON_ERR;
        }
        s->primary_close_sent = true;
        sent_now = true;
    }
    pthread_mutex_unlock(&s->primary_send_mu);
    if (sent_now && s->transport.close_stream) {
        (void)s->transport.close_stream(s->transport.userdata, s->primary);
    }
    return rv;
}

int pigeon_session_await_close(pigeon_session *s)
{
    if (!s) return PIGEON_ERR;
    int rv = primary_recv_empty(s, PIGEON_RECORD_TYPE_CLOSE);
    if (rv == PIGEON_ERR_AUTH || rv == PIGEON_ERR_PROTOCOL || rv == PIGEON_ERR_EXHAUSTED) {
        session_abort(s);
    }
    return rv;
}

// --- Construction and teardown ---

static bool datagram_defs_valid(const pigeon_dgchannel_def *defs, size_t count)
{
    if (count > PIGEON_MAX_DATAGRAM_CHANNELS || (count > 0 && !defs)) return false;
    for (size_t i = 0; i < count; i++) {
        if (defs[i].channel_id == 0) return false; // reserved
        size_t nl = 0;
        while (nl < PIGEON_MAX_NAME_LEN && defs[i].name[nl] != '\0') nl++;
        if (nl == 0 || nl == PIGEON_MAX_NAME_LEN) return false;
        for (size_t j = 0; j < i; j++) {
            if (defs[j].channel_id == defs[i].channel_id) return false;
        }
    }
    return true;
}

static void session_destroy(pigeon_session *s)
{
    pthread_mutex_destroy(&s->masters_mu);
    pthread_mutex_destroy(&s->primary_send_mu);
    pthread_mutex_destroy(&s->primary_recv_mu);
    pthread_mutex_destroy(&s->open_mu);
    pthread_mutex_destroy(&s->accept_mu);
    pthread_mutex_destroy(&s->dg_send_mu);
    pthread_mutex_destroy(&s->dg_recv_mu);
    sodium_memzero(s, sizeof(*s));
    free(s);
}

int pigeon_session_new_from_masters(const pigeon_session_masters_args *a,
                                    pigeon_session **out)
{
    if (!a || !out) return PIGEON_ERR;
    *out = NULL;
    if (a->role != PIGEON_RECORD_ROLE_INITIATOR && a->role != PIGEON_RECORD_ROLE_RESPONDER) {
        return PIGEON_ERR;
    }
    if (!a->send_master || !a->recv_master || !a->transport || !a->primary) return PIGEON_ERR;
    if (!a->transport->send_on_stream || !a->transport->recv_on_stream) return PIGEON_ERR;
    if (!datagram_defs_valid(a->datagrams, a->datagram_count)) return PIGEON_ERR;
    if (sodium_init() < 0) return PIGEON_ERR;

    pigeon_session *s = (pigeon_session *)calloc(1, sizeof(*s));
    if (!s) return PIGEON_ERR;
    pthread_mutex_init(&s->masters_mu, NULL);
    pthread_mutex_init(&s->primary_send_mu, NULL);
    pthread_mutex_init(&s->primary_recv_mu, NULL);
    pthread_mutex_init(&s->open_mu, NULL);
    pthread_mutex_init(&s->accept_mu, NULL);
    pthread_mutex_init(&s->dg_send_mu, NULL);
    pthread_mutex_init(&s->dg_recv_mu, NULL);
    atomic_init(&s->aborted, false);
    atomic_init(&s->dg_dropped, 0);

    s->role = a->role;
    s->peer_role = a->role == PIGEON_RECORD_ROLE_INITIATOR ? PIGEON_RECORD_ROLE_RESPONDER
                                                           : PIGEON_RECORD_ROLE_INITIATOR;
    memcpy(s->send_master, a->send_master, PIGEON_RECORD_KEY_LEN);
    memcpy(s->recv_master, a->recv_master, PIGEON_RECORD_KEY_LEN);
    s->transport = *a->transport;
    s->primary = a->primary;
    s->next_stream_number = PIGEON_RECORD_FIRST_STREAM_NUMBER;
    pigeon_record_window_init(&s->seen, PIGEON_RECORD_STREAM_NUMBER_WINDOW);
    pigeon_record_window_init(&s->dg_window, PIGEON_RECORD_DATAGRAM_WINDOW);
    s->dg_next_seq = 0;
    s->dg_next_msg_id = SESSION_FIRST_MSG_ID;
    s->max_dg_payload = SESSION_DEFAULT_MAX_DATAGRAM_PAYLOAD;
    for (size_t i = 0; i < a->datagram_count; i++) s->datagrams[i] = a->datagrams[i];
    s->datagram_count = a->datagram_count;

    // The primary stream is O = initiator, N = 0 on both sides.
    if (pigeon_record_stream_ciphers(s->send_master, s->recv_master,
                                     PIGEON_RECORD_ROLE_INITIATOR,
                                     PIGEON_RECORD_PRIMARY_STREAM_NUMBER,
                                     &s->primary_send, &s->primary_recv) != PIGEON_RECORD_OK ||
        pigeon_record_datagram_key(s->send_master, s->dg_send_key) != PIGEON_RECORD_OK ||
        pigeon_record_datagram_key(s->recv_master, s->dg_recv_key) != PIGEON_RECORD_OK) {
        session_destroy(s);
        return PIGEON_ERR;
    }

    // Key confirmation (section 7). The initiator's first record on the
    // primary stream is the confirm record. The responder reads nothing
    // else until it verifies, and builds no session if it does not.
    int rv;
    if (s->role == PIGEON_RECORD_ROLE_INITIATOR) {
        rv = primary_send(s, PIGEON_RECORD_TYPE_DATA);
    } else {
        rv = primary_recv_empty(s, PIGEON_RECORD_TYPE_DATA) == PIGEON_OK ? PIGEON_OK
                                                                         : PIGEON_ERR_HANDSHAKE;
    }
    if (rv != PIGEON_OK) {
        session_destroy(s);
        return rv;
    }
    *out = s;
    return PIGEON_OK;
}

int pigeon_session_new(const pigeon_session_args *args, pigeon_session **out)
{
    if (!args || !args->handshake || !out) return PIGEON_ERR;
    *out = NULL;
    bool initiator = false;
    if (pigeon_noise_result_is_initiator(args->handshake, &initiator) != PIGEON_NOISE_OK) {
        return PIGEON_ERR;
    }
    uint8_t send_master[PIGEON_RECORD_KEY_LEN];
    uint8_t recv_master[PIGEON_RECORD_KEY_LEN];
    if (pigeon_noise_result_take_split_keys(args->handshake, send_master, recv_master) !=
        PIGEON_NOISE_OK) {
        return PIGEON_ERR; // a handshake result builds at most one session
    }
    pigeon_session_masters_args m = {
        .role = initiator ? PIGEON_RECORD_ROLE_INITIATOR : PIGEON_RECORD_ROLE_RESPONDER,
        .send_master = send_master,
        .recv_master = recv_master,
        .transport = args->transport,
        .primary = args->primary,
        .datagrams = args->datagrams,
        .datagram_count = args->datagram_count,
    };
    int rv = pigeon_session_new_from_masters(&m, out);
    sodium_memzero(send_master, sizeof(send_master));
    sodium_memzero(recv_master, sizeof(recv_master));
    return rv;
}

void pigeon_session_free(pigeon_session *s)
{
    if (!s) return;
    for (size_t i = 0; i < PIGEON_SESSION_MAX_INCOMING; i++) {
        if (s->incoming[i]) {
            transport_reset(s, s->incoming[i]->handle);
            stream_destroy(s->incoming[i]);
            s->incoming[i] = NULL;
        }
    }
    if (s->owner) {
        if (s->owner_close) s->owner_close(s->owner);
        if (s->owner_free) s->owner_free(s->owner);
        s->owner = NULL;
    }
    session_destroy(s); // wipes every key with the struct
}

bool pigeon_session_aborted(const pigeon_session *s)
{
    return s ? session_is_aborted(s) : true;
}

uint64_t pigeon_session_datagrams_dropped(const pigeon_session *s)
{
    return s ? (uint64_t)atomic_load(&((pigeon_session *)s)->dg_dropped) : 0;
}

int pigeon_session_set_max_datagram_payload(pigeon_session *s, size_t max)
{
    if (!s || max <= PIGEON_RECORD_DATAGRAM_OVERHEAD) return PIGEON_ERR;
    pthread_mutex_lock(&s->dg_send_mu);
    s->max_dg_payload = max;
    pthread_mutex_unlock(&s->dg_send_mu);
    return PIGEON_OK;
}

// --- Datagrams (section 12) ---

int pigeon_session_get_datagram(pigeon_session *s, const char *name, pigeon_datagram *out)
{
    if (!s || !name || !out) return PIGEON_ERR;
    for (size_t i = 0; i < s->datagram_count; i++) {
        if (strcmp(s->datagrams[i].name, name) == 0) {
            memset(out, 0, sizeof(*out));
            out->session = s;
            out->channel_id = s->datagrams[i].channel_id;
            memcpy(out->name, s->datagrams[i].name, sizeof(out->name));
            return PIGEON_OK;
        }
    }
    return PIGEON_ERR;
}

static bool datagram_channel_declared(const pigeon_session *s, uint64_t channel_id)
{
    for (size_t i = 0; i < s->datagram_count; i++) {
        if (s->datagrams[i].channel_id == channel_id) return true;
    }
    return false;
}

int pigeon_datagram_send(pigeon_datagram *d, const uint8_t *payload, size_t payload_len)
{
    if (!d || !d->session || (payload_len > 0 && !payload)) return PIGEON_ERR;
    pigeon_session *s = d->session;
    if (!s->transport.send_datagram) return PIGEON_ERR;

    // Reserve a contiguous run of sequence numbers (and a message ID for
    // a split message) under the lock, then seal and send without it.
    uint8_t key[PIGEON_RECORD_KEY_LEN];
    uint64_t first_seq = 0;
    uint32_t msg_id = 0;
    size_t chunk_max = 0;
    size_t total = 0;
    int rv = PIGEON_OK;
    pthread_mutex_lock(&s->dg_send_mu);
    chunk_max = s->max_dg_payload - PIGEON_RECORD_DATAGRAM_OVERHEAD;
    total = payload_len <= chunk_max ? 1 : (payload_len + chunk_max - 1) / chunk_max;
    if (session_is_aborted(s)) {
        rv = PIGEON_ERR_ABORTED;
    } else if (total > PIGEON_RECORD_DATAGRAM_MAX_PARTS) {
        rv = PIGEON_ERR_TOO_LARGE;
    } else if ((uint64_t)total > PIGEON_RECORD_COUNTER_RESERVED - s->dg_next_seq) {
        rv = PIGEON_ERR_EXHAUSTED; // a part would need sequence 2^64-1
    } else {
        first_seq = s->dg_next_seq;
        s->dg_next_seq += total;
        if (total > 1) {
            msg_id = s->dg_next_msg_id++;
            if (s->dg_next_msg_id == 0) s->dg_next_msg_id = SESSION_FIRST_MSG_ID;
        }
        memcpy(key, s->dg_send_key, sizeof(key));
    }
    pthread_mutex_unlock(&s->dg_send_mu);
    if (rv != PIGEON_OK) return rv;

    size_t cap = chunk_max + PIGEON_RECORD_DATAGRAM_OVERHEAD;
    uint8_t *wire = (uint8_t *)malloc(cap);
    if (!wire) {
        sodium_memzero(key, sizeof(key));
        return PIGEON_ERR;
    }
    for (size_t i = 0; i < total && rv == PIGEON_OK; i++) {
        size_t start = i * chunk_max;
        size_t len = payload_len - start < chunk_max ? payload_len - start : chunk_max;
        pigeon_record_datagram_header hdr = {
            .channel_id = d->channel_id,
            .msg_id = msg_id,
            .index = (uint16_t)i,
            .total = (uint16_t)total,
        };
        size_t wire_len = 0;
        if (pigeon_record_datagram_seal(key, first_seq + i, &hdr,
                                        len > 0 ? payload + start : NULL, len,
                                        wire, cap, &wire_len) != PIGEON_RECORD_OK ||
            s->transport.send_datagram(s->transport.userdata, wire, wire_len) != 0) {
            rv = PIGEON_ERR;
        }
    }
    sodium_memzero(key, sizeof(key));
    free(wire); // ciphertext only
    return rv;
}

int pigeon_datagram_recv(pigeon_datagram *d, uint8_t *buf, size_t buf_len,
                         pigeon_datagram_part *part)
{
    if (!d || !d->session || !part || (buf_len > 0 && !buf)) return PIGEON_ERR;
    pigeon_session *s = d->session;
    if (!s->transport.recv_datagram) return PIGEON_ERR;

    uint8_t *in = (uint8_t *)malloc(SESSION_DATAGRAM_CAP);
    if (!in) return PIGEON_ERR;
    int rv = PIGEON_ERR;
    for (;;) {
        size_t got = 0;
        if (s->transport.recv_datagram(s->transport.userdata, in, SESSION_DATAGRAM_CAP, &got) != 0) {
            rv = PIGEON_ERR;
            break;
        }
        pigeon_record_datagram_header hdr;
        size_t chunk_len = 0;
        pthread_mutex_lock(&s->dg_recv_mu);
        bool aborted = session_is_aborted(s);
        int r = aborted ? PIGEON_RECORD_ERR_ARGUMENT
                        : pigeon_record_datagram_open(s->dg_recv_key, &s->dg_window, in, got,
                                                      &hdr, buf, buf_len, &chunk_len);
        pthread_mutex_unlock(&s->dg_recv_mu);
        if (aborted) { rv = PIGEON_ERR_ABORTED; break; }
        if (r == PIGEON_RECORD_ERR_ARGUMENT) { rv = PIGEON_ERR_TOO_LARGE; break; }
        if (r != PIGEON_RECORD_OK || !datagram_channel_declared(s, hdr.channel_id)) {
            atomic_fetch_add(&s->dg_dropped, 1);
            continue; // dropped silently and counted (section 12.5)
        }
        if (hdr.channel_id != d->channel_id) { rv = PIGEON_ERR_WRONG_CHANNEL; break; }
        part->msg_id = hdr.msg_id;
        part->index = hdr.index;
        part->total = hdr.total;
        rv = (int)chunk_len;
        break;
    }
    free(in);
    return rv;
}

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


// --- Protocol v1 legacy context ---


// Protocol v1 code kept for the not-yet-migrated v1 callers: the legacy
// single-stream pigeon_ctx API and the v1 datagram framing. Declared in
// the internal v1_internal.h, never in a public header (🎯T73 decision
// 7). Deleted with the rest of v1 by 🎯T73.4-🎯T73.8.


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


// --- Connection and framing ---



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

// Magic bytes and version for PairingRecord serialisation.
#define PIGEON_PR_MAGIC0 0x50u /* 'P' */
#define PIGEON_PR_MAGIC1 0x47u /* 'G' */
#define PIGEON_PR_MAGIC2 0x52u /* 'R' */
#define PIGEON_PR_VERSION 1u

int pigeon_v1_pairing_record_serialize(const pigeon_v1_pairing_record *rec,
                                    uint8_t *buf, size_t buf_len)
{
    if (buf_len < PIGEON_V1_PAIRING_RECORD_SIZE) return -1;

    buf[0] = PIGEON_PR_MAGIC0;
    buf[1] = PIGEON_PR_MAGIC1;
    buf[2] = PIGEON_PR_MAGIC2;
    buf[3] = PIGEON_PR_VERSION;

    memcpy(buf +   4, rec->peer_instance_id,  64);
    memcpy(buf +  68, rec->relay_url,         256);
    memcpy(buf + 324, rec->local_private_key,  32);
    memcpy(buf + 356, rec->local_public_key,   32);
    memcpy(buf + 388, rec->peer_public_key,    32);

    return PIGEON_V1_PAIRING_RECORD_SIZE;
}

int pigeon_v1_pairing_record_deserialize(pigeon_v1_pairing_record *rec,
                                      const uint8_t *buf, size_t buf_len)
{
    if (buf_len < PIGEON_V1_PAIRING_RECORD_SIZE) return -1;
    if (buf[0] != PIGEON_PR_MAGIC0 ||
        buf[1] != PIGEON_PR_MAGIC1 ||
        buf[2] != PIGEON_PR_MAGIC2) return -1;
    if (buf[3] != PIGEON_PR_VERSION) return -1;

    memcpy(rec->peer_instance_id,  buf +   4,  64);
    memcpy(rec->relay_url,         buf +  68, 256);
    memcpy(rec->local_private_key, buf + 324,  32);
    memcpy(rec->local_public_key,  buf + 356,  32);
    memcpy(rec->peer_public_key,   buf + 388,  32);

    return PIGEON_V1_PAIRING_RECORD_SIZE;
}

// --- v1 activation (🎯T73.4 replaces it) ---

// derive_session_channel mirrors crypto.PairingRecord.DeriveChannel
// (Go): two HKDF-SHA256 expansions from the X25519 shared secret,
// using `send_info` / `recv_info` as separate KDF context labels.
// Writes 32-byte send/recv keys into out_send/out_recv. Returns 0 on
// success.
static int derive_session_channel(const pigeon_v1_pairing_record *rec,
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
                                const pigeon_v1_pairing_record *record,
                                const pigeon_dgchannel_def *datagrams,
                                size_t datagram_count,
                                pigeon_session **out_session)
{
    if (!out_session) return -1;
    *out_session = NULL;
    if (!transport || !primary_handle || !peer_instance_id || !record) return -1;
    if (!transport->send_on_stream || !transport->recv_on_stream) return -1;
    if (device_id == NULL || device_id[0] == '\0') return -1;

    // Under T45 the relay's "ok" ack means this QUIC connection is
    // already bridged end-to-end onto a backend listen, so the primary
    // is a clean pipe straight to the backend. Its first message is the
    // v1 auth_request.
    pigeon_client_machine cm;
    uint8_t session_nonce[PIGEON_AUTH_NONCE_LEN];
    if (pigeon_run_client_activation(transport, primary_handle,
                                     device_id, /*route=*/"", &cm,
                                     NULL, 0, session_nonce) != 0) {
        return -1;
    }

    // v1 key derivation from the pairing record (🎯T73.4 replaces it
    // with the session handshake). The derived keys become the record
    // layer's directional masters: send=client->backend,
    // recv=backend->client. The client is the initiator.
    uint8_t send_key[32], recv_key[32];
    const char send_info[] = "client->backend";
    const char recv_info[] = "backend->client";
    int rv = derive_session_channel(record,
                                    (const uint8_t *)send_info, sizeof(send_info) - 1,
                                    (const uint8_t *)recv_info, sizeof(recv_info) - 1,
                                    session_nonce, send_key, recv_key);
    if (rv == 0) {
        pigeon_session_masters_args m = {
            .role = PIGEON_RECORD_ROLE_INITIATOR,
            .send_master = send_key,
            .recv_master = recv_key,
            .transport = transport,
            .primary = primary_handle,
            .datagrams = datagrams,
            .datagram_count = datagram_count,
        };
        rv = pigeon_session_new_from_masters(&m, out_session) == PIGEON_OK ? 0 : -1;
    }
    pigeon_secure_zero(send_key, sizeof(send_key));
    pigeon_secure_zero(recv_key, sizeof(recv_key));
    return rv;
}

// --- Pairing pipe ---

int pigeon_pairing_pipe_connect(pigeon_pairing_pipe *out,
                                const pigeon_transport *transport,
                                pigeon_stream_handle *primary)
{
    if (!out || !transport || !primary) return -1;
    if (!transport->send_on_stream || !transport->recv_on_stream) return -1;
    memset(out, 0, sizeof(*out));
    out->transport = *transport;
    out->primary = primary;
    // v1 arrival marker: an empty message that lets the acceptor's
    // listen worker know a client is bridged onto it.
    return transport->send_on_stream(transport->userdata, primary, NULL, 0) == 0 ? 0 : -1;
}

int pigeon_pairing_pipe_send(const pigeon_pairing_pipe *p,
                             const uint8_t *msg, size_t len)
{
    if (!p || !p->primary || (len > 0 && !msg)) return -1;
    return p->transport.send_on_stream(p->transport.userdata, p->primary, msg, len) == 0 ? 0 : -1;
}

int pigeon_pairing_pipe_recv(const pigeon_pairing_pipe *p,
                             uint8_t *buf, size_t buf_len)
{
    if (!p || !p->primary || (buf_len > 0 && !buf)) return -1;
    size_t got = 0;
    if (p->transport.recv_on_stream(p->transport.userdata, p->primary, buf, buf_len, &got) != 0) {
        return -1;
    }
    return got > (size_t)INT32_MAX ? -1 : (int)got;
}

// --- Pairing driver FSM (generated-machine stepping) ---



// The generated step()/handle_message() return 1 when a transition fired.
static int step_ok(int rv)
{
	return rv == 1 ? 0 : -1;
}

// --- Responder ---

int pigeon_pair_driver_responder_setup(pigeon_responder_machine *m)
{
	if (!m) return -1;
	if (step_ok(pigeon_responder_step(m, PIGEON_PAIRINGCEREMONY_EVENT_PAIR_BEGIN)) != 0) return -1;
	return step_ok(pigeon_responder_step(m, PIGEON_PAIRINGCEREMONY_EVENT_RELAY_REGISTERED));
}

int pigeon_pair_driver_responder_on_message1(pigeon_responder_machine *m)
{
	if (!m) return -1;
	return step_ok(pigeon_responder_handle_message(m, PIGEON_PAIRINGCEREMONY_MSG_MESSAGE1));
}

int pigeon_pair_driver_responder_on_confirm(pigeon_responder_machine *m)
{
	if (!m) return -1;
	return step_ok(pigeon_responder_handle_message(m, PIGEON_PAIRINGCEREMONY_MSG_CONFIRM));
}

int pigeon_pair_driver_responder_user_verdict(pigeon_responder_machine *m, bool accept)
{
	if (!m) return -1;
	return step_ok(pigeon_responder_step(m, accept ? PIGEON_PAIRINGCEREMONY_EVENT_USER_ACCEPT
	                                               : PIGEON_PAIRINGCEREMONY_EVENT_USER_REJECT));
}

int pigeon_pair_driver_responder_peer_verdict(pigeon_responder_machine *m, bool accept)
{
	if (!m) return -1;
	return step_ok(pigeon_responder_handle_message(
		m, accept ? PIGEON_PAIRINGCEREMONY_MSG_ACCEPT_TO_RESPONDER
		          : PIGEON_PAIRINGCEREMONY_MSG_REJECT_TO_RESPONDER));
}

int pigeon_pair_driver_responder_abort(pigeon_responder_machine *m)
{
	if (!m) return -1;
	return step_ok(pigeon_responder_step(m, PIGEON_PAIRINGCEREMONY_EVENT_ABORT));
}

// --- Initiator ---

int pigeon_pair_driver_initiator_setup(pigeon_initiator_machine *m)
{
	if (!m) return -1;
	return step_ok(pigeon_initiator_step(m, PIGEON_PAIRINGCEREMONY_EVENT_TOKEN_ACCEPTED));
}

int pigeon_pair_driver_initiator_before_message1(pigeon_initiator_machine *m)
{
	if (!m) return -1;
	return step_ok(pigeon_initiator_step(m, PIGEON_PAIRINGCEREMONY_EVENT_RELAY_CONNECTED));
}

int pigeon_pair_driver_initiator_on_message2(pigeon_initiator_machine *m)
{
	if (!m) return -1;
	return step_ok(pigeon_initiator_handle_message(m, PIGEON_PAIRINGCEREMONY_MSG_MESSAGE2));
}

int pigeon_pair_driver_initiator_user_verdict(pigeon_initiator_machine *m, bool accept)
{
	if (!m) return -1;
	return step_ok(pigeon_initiator_step(m, accept ? PIGEON_PAIRINGCEREMONY_EVENT_USER_ACCEPT
	                                               : PIGEON_PAIRINGCEREMONY_EVENT_USER_REJECT));
}

int pigeon_pair_driver_initiator_peer_verdict(pigeon_initiator_machine *m, bool accept)
{
	if (!m) return -1;
	return step_ok(pigeon_initiator_handle_message(
		m, accept ? PIGEON_PAIRINGCEREMONY_MSG_ACCEPT_TO_INITIATOR
		          : PIGEON_PAIRINGCEREMONY_MSG_REJECT_TO_INITIATOR));
}

int pigeon_pair_driver_initiator_abort(pigeon_initiator_machine *m)
{
	if (!m) return -1;
	return step_ok(pigeon_initiator_step(m, PIGEON_PAIRINGCEREMONY_EVENT_ABORT));
}

int pigeon_pair_driver_replay_happy_path(void)
{
	pigeon_responder_machine res;
	pigeon_initiator_machine ini;

	pigeon_responder_machine_init(&res);
	pigeon_initiator_machine_init(&ini);

	// The order the two drivers reach each step over a real connection.
	if (pigeon_pair_driver_responder_setup(&res) != 0) return -1;
	if (pigeon_pair_driver_initiator_setup(&ini) != 0) return -1;
	if (pigeon_pair_driver_initiator_before_message1(&ini) != 0) return -1;
	if (pigeon_pair_driver_responder_on_message1(&res) != 0) return -1;
	if (pigeon_pair_driver_initiator_on_message2(&ini) != 0) return -1;
	if (pigeon_pair_driver_responder_on_confirm(&res) != 0) return -1;
	if (pigeon_pair_driver_responder_user_verdict(&res, true) != 0) return -1;
	if (pigeon_pair_driver_initiator_user_verdict(&ini, true) != 0) return -1;
	if (pigeon_pair_driver_initiator_peer_verdict(&ini, true) != 0) return -1;
	if (pigeon_pair_driver_responder_peer_verdict(&res, true) != 0) return -1;
	if (res.state != PIGEON_RESPONDER_PAIRED) return -1;
	if (ini.state != PIGEON_INITIATOR_PAIRED) return -1;
	return 0;
}

// --- Pairing ceremony driver ---


// Protocol v2 pairing (docs/protocol-v2.md sections 3, 6-9, 11.4, 14):
// the token, the Noise_IKpsk2 "pair" handshake on the bridged primary
// stream, the confirm record, the confirmation code, the verdict and
// close records, and the stored pairing record.
//
// 🎯T60.4: the transition SSoT is protocol/pairing.yaml →
// pairingceremony_gen.c. This file performs wire I/O and cryptography;
// every step of the generated machines goes through
// pairing_driver_fsm.c (also replayed by conformance tests).



// --- Layouts ---

// Token (section 8.2): version || static || psk || LE64(expiry) ||
// N || P || U || relay URL.
#define TOKEN_VERSION_OFFSET  0
#define TOKEN_STATIC_OFFSET   1
#define TOKEN_PSK_OFFSET      (TOKEN_STATIC_OFFSET + PIGEON_NOISE_KEY_LEN)
#define TOKEN_EXPIRY_OFFSET   (TOKEN_PSK_OFFSET + PIGEON_NOISE_PSK_LEN)
#define TOKEN_EXPIRY_LEN      8
#define TOKEN_RELAY_ID_LEN_OFFSET (TOKEN_EXPIRY_OFFSET + TOKEN_EXPIRY_LEN)
#define TOKEN_RELAY_ID_OFFSET (TOKEN_RELAY_ID_LEN_OFFSET + 1)
#define TOKEN_FIXED_LEN       (TOKEN_RELAY_ID_OFFSET + 1) // 75: all but the two strings

_Static_assert(TOKEN_FIXED_LEN == 75, "token fixed fields are 75 bytes");
_Static_assert(TOKEN_FIXED_LEN + PIGEON_PAIRING_RELAY_ID_MAX + PIGEON_PAIRING_RELAY_URL_MAX ==
                   PIGEON_PAIRING_TOKEN_MAX_LEN,
               "token maximum length");

// Printable ASCII for the relay instance ID.
#define TOKEN_ID_CHAR_MIN 0x21
#define TOKEN_ID_CHAR_MAX 0x7E

// The longest token text (no NUL).
#define TOKEN_TEXT_MAX_LEN (PIGEON_PAIRING_TOKEN_TEXT_CAP - 1)

// Stored record (section 9).
static const uint8_t k_record_magic[] = {'P', 'G', 'R'};
#define RECORD_MAGIC_LEN       3
#define RECORD_VERSION_OFFSET  RECORD_MAGIC_LEN
#define RECORD_ROLE_OFFSET     (RECORD_VERSION_OFFSET + 1)
#define RECORD_LOCAL_OFFSET    (RECORD_ROLE_OFFSET + 1)
#define RECORD_PEER_OFFSET     (RECORD_LOCAL_OFFSET + PIGEON_NOISE_KEY_LEN)
#define RECORD_PEER_ID_OFFSET  (RECORD_PEER_OFFSET + PIGEON_NOISE_KEY_LEN)
#define RECORD_SECRET_OFFSET   (RECORD_PEER_ID_OFFSET + PIGEON_INSTANCE_ID_LEN)
#define RECORD_URL_LEN_OFFSET  (RECORD_SECRET_OFFSET + PIGEON_NOISE_PSK_LEN)
#define RECORD_URL_OFFSET      (RECORD_URL_LEN_OFFSET + 1)

_Static_assert(RECORD_URL_OFFSET == PIGEON_PAIRING_RECORD_MIN_LEN, "record fixed fields are 124 bytes");
_Static_assert(RECORD_URL_OFFSET + PIGEON_PAIRING_RELAY_URL_MAX == PIGEON_PAIRING_RECORD_MAX_LEN,
               "record maximum length");

// Handshake messages for the pairing purpose (section 6.7): message 1
// has an empty payload; message 2 carries the 32-byte pairing secret.
#define PAIR_SECRET_LEN    PIGEON_NOISE_PSK_LEN
#define PAIR_MESSAGE1_LEN  PIGEON_NOISE_MESSAGE1_OVERHEAD
#define PAIR_MESSAGE2_LEN  (PIGEON_NOISE_MESSAGE2_OVERHEAD + PAIR_SECRET_LEN)

_Static_assert(PAIR_MESSAGE1_LEN == 96, "pairing message 1 is 96 bytes");
_Static_assert(PAIR_MESSAGE2_LEN == 80, "pairing message 2 is 80 bytes");

// Primary-stream records (sections 7, 8.6, 11.4).
#define PAIR_CONFIRM_LEN        PIGEON_RECORD_OVERHEAD // data, empty
#define PAIR_VERDICT_LEN        1
#define PAIR_VERDICT_RECORD_LEN (PIGEON_RECORD_OVERHEAD + PAIR_VERDICT_LEN)
#define PAIR_CLOSE_LEN          PIGEON_RECORD_OVERHEAD // close, empty
#define PAIR_VERDICT_ACCEPT     0x01
#define PAIR_VERDICT_REJECT     0x00

// Every frame of the ceremony fits; a larger one is refused by the
// transport (which never allocates more) and aborts the ceremony.
#define PAIR_FRAME_CAP 128

// Prologue (section 6.3): "pigeon/v2" || "pair" || P.
static const char k_prologue_version[] = "pigeon/v2";
static const char k_prologue_purpose[] = "pair";
#define PAIR_PROLOGUE_MAX \
    (sizeof(k_prologue_version) - 1 + sizeof(k_prologue_purpose) - 1 + PIGEON_PAIRING_RELAY_ID_MAX)

// Confirmation code (section 8.5).
static const char k_code_label[] = "pigeon/v2/pair-code";
#define PAIR_CODE_MODULUS 1000000u

// --- Token ---

struct pigeon_pairing_token {
    uint8_t         responder_static[PIGEON_NOISE_KEY_LEN];
    uint64_t        expiry;
    char            relay_instance_id[PIGEON_PAIRING_RELAY_ID_MAX + 1];
    char            relay_url[PIGEON_PAIRING_RELAY_URL_MAX + 1];

    // The psk and its single-use flag (section 8.4), under one lock so a
    // ceremony copying the psk never races the consume that wipes it.
    pthread_mutex_t mu;
    uint8_t         psk[PIGEON_NOISE_PSK_LEN];
    bool            used;
};

static uint64_t pairing_now(void)
{
    time_t t = time(NULL);
    return t < 0 ? 0 : (uint64_t)t;
}

static bool relay_id_valid(const char *id, size_t len)
{
    if (len < 1 || len > PIGEON_PAIRING_RELAY_ID_MAX) return false;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)id[i];
        if (c < TOKEN_ID_CHAR_MIN || c > TOKEN_ID_CHAR_MAX) return false;
    }
    return true;
}

static bool relay_url_valid(const char *url, size_t len, size_t min_len)
{
    if (len < min_len || len > PIGEON_PAIRING_RELAY_URL_MAX) return false;
    if (memchr(url, 0x00, len) != NULL) return false;
    return pigeon_record_utf8_valid((const uint8_t *)url, len);
}

static pigeon_pairing_token *token_alloc(void)
{
    pigeon_pairing_token *t = (pigeon_pairing_token *)calloc(1, sizeof(*t));
    if (!t) return NULL;
    pthread_mutex_init(&t->mu, NULL);
    return t;
}

int pigeon_pairing_token_new(const pigeon_pairing_token_args *a, pigeon_pairing_token **out)
{
    if (!out) return PIGEON_ERR;
    *out = NULL;
    if (!a || !a->responder_static_public || !a->relay_instance_id || !a->relay_url) return PIGEON_ERR;
    size_t id_len = strnlen(a->relay_instance_id, PIGEON_PAIRING_RELAY_ID_MAX + 1);
    size_t url_len = strnlen(a->relay_url, PIGEON_PAIRING_RELAY_URL_MAX + 1);
    if (!relay_id_valid(a->relay_instance_id, id_len)) return PIGEON_ERR_MALFORMED;
    if (!relay_url_valid(a->relay_url, url_len, 1)) return PIGEON_ERR_MALFORMED;
    if (sodium_init() < 0) return PIGEON_ERR;

    pigeon_pairing_token *t = token_alloc();
    if (!t) return PIGEON_ERR;
    memcpy(t->responder_static, a->responder_static_public, PIGEON_NOISE_KEY_LEN);
    randombytes_buf(t->psk, sizeof(t->psk));
    t->expiry = a->expiry;
    memcpy(t->relay_instance_id, a->relay_instance_id, id_len);
    memcpy(t->relay_url, a->relay_url, url_len);
    *out = t;
    return PIGEON_OK;
}

int pigeon_pairing_token_decode(const uint8_t *in, size_t in_len, pigeon_pairing_token **out)
{
    if (!out) return PIGEON_ERR;
    *out = NULL;
    if (!in) return PIGEON_ERR;
    if (in_len < PIGEON_PAIRING_TOKEN_MIN_LEN || in_len > PIGEON_PAIRING_TOKEN_MAX_LEN) {
        return PIGEON_ERR_MALFORMED;
    }
    if (in[TOKEN_VERSION_OFFSET] != PIGEON_PAIRING_TOKEN_VERSION) return PIGEON_ERR_MALFORMED;

    size_t id_len = in[TOKEN_RELAY_ID_LEN_OFFSET];
    if (TOKEN_RELAY_ID_OFFSET + id_len + 1 > in_len) return PIGEON_ERR_MALFORMED;
    const char *id = (const char *)in + TOKEN_RELAY_ID_OFFSET;
    if (!relay_id_valid(id, id_len)) return PIGEON_ERR_MALFORMED;

    size_t url_len_offset = TOKEN_RELAY_ID_OFFSET + id_len;
    size_t url_len = in[url_len_offset];
    // Exact length: no trailing bytes.
    if (url_len_offset + 1 + url_len != in_len) return PIGEON_ERR_MALFORMED;
    const char *url = (const char *)in + url_len_offset + 1;
    if (!relay_url_valid(url, url_len, 1)) return PIGEON_ERR_MALFORMED;

    pigeon_pairing_token *t = token_alloc();
    if (!t) return PIGEON_ERR;
    memcpy(t->responder_static, in + TOKEN_STATIC_OFFSET, PIGEON_NOISE_KEY_LEN);
    memcpy(t->psk, in + TOKEN_PSK_OFFSET, PIGEON_NOISE_PSK_LEN);
    t->expiry = pigeon_record_get_le64(in + TOKEN_EXPIRY_OFFSET);
    memcpy(t->relay_instance_id, id, id_len);
    memcpy(t->relay_url, url, url_len);
    *out = t;
    return PIGEON_OK;
}

int pigeon_pairing_token_decode_text(const char *text, size_t text_len, pigeon_pairing_token **out)
{
    if (!out) return PIGEON_ERR;
    *out = NULL;
    if (!text) return PIGEON_ERR;
    if (text_len == 0 || text_len > TOKEN_TEXT_MAX_LEN) return PIGEON_ERR_MALFORMED;
    if (sodium_init() < 0) return PIGEON_ERR;

    // libsodium rejects characters outside the alphabet (ignore = NULL
    // stops at the first one, caught by the end check), padding, and
    // non-canonical encodings (nonzero trailing bits).
    uint8_t bin[PIGEON_PAIRING_TOKEN_MAX_LEN];
    size_t bin_len = 0;
    const char *end = NULL;
    int rv = PIGEON_ERR_MALFORMED;
    if (sodium_base642bin(bin, sizeof(bin), text, text_len, NULL, &bin_len, &end,
                          sodium_base64_VARIANT_URLSAFE_NO_PADDING) == 0 &&
        end == text + text_len) {
        rv = pigeon_pairing_token_decode(bin, bin_len, out);
    }
    sodium_memzero(bin, sizeof(bin));
    return rv;
}

static size_t token_encoded_len(const pigeon_pairing_token *t)
{
    return TOKEN_FIXED_LEN + strlen(t->relay_instance_id) + strlen(t->relay_url);
}

int pigeon_pairing_token_encode(const pigeon_pairing_token *t,
                                uint8_t *out, size_t out_cap, size_t *out_len)
{
    if (!t || !out || !out_len) return PIGEON_ERR;
    size_t id_len = strlen(t->relay_instance_id);
    size_t url_len = strlen(t->relay_url);
    size_t len = token_encoded_len(t);
    if (out_cap < len) return PIGEON_ERR_TOO_LARGE;

    pigeon_pairing_token *mt = (pigeon_pairing_token *)t;
    pthread_mutex_lock(&mt->mu);
    bool used = mt->used;
    if (!used) memcpy(out + TOKEN_PSK_OFFSET, mt->psk, PIGEON_NOISE_PSK_LEN);
    pthread_mutex_unlock(&mt->mu);
    if (used) return PIGEON_ERR_TOKEN_USED;

    out[TOKEN_VERSION_OFFSET] = PIGEON_PAIRING_TOKEN_VERSION;
    memcpy(out + TOKEN_STATIC_OFFSET, t->responder_static, PIGEON_NOISE_KEY_LEN);
    pigeon_record_put_le64(out + TOKEN_EXPIRY_OFFSET, t->expiry);
    out[TOKEN_RELAY_ID_LEN_OFFSET] = (uint8_t)id_len;
    memcpy(out + TOKEN_RELAY_ID_OFFSET, t->relay_instance_id, id_len);
    out[TOKEN_RELAY_ID_OFFSET + id_len] = (uint8_t)url_len;
    memcpy(out + TOKEN_RELAY_ID_OFFSET + id_len + 1, t->relay_url, url_len);
    *out_len = len;
    return PIGEON_OK;
}

int pigeon_pairing_token_encode_text(const pigeon_pairing_token *t, char *out, size_t out_cap)
{
    if (!t || !out) return PIGEON_ERR;
    uint8_t bin[PIGEON_PAIRING_TOKEN_MAX_LEN];
    size_t bin_len = 0;
    int rv = pigeon_pairing_token_encode(t, bin, sizeof(bin), &bin_len);
    if (rv == PIGEON_OK) {
        if (out_cap < sodium_base64_ENCODED_LEN(bin_len, sodium_base64_VARIANT_URLSAFE_NO_PADDING)) {
            rv = PIGEON_ERR_TOO_LARGE;
        } else {
            sodium_bin2base64(out, out_cap, bin, bin_len, sodium_base64_VARIANT_URLSAFE_NO_PADDING);
        }
    }
    sodium_memzero(bin, sizeof(bin));
    return rv;
}

uint64_t pigeon_pairing_token_expiry(const pigeon_pairing_token *t)
{
    return t ? t->expiry : 0;
}

bool pigeon_pairing_token_expired(const pigeon_pairing_token *t, uint64_t now)
{
    return !t || now >= t->expiry;
}

bool pigeon_pairing_token_used(const pigeon_pairing_token *t)
{
    if (!t) return true;
    pigeon_pairing_token *mt = (pigeon_pairing_token *)t;
    pthread_mutex_lock(&mt->mu);
    bool used = mt->used;
    pthread_mutex_unlock(&mt->mu);
    return used;
}

const char *pigeon_pairing_token_relay_instance_id(const pigeon_pairing_token *t)
{
    return t ? t->relay_instance_id : NULL;
}

const char *pigeon_pairing_token_relay_url(const pigeon_pairing_token *t)
{
    return t ? t->relay_url : NULL;
}

int pigeon_pairing_token_responder_static(const pigeon_pairing_token *t,
                                          uint8_t out[PIGEON_NOISE_KEY_LEN])
{
    if (!t || !out) return PIGEON_ERR;
    memcpy(out, t->responder_static, PIGEON_NOISE_KEY_LEN);
    return PIGEON_OK;
}

void pigeon_pairing_token_free(pigeon_pairing_token *t)
{
    if (!t) return;
    pthread_mutex_destroy(&t->mu);
    sodium_memzero(t, sizeof(*t));
    free(t);
}

// Copies the psk out for one ceremony, unless the token is used or
// expired (sections 8.3 and 8.4).
static int token_take_psk(pigeon_pairing_token *t, uint8_t psk[PIGEON_NOISE_PSK_LEN])
{
    if (pigeon_pairing_token_expired(t, pairing_now())) return PIGEON_ERR_TOKEN_EXPIRED;
    pthread_mutex_lock(&t->mu);
    bool used = t->used;
    if (!used) memcpy(psk, t->psk, PIGEON_NOISE_PSK_LEN);
    pthread_mutex_unlock(&t->mu);
    return used ? PIGEON_ERR_TOKEN_USED : PIGEON_OK;
}

// The first verified confirm record consumes the psk; every later one
// is refused (section 8.4).
static int token_consume(pigeon_pairing_token *t)
{
    if (pigeon_pairing_token_expired(t, pairing_now())) return PIGEON_ERR_TOKEN_EXPIRED;
    pthread_mutex_lock(&t->mu);
    bool was_used = t->used;
    t->used = true;
    sodium_memzero(t->psk, sizeof(t->psk));
    pthread_mutex_unlock(&t->mu);
    return was_used ? PIGEON_ERR_TOKEN_USED : PIGEON_OK;
}

// --- Stored record ---

static bool record_peer_id_matches(const pigeon_pairing_record *r)
{
    char id[PIGEON_INSTANCE_ID_LEN + 1];
    if (pigeon_instance_id_from_public_key(r->peer_static_public, id, sizeof(id)) != 0) return false;
    return memcmp(id, r->peer_instance_id, PIGEON_INSTANCE_ID_LEN + 1) == 0;
}

static bool record_role_valid(uint8_t role)
{
    return role == PIGEON_PAIRING_ROLE_INITIATOR || role == PIGEON_PAIRING_ROLE_RESPONDER;
}

int pigeon_pairing_record_encode(const pigeon_pairing_record *r,
                                 uint8_t *out, size_t out_cap, size_t *out_len)
{
    if (!r || !out || !out_len) return PIGEON_ERR;
    size_t url_len = strnlen(r->relay_url, sizeof(r->relay_url));
    if (!record_role_valid(r->role)) return PIGEON_ERR_MALFORMED;
    if (!relay_url_valid(r->relay_url, url_len, 0)) return PIGEON_ERR_MALFORMED;
    if (!record_peer_id_matches(r)) return PIGEON_ERR_MALFORMED;
    size_t len = RECORD_URL_OFFSET + url_len;
    if (out_cap < len) return PIGEON_ERR_TOO_LARGE;

    memcpy(out, k_record_magic, RECORD_MAGIC_LEN);
    out[RECORD_VERSION_OFFSET] = PIGEON_PAIRING_RECORD_VERSION;
    out[RECORD_ROLE_OFFSET] = r->role;
    memcpy(out + RECORD_LOCAL_OFFSET, r->local_static_public, PIGEON_NOISE_KEY_LEN);
    memcpy(out + RECORD_PEER_OFFSET, r->peer_static_public, PIGEON_NOISE_KEY_LEN);
    memcpy(out + RECORD_PEER_ID_OFFSET, r->peer_instance_id, PIGEON_INSTANCE_ID_LEN);
    memcpy(out + RECORD_SECRET_OFFSET, r->pairing_secret, PIGEON_NOISE_PSK_LEN);
    out[RECORD_URL_LEN_OFFSET] = (uint8_t)url_len;
    memcpy(out + RECORD_URL_OFFSET, r->relay_url, url_len);
    *out_len = len;
    return PIGEON_OK;
}

int pigeon_pairing_record_decode(const uint8_t *in, size_t in_len,
                                 const uint8_t local_static_public[PIGEON_NOISE_KEY_LEN],
                                 pigeon_pairing_record *out)
{
    if (!in || !local_static_public || !out) return PIGEON_ERR;
    memset(out, 0, sizeof(*out));
    if (in_len < PIGEON_PAIRING_RECORD_MIN_LEN || in_len > PIGEON_PAIRING_RECORD_MAX_LEN) {
        return PIGEON_ERR_MALFORMED;
    }
    if (memcmp(in, k_record_magic, RECORD_MAGIC_LEN) != 0) return PIGEON_ERR_MALFORMED;
    // v1 records carry version 0x01 and are rejected (section 15).
    if (in[RECORD_VERSION_OFFSET] != PIGEON_PAIRING_RECORD_VERSION) return PIGEON_ERR_MALFORMED;
    if (!record_role_valid(in[RECORD_ROLE_OFFSET])) return PIGEON_ERR_MALFORMED;
    size_t url_len = in[RECORD_URL_LEN_OFFSET];
    if (RECORD_URL_OFFSET + url_len != in_len) return PIGEON_ERR_MALFORMED; // no trailing bytes
    const char *url = (const char *)in + RECORD_URL_OFFSET;
    if (!relay_url_valid(url, url_len, 0)) return PIGEON_ERR_MALFORMED;
    if (sodium_memcmp(in + RECORD_LOCAL_OFFSET, local_static_public, PIGEON_NOISE_KEY_LEN) != 0) {
        return PIGEON_ERR_MALFORMED;
    }

    out->role = in[RECORD_ROLE_OFFSET];
    memcpy(out->local_static_public, in + RECORD_LOCAL_OFFSET, PIGEON_NOISE_KEY_LEN);
    memcpy(out->peer_static_public, in + RECORD_PEER_OFFSET, PIGEON_NOISE_KEY_LEN);
    memcpy(out->peer_instance_id, in + RECORD_PEER_ID_OFFSET, PIGEON_INSTANCE_ID_LEN);
    out->peer_instance_id[PIGEON_INSTANCE_ID_LEN] = '\0';
    memcpy(out->pairing_secret, in + RECORD_SECRET_OFFSET, PIGEON_NOISE_PSK_LEN);
    memcpy(out->relay_url, url, url_len);
    out->relay_url[url_len] = '\0';
    // The stored ID is lookup convenience only; it must be recomputable.
    if (!record_peer_id_matches(out)) {
        pigeon_pairing_record_wipe(out);
        return PIGEON_ERR_MALFORMED;
    }
    return PIGEON_OK;
}

void pigeon_pairing_record_wipe(pigeon_pairing_record *r)
{
    if (r) sodium_memzero(r, sizeof(*r));
}

// --- Static keys ---

static int keypair_dh(void *userdata, const uint8_t peer_public[PIGEON_NOISE_KEY_LEN],
                      uint8_t out[PIGEON_NOISE_KEY_LEN])
{
    const pigeon_keypair *kp = (const pigeon_keypair *)userdata;
    return crypto_scalarmult(out, kp->private_key, peer_public) == 0 ? 0 : -1;
}

void pigeon_noise_static_key_from_keypair(pigeon_noise_static_key *out, const pigeon_keypair *kp)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!kp) return;
    memcpy(out->public_key, kp->public_key, PIGEON_NOISE_KEY_LEN);
    out->dh = keypair_dh;
    out->userdata = (void *)kp;
}

// --- Ceremony ---

struct pigeon_pairing {
    uint8_t                 role; // PIGEON_PAIRING_ROLE_*
    pigeon_pairing_token   *token;
    pigeon_transport        transport;
    pigeon_stream_handle   *primary;
    pigeon_noise_handshake *hs;

    uint8_t  psk[PIGEON_NOISE_PSK_LEN]; // wiped once the handshake has used it
    uint8_t  local_static[PIGEON_NOISE_KEY_LEN];
    uint8_t  peer_static[PIGEON_NOISE_KEY_LEN];
    uint8_t  pairing_secret[PAIR_SECRET_LEN];
    char     relay_url[PIGEON_PAIRING_RELAY_URL_MAX + 1];

    // The primary stream after message 2 (section 11.4): O = initiator, N = 0.
    pigeon_record_cipher send;
    pigeon_record_cipher recv;

    bool     handshake_done; // code exists
    char     code[PIGEON_PAIRING_CODE_LEN + 1];
    bool     verdict_sent;
    bool     local_accept;
    bool     peer_verdict_read;
    bool     paired;
    bool     close_sent;
    bool     aborted;

    pigeon_responder_machine responder_fsm;
    pigeon_initiator_machine initiator_fsm;
};

// Aborts (section 14): wipes every key, steps the generated machine to
// Aborted, and makes every later call fail. Returns rv for tail calls.
static int pairing_abort(pigeon_pairing *p, int rv)
{
    if (!p->aborted) {
        p->aborted = true;
        if (p->role == PIGEON_PAIRING_ROLE_RESPONDER) {
            (void)pigeon_pair_driver_responder_abort(&p->responder_fsm);
        } else {
            (void)pigeon_pair_driver_initiator_abort(&p->initiator_fsm);
        }
    }
    pigeon_noise_handshake_free(p->hs);
    p->hs = NULL;
    sodium_memzero(p->psk, sizeof(p->psk));
    sodium_memzero(p->pairing_secret, sizeof(p->pairing_secret));
    pigeon_record_cipher_wipe(&p->send);
    pigeon_record_cipher_wipe(&p->recv);
    p->paired = false;
    return rv;
}

static size_t pairing_prologue(const char *relay_id, uint8_t out[PAIR_PROLOGUE_MAX])
{
    size_t off = 0;
    size_t id_len = strlen(relay_id);
    memcpy(out + off, k_prologue_version, sizeof(k_prologue_version) - 1);
    off += sizeof(k_prologue_version) - 1;
    memcpy(out + off, k_prologue_purpose, sizeof(k_prologue_purpose) - 1);
    off += sizeof(k_prologue_purpose) - 1;
    memcpy(out + off, relay_id, id_len);
    return off + id_len;
}

static int pairing_send(pigeon_pairing *p, const uint8_t *frame, size_t len)
{
    return p->transport.send_on_stream(p->transport.userdata, p->primary, frame, len) == 0
               ? PIGEON_OK : PIGEON_ERR;
}

// Reads one frame. A clean end of stream is PIGEON_ERR_SESSION_LOST; a
// reset, a failure or a frame over PAIR_FRAME_CAP is PIGEON_ERR.
static int pairing_recv(pigeon_pairing *p, uint8_t frame[PAIR_FRAME_CAP], size_t *len)
{
    int rv = p->transport.recv_on_stream(p->transport.userdata, p->primary,
                                         frame, PAIR_FRAME_CAP, len);
    if (rv == PIGEON_TRANSPORT_STREAM_END) return PIGEON_ERR_SESSION_LOST;
    return rv == 0 ? PIGEON_OK : PIGEON_ERR;
}

static int pairing_new(const pigeon_pairing_args *a, uint8_t role, pigeon_pairing **out)
{
    if (!out) return PIGEON_ERR;
    *out = NULL;
    if (!a || !a->token || !a->identity || !a->identity->dh || !a->transport || !a->primary) {
        return PIGEON_ERR;
    }
    if (!a->transport->send_on_stream || !a->transport->recv_on_stream) return PIGEON_ERR;
    if (sodium_init() < 0) return PIGEON_ERR;
    // The responder's token names its own static key.
    if (role == PIGEON_PAIRING_ROLE_RESPONDER &&
        sodium_memcmp(a->token->responder_static, a->identity->public_key, PIGEON_NOISE_KEY_LEN) != 0) {
        return PIGEON_ERR;
    }

    pigeon_pairing *p = (pigeon_pairing *)calloc(1, sizeof(*p));
    if (!p) return PIGEON_ERR;
    p->role = role;
    p->token = a->token;
    p->transport = *a->transport;
    p->primary = a->primary;
    memcpy(p->local_static, a->identity->public_key, PIGEON_NOISE_KEY_LEN);
    memcpy(p->relay_url, a->token->relay_url, sizeof(p->relay_url));
    pigeon_responder_machine_init(&p->responder_fsm);
    pigeon_initiator_machine_init(&p->initiator_fsm);

    int rv = token_take_psk(a->token, p->psk);
    if (rv != PIGEON_OK) {
        pigeon_pairing_free(p);
        return rv;
    }

    uint8_t prologue[PAIR_PROLOGUE_MAX];
    size_t prologue_len = pairing_prologue(a->token->relay_instance_id, prologue);
    int nrv;
    if (role == PIGEON_PAIRING_ROLE_INITIATOR) {
        nrv = pigeon_noise_initiator_new_with_static(&p->hs, a->identity, a->token->responder_static,
                                                     prologue, prologue_len);
        rv = pigeon_pair_driver_initiator_setup(&p->initiator_fsm);
    } else {
        nrv = pigeon_noise_responder_new_with_static(&p->hs, a->identity, prologue, prologue_len);
        rv = pigeon_pair_driver_responder_setup(&p->responder_fsm);
    }
    if (nrv != PIGEON_NOISE_OK || rv != 0) {
        pigeon_pairing_free(p);
        return PIGEON_ERR;
    }
    *out = p;
    return PIGEON_OK;
}

int pigeon_pairing_initiator_new(const pigeon_pairing_args *args, pigeon_pairing **out)
{
    return pairing_new(args, PIGEON_PAIRING_ROLE_INITIATOR, out);
}

int pigeon_pairing_responder_new(const pigeon_pairing_args *args, pigeon_pairing **out)
{
    return pairing_new(args, PIGEON_PAIRING_ROLE_RESPONDER, out);
}

// After message 2 on either side: Split(), the handshake hash, the
// primary-stream ciphers and the code (sections 6.8, 8.5, 11.4).
static int pairing_finish_handshake(pigeon_pairing *p)
{
    pigeon_noise_result *result = NULL;
    uint8_t send_master[PIGEON_RECORD_KEY_LEN];
    uint8_t recv_master[PIGEON_RECORD_KEY_LEN];
    uint8_t hash[PIGEON_NOISE_HASH_LEN];
    uint8_t c[PIGEON_RECORD_KEY_LEN];
    int rv = PIGEON_ERR_HANDSHAKE;

    if (pigeon_noise_handshake_finish(p->hs, &result) != PIGEON_NOISE_OK) goto out;
    if (pigeon_noise_result_handshake_hash(result, hash) != PIGEON_NOISE_OK) goto out;
    if (pigeon_noise_result_take_split_keys(result, send_master, recv_master) != PIGEON_NOISE_OK) {
        goto out;
    }
    if (pigeon_record_stream_ciphers(send_master, recv_master, PIGEON_RECORD_ROLE_INITIATOR,
                                     PIGEON_RECORD_PRIMARY_STREAM_NUMBER,
                                     &p->send, &p->recv) != PIGEON_RECORD_OK) {
        goto out;
    }
    // code = LE64(KDF(h, "pigeon/v2/pair-code")[0:8]) mod 10^6, 6 digits.
    if (pigeon_record_kdf(hash, (const uint8_t *)k_code_label, sizeof(k_code_label) - 1, c) !=
        PIGEON_RECORD_OK) {
        goto out;
    }
    unsigned v = (unsigned)(pigeon_record_get_le64(c) % PAIR_CODE_MODULUS);
    snprintf(p->code, sizeof(p->code), "%06u", v);
    rv = PIGEON_OK;
out:
    pigeon_noise_result_free(result);
    pigeon_noise_handshake_free(p->hs);
    p->hs = NULL;
    sodium_memzero(p->psk, sizeof(p->psk));
    sodium_memzero(send_master, sizeof(send_master));
    sodium_memzero(recv_master, sizeof(recv_master));
    sodium_memzero(hash, sizeof(hash)); // kept only until the code exists
    sodium_memzero(c, sizeof(c));
    return rv;
}

int pigeon_pairing_write_message1(pigeon_pairing *p)
{
    if (!p) return PIGEON_ERR;
    if (p->aborted) return PIGEON_ERR_ABORTED;
    if (p->role != PIGEON_PAIRING_ROLE_INITIATOR ||
        p->initiator_fsm.state != PIGEON_INITIATOR_CONNECTING_RELAY) {
        return PIGEON_ERR_STATE;
    }
    uint8_t msg[PAIR_MESSAGE1_LEN];
    size_t n = 0;
    if (pigeon_noise_write_message1(p->hs, NULL, 0, msg, sizeof(msg), &n) != PIGEON_NOISE_OK ||
        n != PAIR_MESSAGE1_LEN) {
        return pairing_abort(p, PIGEON_ERR_HANDSHAKE);
    }
    if (pairing_send(p, msg, n) != PIGEON_OK) return pairing_abort(p, PIGEON_ERR);
    if (pigeon_pair_driver_initiator_before_message1(&p->initiator_fsm) != 0) {
        return pairing_abort(p, PIGEON_ERR_STATE);
    }
    return PIGEON_OK;
}

int pigeon_pairing_read_message1(pigeon_pairing *p)
{
    if (!p) return PIGEON_ERR;
    if (p->aborted) return PIGEON_ERR_ABORTED;
    if (p->role != PIGEON_PAIRING_ROLE_RESPONDER ||
        p->responder_fsm.state != PIGEON_RESPONDER_WAITING_FOR_MESSAGE1) {
        return PIGEON_ERR_STATE;
    }
    uint8_t frame[PAIR_FRAME_CAP];
    size_t n = 0;
    int rv = pairing_recv(p, frame, &n);
    if (rv != PIGEON_OK) return pairing_abort(p, rv == PIGEON_ERR_SESSION_LOST ? PIGEON_ERR_HANDSHAKE : rv);
    // The exact length is checked before any DH (section 6.7).
    if (n != PAIR_MESSAGE1_LEN) return pairing_abort(p, PIGEON_ERR_HANDSHAKE);

    // The read may have waited past the expiry, or another ceremony may
    // have consumed the psk meanwhile.
    if (pigeon_pairing_token_expired(p->token, pairing_now())) {
        return pairing_abort(p, PIGEON_ERR_TOKEN_EXPIRED);
    }
    if (pigeon_pairing_token_used(p->token)) return pairing_abort(p, PIGEON_ERR_TOKEN_USED);

    size_t payload_len = 0;
    if (pigeon_noise_read_message1(p->hs, frame, n, NULL, 0, &payload_len) != PIGEON_NOISE_OK ||
        payload_len != 0 ||
        pigeon_noise_remote_static(p->hs, p->peer_static) != PIGEON_NOISE_OK) {
        return pairing_abort(p, PIGEON_ERR_HANDSHAKE);
    }

    // Message 2 carries a fresh pairing secret (section 6.7).
    randombytes_buf(p->pairing_secret, sizeof(p->pairing_secret));
    uint8_t msg[PAIR_MESSAGE2_LEN];
    if (pigeon_noise_write_message2(p->hs, p->psk, p->pairing_secret, sizeof(p->pairing_secret),
                                    msg, sizeof(msg), &n) != PIGEON_NOISE_OK ||
        n != PAIR_MESSAGE2_LEN) {
        return pairing_abort(p, PIGEON_ERR_HANDSHAKE);
    }
    rv = pairing_finish_handshake(p);
    if (rv != PIGEON_OK) {
        sodium_memzero(msg, sizeof(msg));
        return pairing_abort(p, rv);
    }
    if (pairing_send(p, msg, n) != PIGEON_OK) return pairing_abort(p, PIGEON_ERR);
    if (pigeon_pair_driver_responder_on_message1(&p->responder_fsm) != 0) {
        return pairing_abort(p, PIGEON_ERR_STATE);
    }
    return PIGEON_OK;
}

int pigeon_pairing_read_message2(pigeon_pairing *p)
{
    if (!p) return PIGEON_ERR;
    if (p->aborted) return PIGEON_ERR_ABORTED;
    if (p->role != PIGEON_PAIRING_ROLE_INITIATOR ||
        p->initiator_fsm.state != PIGEON_INITIATOR_AWAITING_MESSAGE2) {
        return PIGEON_ERR_STATE;
    }
    uint8_t frame[PAIR_FRAME_CAP];
    size_t n = 0;
    int rv = pairing_recv(p, frame, &n);
    if (rv != PIGEON_OK) return pairing_abort(p, rv == PIGEON_ERR_SESSION_LOST ? PIGEON_ERR_HANDSHAKE : rv);
    if (n != PAIR_MESSAGE2_LEN) return pairing_abort(p, PIGEON_ERR_HANDSHAKE);

    size_t payload_len = 0;
    if (pigeon_noise_read_message2(p->hs, p->psk, frame, n, p->pairing_secret,
                                   sizeof(p->pairing_secret), &payload_len) != PIGEON_NOISE_OK ||
        payload_len != PAIR_SECRET_LEN) {
        return pairing_abort(p, PIGEON_ERR_HANDSHAKE);
    }
    // The peer is the token's responder static key, which the handshake
    // just authenticated.
    memcpy(p->peer_static, p->token->responder_static, PIGEON_NOISE_KEY_LEN);
    rv = pairing_finish_handshake(p);
    if (rv != PIGEON_OK) return pairing_abort(p, rv);

    // The confirm record, before anything else (section 7).
    uint8_t confirm[PAIR_CONFIRM_LEN];
    if (pigeon_record_seal(&p->send, PIGEON_RECORD_TYPE_DATA, NULL, 0,
                           confirm, sizeof(confirm), &n) != PIGEON_RECORD_OK) {
        return pairing_abort(p, PIGEON_ERR);
    }
    if (pairing_send(p, confirm, n) != PIGEON_OK) return pairing_abort(p, PIGEON_ERR);
    if (pigeon_pair_driver_initiator_on_message2(&p->initiator_fsm) != 0) {
        return pairing_abort(p, PIGEON_ERR_STATE);
    }
    p->handshake_done = true;
    return PIGEON_OK;
}

int pigeon_pairing_read_confirm(pigeon_pairing *p)
{
    if (!p) return PIGEON_ERR;
    if (p->aborted) return PIGEON_ERR_ABORTED;
    if (p->role != PIGEON_PAIRING_ROLE_RESPONDER ||
        p->responder_fsm.state != PIGEON_RESPONDER_AWAITING_CONFIRM) {
        return PIGEON_ERR_STATE;
    }
    uint8_t frame[PAIR_FRAME_CAP];
    size_t n = 0;
    int rv = pairing_recv(p, frame, &n);
    if (rv != PIGEON_OK) return pairing_abort(p, rv == PIGEON_ERR_SESSION_LOST ? PIGEON_ERR_HANDSHAKE : rv);
    if (n != PAIR_CONFIRM_LEN) return pairing_abort(p, PIGEON_ERR_HANDSHAKE);

    uint8_t type = 0;
    size_t plain_len = 0;
    uint8_t plain[1];
    if (pigeon_record_open(&p->recv, frame, n, &type, plain, sizeof(plain), &plain_len) !=
            PIGEON_RECORD_OK ||
        type != PIGEON_RECORD_TYPE_DATA || plain_len != 0) {
        return pairing_abort(p, PIGEON_ERR_HANDSHAKE);
    }
    // Only now does this handshake use up the token (section 8.4).
    rv = token_consume(p->token);
    if (rv != PIGEON_OK) return pairing_abort(p, rv);
    if (pigeon_pair_driver_responder_on_confirm(&p->responder_fsm) != 0) {
        return pairing_abort(p, PIGEON_ERR_STATE);
    }
    p->handshake_done = true;
    return PIGEON_OK;
}

int pigeon_pairing_handshake(pigeon_pairing *p)
{
    if (!p) return PIGEON_ERR;
    int rv;
    if (p->role == PIGEON_PAIRING_ROLE_INITIATOR) {
        rv = pigeon_pairing_write_message1(p);
        if (rv == PIGEON_OK) rv = pigeon_pairing_read_message2(p);
    } else {
        rv = pigeon_pairing_read_message1(p);
        if (rv == PIGEON_OK) rv = pigeon_pairing_read_confirm(p);
    }
    return rv;
}

int pigeon_pairing_code(const pigeon_pairing *p, char out[PIGEON_PAIRING_CODE_LEN + 1])
{
    if (!p || !out) return PIGEON_ERR;
    if (p->aborted) return PIGEON_ERR_ABORTED;
    if (!p->handshake_done) return PIGEON_ERR_STATE;
    memcpy(out, p->code, PIGEON_PAIRING_CODE_LEN + 1);
    return PIGEON_OK;
}

int pigeon_pairing_peer_static(const pigeon_pairing *p, uint8_t out[PIGEON_NOISE_KEY_LEN])
{
    if (!p || !out) return PIGEON_ERR;
    if (p->aborted) return PIGEON_ERR_ABORTED;
    if (!p->handshake_done) return PIGEON_ERR_STATE;
    memcpy(out, p->peer_static, PIGEON_NOISE_KEY_LEN);
    return PIGEON_OK;
}

static int fsm_user_verdict(pigeon_pairing *p, bool accept)
{
    return p->role == PIGEON_PAIRING_ROLE_RESPONDER
               ? pigeon_pair_driver_responder_user_verdict(&p->responder_fsm, accept)
               : pigeon_pair_driver_initiator_user_verdict(&p->initiator_fsm, accept);
}

static int fsm_peer_verdict(pigeon_pairing *p, bool accept)
{
    return p->role == PIGEON_PAIRING_ROLE_RESPONDER
               ? pigeon_pair_driver_responder_peer_verdict(&p->responder_fsm, accept)
               : pigeon_pair_driver_initiator_peer_verdict(&p->initiator_fsm, accept);
}

int pigeon_pairing_send_verdict(pigeon_pairing *p, bool accept)
{
    if (!p) return PIGEON_ERR;
    if (p->aborted) return PIGEON_ERR_ABORTED;
    if (!p->handshake_done || p->verdict_sent) return PIGEON_ERR_STATE;
    uint8_t verdict = accept ? PAIR_VERDICT_ACCEPT : PAIR_VERDICT_REJECT;
    uint8_t rec[PAIR_VERDICT_RECORD_LEN];
    size_t n = 0;
    if (pigeon_record_seal(&p->send, PIGEON_RECORD_TYPE_DATA, &verdict, sizeof(verdict),
                           rec, sizeof(rec), &n) != PIGEON_RECORD_OK) {
        return pairing_abort(p, PIGEON_ERR);
    }
    if (pairing_send(p, rec, n) != PIGEON_OK) return pairing_abort(p, PIGEON_ERR);
    if (fsm_user_verdict(p, accept) != 0) return pairing_abort(p, PIGEON_ERR_STATE);
    p->verdict_sent = true;
    p->local_accept = accept;
    if (!accept) {
        // Nothing will be stored; the pairing secret is no longer needed.
        sodium_memzero(p->pairing_secret, sizeof(p->pairing_secret));
    }
    return PIGEON_OK;
}

int pigeon_pairing_read_verdict(pigeon_pairing *p)
{
    if (!p) return PIGEON_ERR;
    if (p->aborted) return PIGEON_ERR_ABORTED;
    if (!p->verdict_sent || p->peer_verdict_read) return PIGEON_ERR_STATE;

    uint8_t frame[PAIR_FRAME_CAP];
    size_t n = 0;
    int rv = pairing_recv(p, frame, &n);
    if (rv != PIGEON_OK) return pairing_abort(p, rv);
    uint8_t type = 0;
    uint8_t verdict = 0;
    size_t plain_len = 0;
    int orv = pigeon_record_open(&p->recv, frame, n, &type, &verdict, sizeof(verdict), &plain_len);
    if (orv == PIGEON_RECORD_ERR_AUTH) return pairing_abort(p, PIGEON_ERR_AUTH);
    // Anything but one data record holding 0x00 or 0x01 aborts (section 8.6).
    if (orv != PIGEON_RECORD_OK || type != PIGEON_RECORD_TYPE_DATA ||
        plain_len != PAIR_VERDICT_LEN ||
        (verdict != PAIR_VERDICT_ACCEPT && verdict != PAIR_VERDICT_REJECT)) {
        return pairing_abort(p, PIGEON_ERR_PROTOCOL);
    }
    bool peer_accept = verdict == PAIR_VERDICT_ACCEPT;
    p->peer_verdict_read = true;
    // After a local reject the machine is already Rejected (terminal);
    // the peer's verdict is read only to keep the stream in order.
    if (!p->local_accept) return PIGEON_ERR_REJECTED;
    if (fsm_peer_verdict(p, peer_accept) != 0) return pairing_abort(p, PIGEON_ERR_STATE);
    if (!peer_accept) {
        sodium_memzero(p->pairing_secret, sizeof(p->pairing_secret));
        return PIGEON_ERR_REJECTED;
    }
    p->paired = true;
    return PIGEON_OK;
}

int pigeon_pairing_close(pigeon_pairing *p)
{
    if (!p) return PIGEON_ERR;
    if (p->aborted) return PIGEON_ERR_ABORTED;
    if (!p->verdict_sent || p->close_sent) return PIGEON_ERR_STATE;
    uint8_t rec[PAIR_CLOSE_LEN];
    size_t n = 0;
    if (pigeon_record_seal(&p->send, PIGEON_RECORD_TYPE_CLOSE, NULL, 0,
                           rec, sizeof(rec), &n) != PIGEON_RECORD_OK ||
        pairing_send(p, rec, n) != PIGEON_OK) {
        return PIGEON_ERR;
    }
    p->close_sent = true;
    return PIGEON_OK;
}

int pigeon_pairing_await_close(pigeon_pairing *p)
{
    if (!p) return PIGEON_ERR;
    if (p->aborted) return PIGEON_ERR_ABORTED;
    if (!p->verdict_sent) return PIGEON_ERR_STATE;
    uint8_t frame[PAIR_FRAME_CAP];
    size_t n = 0;
    int rv = pairing_recv(p, frame, &n);
    if (rv != PIGEON_OK) return rv;
    uint8_t type = 0;
    size_t plain_len = 0;
    uint8_t plain[1];
    int orv = pigeon_record_open(&p->recv, frame, n, &type, plain, sizeof(plain), &plain_len);
    if (orv == PIGEON_RECORD_ERR_AUTH) return PIGEON_ERR_AUTH;
    if (orv != PIGEON_RECORD_OK || type != PIGEON_RECORD_TYPE_CLOSE || plain_len != 0) {
        return PIGEON_ERR_PROTOCOL;
    }
    return PIGEON_OK;
}

int pigeon_pairing_finish(pigeon_pairing *p, bool accept, pigeon_pairing_record *out)
{
    if (!p) return PIGEON_ERR;
    if (out) memset(out, 0, sizeof(*out));
    int rv = pigeon_pairing_send_verdict(p, accept);
    if (rv != PIGEON_OK) return rv;
    if (!accept) {
        // A reject decides the outcome now; the close may follow at once.
        (void)pigeon_pairing_close(p);
    }
    // The peer's verdict comes next on the stream either way. After a
    // local reject the read only keeps the exchange in order (and fails
    // harmlessly when the peer gives up first): the outcome is fixed.
    int peer = pigeon_pairing_read_verdict(p);
    if (accept) {
        rv = peer;
        if (rv != PIGEON_OK && rv != PIGEON_ERR_REJECTED) return rv;
    } else {
        rv = PIGEON_ERR_REJECTED;
    }

    // Both verdicts are known, so the close exchange is best effort
    // (section 8.6). The stream ends only after the peer's close record
    // has arrived: the relay tears down both connections when either
    // primary stream ends, which could drop a verdict still in flight.
    // A rejecting side therefore waits until the peer, once its own
    // user has decided, has read the reject and closed; the transport's
    // deadline bounds that wait.
    (void)pigeon_pairing_close(p);
    (void)pigeon_pairing_await_close(p);
    if (p->transport.close_stream) {
        (void)p->transport.close_stream(p->transport.userdata, p->primary);
    }
    if (rv == PIGEON_OK && out) rv = pigeon_pairing_get_record(p, out);
    return rv;
}

int pigeon_pairing_get_record(const pigeon_pairing *p, pigeon_pairing_record *out)
{
    if (!p || !out) return PIGEON_ERR;
    memset(out, 0, sizeof(*out));
    if (p->aborted) return PIGEON_ERR_ABORTED;
    if (!p->paired) return PIGEON_ERR_STATE;
    out->role = p->role;
    memcpy(out->local_static_public, p->local_static, PIGEON_NOISE_KEY_LEN);
    memcpy(out->peer_static_public, p->peer_static, PIGEON_NOISE_KEY_LEN);
    // Computed from the authenticated static key, never read from the
    // wire (section 3).
    if (pigeon_instance_id_from_public_key(p->peer_static, out->peer_instance_id,
                                           sizeof(out->peer_instance_id)) != 0) {
        pigeon_pairing_record_wipe(out);
        return PIGEON_ERR;
    }
    memcpy(out->pairing_secret, p->pairing_secret, PAIR_SECRET_LEN);
    memcpy(out->relay_url, p->relay_url, sizeof(out->relay_url));
    return PIGEON_OK;
}

bool pigeon_pairing_aborted(const pigeon_pairing *p)
{
    return !p || p->aborted;
}

void pigeon_pairing_free(pigeon_pairing *p)
{
    if (!p) return;
    pigeon_noise_handshake_free(p->hs);
    sodium_memzero(p, sizeof(*p));
    free(p);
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
//   3. derives v1 keys from the resolved PairingRecord, uses them as
//      the v2 record layer's masters, waits for the client's confirm
//      record, and builds a pigeon_session that ADOPTS the listen
//      transport (closing it on pigeon_session_free). 🎯T73.4 replaces
//      steps 2 and 3 with the session handshake.
//
// Memory: each accepted session owns its listen transport; the caller
// owns the session and releases it with pigeon_session_free. The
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

// Builds the backend session for an activated client: v1 key
// derivation from the resolved record (mirrors api.go's
// DeriveSessionChannel on the Listener side): send=backend->client,
// recv=client->backend, with the client's per-session nonce folded into
// the HKDF info so concurrent sessions under one record derive distinct
// keys (🎯T44.1). The derived keys are the v2 record layer's masters;
// the session exists only after the client's confirm record verifies.
static int v1_backend_session(const pigeon_transport *transport,
                              pigeon_stream_handle *primary,
                              const pigeon_v1_pairing_record *rec,
                              const uint8_t *nonce,
                              const pigeon_dgchannel_def *datagrams,
                              size_t datagram_count,
                              pigeon_session **out)
{
    static const char k_send_label[] = "backend->client";
    static const char k_recv_label[] = "client->backend";
    uint8_t send_info[sizeof(k_send_label) - 1 + PIGEON_AUTH_NONCE_LEN];
    uint8_t recv_info[sizeof(k_recv_label) - 1 + PIGEON_AUTH_NONCE_LEN];
    memcpy(send_info, k_send_label, sizeof(k_send_label) - 1);
    memcpy(send_info + sizeof(k_send_label) - 1, nonce, PIGEON_AUTH_NONCE_LEN);
    memcpy(recv_info, k_recv_label, sizeof(k_recv_label) - 1);
    memcpy(recv_info + sizeof(k_recv_label) - 1, nonce, PIGEON_AUTH_NONCE_LEN);

    uint8_t send_key[32], recv_key[32];
    int rv = -1;
    if (pigeon_derive_session_key(rec->local_private_key, rec->peer_public_key,
                                  send_info, sizeof(send_info), send_key) == 0 &&
        pigeon_derive_session_key(rec->local_private_key, rec->peer_public_key,
                                  recv_info, sizeof(recv_info), recv_key) == 0) {
        pigeon_session_masters_args m = {
            .role = PIGEON_RECORD_ROLE_RESPONDER,
            .send_master = send_key,
            .recv_master = recv_key,
            .transport = transport,
            .primary = primary,
            .datagrams = datagrams,
            .datagram_count = datagram_count,
        };
        rv = pigeon_session_new_from_masters(&m, out) == PIGEON_OK ? 0 : -1;
    }
    pigeon_secure_zero(send_key, sizeof(send_key));
    pigeon_secure_zero(recv_key, sizeof(recv_key));
    return rv;
}

int pigeon_v1_accept_on_transport(const pigeon_transport *transport,
                                  pigeon_stream_handle *primary,
                                  pigeon_resolve_device_fn resolve,
                                  void *resolve_userdata,
                                  const pigeon_dgchannel_def *datagrams,
                                  size_t datagram_count,
                                  char *out_device_id, size_t out_device_id_cap,
                                  char *out_route, size_t out_route_cap,
                                  pigeon_session **out_session)
{
    if (!out_session) return -1;
    *out_session = NULL;
    if (!transport || !primary || !resolve) return -1;

    // The client's auth_request is the first message on the bridged
    // pipe, so it doubles as the "a client really matched" gate.
    pigeon_backend_machine machine;
    char device_id[PIGEON_AUTH_MAX_DEVICE_ID + 1] = {0};
    pigeon_v1_pairing_record record = {0};
    uint8_t session_nonce[PIGEON_AUTH_NONCE_LEN];
    int rc = pigeon_run_backend_activation(transport, primary, resolve, resolve_userdata,
                                           &machine, device_id, sizeof(device_id),
                                           &record, session_nonce,
                                           out_route, out_route_cap);
    if (out_device_id && out_device_id_cap > 0) {
        size_t n = strlen(device_id);
        if (n >= out_device_id_cap) n = out_device_id_cap - 1;
        memcpy(out_device_id, device_id, n);
        out_device_id[n] = '\0';
    }
    if (rc == 0) {
        rc = v1_backend_session(transport, primary, &record, session_nonce,
                                datagrams, datagram_count, out_session);
    } else if (rc != 1) {
        rc = -1;
    }
    pigeon_secure_zero(&record, sizeof(record));
    return rc;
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

    // 2. Run the v1 activation on the bridged primary against the
    //    listener's resolver, then build the session, which adopts the
    //    listen transport (and its owner cookie). A rejected or failed
    //    client tears the listen connection down: rejected clients don't
    //    materialise a Session (matches the Go side).
    pigeon_session *sess = NULL;
    if (pigeon_v1_accept_on_transport(&tr, primary, l->resolve, l->resolve_userdata,
                                      l->datagrams, l->datagram_count,
                                      NULL, 0, NULL, 0, &sess) != 0) {
        if (l->owner_close && owner) l->owner_close(owner);
        if (l->owner_free  && owner) l->owner_free(owner);
        return -1;
    }
    sess->owner       = owner;
    sess->owner_close = l->owner_close;
    sess->owner_free  = l->owner_free;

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
    bool     write_closed; // this side sent STREAM FIN
    bool     peer_fin;     // the peer sent STREAM FIN
    bool     reset;        // either side sent RESET_STREAM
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
    if (me->msg_count == 0) return me->peer_fin ? PIGEON_TRANSPORT_STREAM_END : -1;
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
        e->peer->streams[me->id].peer_fin = true;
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

// --- In-memory session handshake (tests only) ---

// Session purpose, message 1: RL = 0 selects the default route
// (docs/protocol-v2.md section 6.7). Message 2 is empty.
#define TEST_PAIR_PAYLOAD1_LEN 1
#define TEST_PAIR_MESSAGE1_LEN (PIGEON_NOISE_MESSAGE1_OVERHEAD + TEST_PAIR_PAYLOAD1_LEN)
#define TEST_PAIR_MESSAGE2_LEN PIGEON_NOISE_MESSAGE2_OVERHEAD

static const char k_test_pair_prologue_version[] = "pigeon/v2";
static const char k_test_pair_prologue_purpose[] = "session";
#define TEST_PAIR_PROLOGUE_LEN \
    (sizeof(k_test_pair_prologue_version) - 1 + sizeof(k_test_pair_prologue_purpose) - 1 + \
     PIGEON_INSTANCE_ID_LEN)

// Runs messages 1 and 2 over the transports and finishes both sides.
static int test_pair_handshake(const pigeon_test_session_pair_args *a,
                               const pigeon_keypair *ini, const pigeon_keypair *res,
                               const uint8_t psk[PIGEON_NOISE_PSK_LEN],
                               pigeon_stream_handle **ini_primary,
                               pigeon_stream_handle **res_primary,
                               pigeon_noise_result **ini_result,
                               pigeon_noise_result **res_result)
{
    // Prologue (section 6.3): "pigeon/v2" || purpose || relay instance ID.
    uint8_t prologue[TEST_PAIR_PROLOGUE_LEN];
    char instance_id[PIGEON_INSTANCE_ID_LEN + 1];
    if (pigeon_instance_id_from_public_key(res->public_key, instance_id, sizeof(instance_id)) != 0) {
        return -1;
    }
    size_t off = 0;
    memcpy(prologue + off, k_test_pair_prologue_version, sizeof(k_test_pair_prologue_version) - 1);
    off += sizeof(k_test_pair_prologue_version) - 1;
    memcpy(prologue + off, k_test_pair_prologue_purpose, sizeof(k_test_pair_prologue_purpose) - 1);
    off += sizeof(k_test_pair_prologue_purpose) - 1;
    memcpy(prologue + off, instance_id, PIGEON_INSTANCE_ID_LEN);

    pigeon_noise_handshake *ih = NULL;
    pigeon_noise_handshake *rh = NULL;
    int rv = -1;
    uint8_t msg1[TEST_PAIR_MESSAGE1_LEN];
    uint8_t msg2[TEST_PAIR_MESSAGE2_LEN];
    uint8_t payload[TEST_PAIR_PAYLOAD1_LEN] = {0};
    uint8_t rx[TEST_PAIR_MESSAGE1_LEN];
    size_t n = 0;
    size_t payload_len = 0;
    const pigeon_transport *it = a->initiator;
    const pigeon_transport *rt = a->responder;

    if (pigeon_noise_initiator_new(&ih, ini->private_key, res->public_key,
                                   prologue, sizeof(prologue)) != PIGEON_NOISE_OK) goto out;
    if (pigeon_noise_responder_new(&rh, res->private_key,
                                   prologue, sizeof(prologue)) != PIGEON_NOISE_OK) goto out;

    // The initiator's first stream is the primary stream (section 4).
    if (it->open_stream(it->userdata, ini_primary) != 0) goto out;
    if (pigeon_noise_write_message1(ih, payload, sizeof(payload),
                                    msg1, sizeof(msg1), &n) != PIGEON_NOISE_OK) goto out;
    if (it->send_on_stream(it->userdata, *ini_primary, msg1, n) != 0) goto out;

    if (rt->accept_stream(rt->userdata, res_primary) != 0) goto out;
    if (rt->recv_on_stream(rt->userdata, *res_primary, rx, sizeof(rx), &n) != 0) goto out;
    if (n != TEST_PAIR_MESSAGE1_LEN) goto out;
    if (pigeon_noise_read_message1(rh, rx, n, payload, sizeof(payload),
                                   &payload_len) != PIGEON_NOISE_OK) goto out;
    if (payload_len != TEST_PAIR_PAYLOAD1_LEN || payload[0] != 0) goto out;
    if (pigeon_noise_write_message2(rh, psk, NULL, 0, msg2, sizeof(msg2), &n) != PIGEON_NOISE_OK) goto out;
    if (rt->send_on_stream(rt->userdata, *res_primary, msg2, n) != 0) goto out;

    if (it->recv_on_stream(it->userdata, *ini_primary, rx, sizeof(rx), &n) != 0) goto out;
    if (n != TEST_PAIR_MESSAGE2_LEN) goto out;
    if (pigeon_noise_read_message2(ih, psk, rx, n, NULL, 0, &payload_len) != PIGEON_NOISE_OK) goto out;

    if (pigeon_noise_handshake_finish(ih, ini_result) != PIGEON_NOISE_OK) goto out;
    if (pigeon_noise_handshake_finish(rh, res_result) != PIGEON_NOISE_OK) goto out;
    rv = 0;
out:
    pigeon_noise_handshake_free(ih);
    pigeon_noise_handshake_free(rh);
    return rv;
}

int pigeon_test_session_pair(const pigeon_test_session_pair_args *args,
                             pigeon_session **out_initiator,
                             pigeon_session **out_responder)
{
    if (!args || !args->initiator || !args->responder || !out_initiator || !out_responder) {
        return -1;
    }
    *out_initiator = NULL;
    *out_responder = NULL;
    const pigeon_transport *it = args->initiator;
    const pigeon_transport *rt = args->responder;
    if (!it->open_stream || !it->send_on_stream || !it->recv_on_stream ||
        !rt->accept_stream || !rt->send_on_stream || !rt->recv_on_stream) {
        return -1;
    }

    // Fresh static keys and a fresh psk: no key is ever supplied.
    pigeon_keypair ini, res;
    uint8_t psk[PIGEON_NOISE_PSK_LEN];
    pigeon_stream_handle *ini_primary = NULL;
    pigeon_stream_handle *res_primary = NULL;
    pigeon_noise_result *ini_result = NULL;
    pigeon_noise_result *res_result = NULL;
    int rv = -1;
    if (pigeon_generate_keypair(&ini) != 0 || pigeon_generate_keypair(&res) != 0) goto out;
    pigeon_random_bytes(psk, sizeof(psk));
    if (test_pair_handshake(args, &ini, &res, psk, &ini_primary, &res_primary,
                            &ini_result, &res_result) != 0) {
        goto out;
    }

    // The initiator sends its confirm record first; the responder's
    // session exists only once that record verifies (section 7).
    pigeon_session_args ia = {
        .handshake = ini_result,
        .transport = it,
        .primary = ini_primary,
        .datagrams = args->datagrams,
        .datagram_count = args->datagram_count,
    };
    pigeon_session_args ra = ia;
    ra.handshake = res_result;
    ra.transport = rt;
    ra.primary = res_primary;
    if (pigeon_session_new(&ia, out_initiator) != PIGEON_OK) goto out;
    if (pigeon_session_new(&ra, out_responder) != PIGEON_OK) {
        pigeon_session_free(*out_initiator);
        *out_initiator = NULL;
        goto out;
    }
    rv = 0;
out:
    pigeon_noise_result_free(ini_result);
    pigeon_noise_result_free(res_result);
    pigeon_secure_zero(&ini, sizeof(ini));
    pigeon_secure_zero(&res, sizeof(res));
    pigeon_secure_zero(psk, sizeof(psk));
    return rv;
}
