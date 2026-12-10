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
	m->state = PIGEON_BACKEND_PAIRED;
	m->received_peer_static = "none";
	m->received_client_eph = "none";
	m->backend_session_eph = "none";
	m->ping_failures = 0;
	m->backoff_level = 0;
	m->b_active_path = "relay";
	m->b_dispatcher_path = "relay";
	m->monitor_target = "none";
	m->alt_signal = "pending";
}

int pigeon_backend_handle_message(pigeon_backend_machine *m, session_msg_type msg)
{
	if (m->state == PIGEON_BACKEND_PAIRED && msg == PIGEON_SESSION_MSG_SESSION_MESSAGE1) {
		// received_peer_static: recv_msg.static (set by action)
		// received_client_eph: recv_msg.eph (set by action)
		m->state = PIGEON_BACKEND_LOOKUP_RECORD;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_AWAIT_CONFIRM && msg == PIGEON_SESSION_MSG_SESSION_CONFIRM && m->guards[PIGEON_SESSION_GUARD_CONFIRM_VALID] && m->guards[PIGEON_SESSION_GUARD_CONFIRM_VALID](m->userdata)) {
		// confirmed_session_key: recv_msg.key (set by action)
		m->state = PIGEON_BACKEND_SESSION_ACTIVE;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_AWAIT_CONFIRM && msg == PIGEON_SESSION_MSG_SESSION_CONFIRM && m->guards[PIGEON_SESSION_GUARD_CONFIRM_INVALID] && m->guards[PIGEON_SESSION_GUARD_CONFIRM_INVALID](m->userdata)) {
		m->state = PIGEON_BACKEND_PAIRED;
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
	if (m->state == PIGEON_BACKEND_LOOKUP_RECORD && event == PIGEON_SESSION_EVENT_LOOKUP && m->guards[PIGEON_SESSION_GUARD_RECORD_KNOWN] && m->guards[PIGEON_SESSION_GUARD_RECORD_KNOWN](m->userdata)) {
		if (m->actions[PIGEON_SESSION_ACTION_WRITE_MESSAGE2]) {
			int err = m->actions[PIGEON_SESSION_ACTION_WRITE_MESSAGE2](m->userdata);
			if (err) return -err;
		}
		m->backend_session_eph = "backend_eph";
		if (m->on_change) m->on_change("backend_session_eph", m->userdata);
		m->state = PIGEON_BACKEND_AWAIT_CONFIRM;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_LOOKUP_RECORD && event == PIGEON_SESSION_EVENT_LOOKUP && m->guards[PIGEON_SESSION_GUARD_RECORD_UNKNOWN] && m->guards[PIGEON_SESSION_GUARD_RECORD_UNKNOWN](m->userdata)) {
		m->state = PIGEON_BACKEND_PAIRED;
		return 1;
	}
	if (m->state == PIGEON_BACKEND_AWAIT_CONFIRM && event == PIGEON_SESSION_EVENT_HANDSHAKE_DEADLINE) {
		m->state = PIGEON_BACKEND_PAIRED;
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
	m->state = PIGEON_CLIENT_PAIRED;
	m->c_active_path = "relay";
	m->c_dispatcher_path = "relay";
	m->alt_signal = "pending";
}

int pigeon_client_handle_message(pigeon_client_machine *m, session_msg_type msg)
{
	if (m->state == PIGEON_CLIENT_AWAIT_MESSAGE2 && msg == PIGEON_SESSION_MSG_SESSION_MESSAGE2) {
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
	if (m->state == PIGEON_CLIENT_PAIRED && event == PIGEON_SESSION_EVENT_APP_LAUNCH) {
		m->state = PIGEON_CLIENT_RECONNECT;
		return 1;
	}
	if (m->state == PIGEON_CLIENT_RECONNECT && event == PIGEON_SESSION_EVENT_RELAY_CONNECTED) {
		m->state = PIGEON_CLIENT_AWAIT_MESSAGE2;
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
	(void)m;
	(void)msg;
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


// --- Crypto ---



// Key pairs, randomness, wiping, instance IDs and the relay ownership
// proof (🎯T73.10), on libsodium. The handshake is noise.c and the record
// layer record.c; v1's AES-256-GCM channel and raw-key session-key
// derivation are gone (🎯T73.12).

#if defined(PIGEON_CRYPTO_LIBSODIUM)
#include <sodium.h>

int pigeon_generate_keypair(pigeon_keypair *kp)
{
    if (!kp) return -1;
    if (sodium_init() < 0) return -1;
    randombytes_buf(kp->private_key, sizeof(kp->private_key));
    if (crypto_scalarmult_base(kp->public_key, kp->private_key) != 0) {
        sodium_memzero(kp, sizeof(*kp));
        return -1;
    }
    return 0;
}

int pigeon_keypair_from_private(pigeon_keypair *kp, const uint8_t *private_key)
{
    if (!kp || !private_key) return -1;
    if (sodium_init() < 0) return -1;
    memcpy(kp->private_key, private_key, sizeof(kp->private_key));
    if (crypto_scalarmult_base(kp->public_key, kp->private_key) != 0) {
        sodium_memzero(kp, sizeof(*kp));
        return -1;
    }
    return 0;
}

void pigeon_secure_zero(void *buf, size_t n)
{
    if (buf) sodium_memzero(buf, n);
}

void pigeon_random_bytes(uint8_t *buf, size_t n)
{
    if (!buf || n == 0) return;
    // sodium_init is idempotent; randombytes_buf also initialises itself.
    (void)sodium_init();
    randombytes_buf(buf, n);
}

// HKDF output and PRK size: one SHA-256 block.
#define HKDF_SHA256_LEN crypto_auth_hmacsha256_BYTES

// HKDF-SHA256 with an empty salt and one 32-byte output block (all this
// file needs). libsodium has no HKDF in this release, so it is built from
// HMAC-SHA256. Every intermediate is wiped.
static int hkdf_sha256(const uint8_t *ikm, size_t ikm_len,
                       const uint8_t *info, size_t info_len,
                       uint8_t *out, size_t out_len)
{
    if (!ikm || !out || out_len != HKDF_SHA256_LEN || (info_len > 0 && !info)) return -1;

    static const uint8_t salt[HKDF_SHA256_LEN] = {0};
    static const uint8_t block1 = 0x01;
    uint8_t prk[HKDF_SHA256_LEN];
    crypto_auth_hmacsha256_state st;

    // Extract: PRK = HMAC-SHA256(salt = 0^32, IKM)
    crypto_auth_hmacsha256_init(&st, salt, sizeof(salt));
    crypto_auth_hmacsha256_update(&st, ikm, ikm_len);
    crypto_auth_hmacsha256_final(&st, prk);

    // Expand: OKM = HMAC-SHA256(PRK, info || 0x01)
    crypto_auth_hmacsha256_init(&st, prk, sizeof(prk));
    if (info_len > 0) crypto_auth_hmacsha256_update(&st, info, info_len);
    crypto_auth_hmacsha256_update(&st, &block1, 1);
    crypto_auth_hmacsha256_final(&st, out);

    sodium_memzero(prk, sizeof(prk));
    sodium_memzero(&st, sizeof(st));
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
                            const uint8_t *binding,
                            uint8_t *out_proof)
{
    if (!identity || !instance_id || !challenge || !binding || !out_proof) return -1;
    if (role != PIGEON_RELAY_AUTH_ROLE_REGISTER &&
        role != PIGEON_RELAY_AUTH_ROLE_LISTEN) return -1;

    // key = HKDF(X25519(s, R), info). crypto_scalarmult fails on an
    // all-zero result (low-order R).
    uint8_t shared[32];
    if (crypto_scalarmult(shared, identity->private_key, challenge) != 0) {
        sodium_memzero(shared, sizeof(shared));
        return -1;
    }
    uint8_t key[32];
    int rv = hkdf_sha256(shared, sizeof(shared),
                         k_relay_auth_info, sizeof(k_relay_auth_info) - 1,
                         key, sizeof(key));
    sodium_memzero(shared, sizeof(shared));
    if (rv != 0) {
        sodium_memzero(key, sizeof(key));
        return -1;
    }

    uint8_t varint[UVARINT_MAX_LEN];
    size_t varint_len = 0;
    size_t n = instance_id_len;
    while (n >= 0x80) {
        varint[varint_len++] = (uint8_t)(n | 0x80);
        n >>= 7;
    }
    varint[varint_len++] = (uint8_t)n;

    // tag = HMAC(key, role || uvarint(len(id)) || id || R || S || E)
    crypto_auth_hmacsha256_state st;
    crypto_auth_hmacsha256_init(&st, key, sizeof(key));
    crypto_auth_hmacsha256_update(&st, &role, 1);
    crypto_auth_hmacsha256_update(&st, varint, varint_len);
    crypto_auth_hmacsha256_update(&st, (const uint8_t *)instance_id, instance_id_len);
    crypto_auth_hmacsha256_update(&st, challenge, PIGEON_RELAY_AUTH_CHALLENGE_LEN);
    crypto_auth_hmacsha256_update(&st, identity->public_key, 32);
    crypto_auth_hmacsha256_update(&st, binding, PIGEON_RELAY_AUTH_BINDING_LEN);
    memcpy(out_proof, identity->public_key, 32);
    crypto_auth_hmacsha256_final(&st, out_proof + 32);
    sodium_memzero(key, sizeof(key));
    sodium_memzero(&st, sizeof(st));
    return 0;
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

// --- AEAD ---
//
// PIGEON_FUZZ_UNSAFE_ACCEPT_ANY_TAG (FUZZING ONLY): an identity cipher
// that accepts any tag, so a fuzzer reaches the payload parsers behind
// authentication (see record.c, which documents and guards the flag).
#if defined(PIGEON_FUZZ_UNSAFE_ACCEPT_ANY_TAG) && !defined(FUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION)
#error "PIGEON_FUZZ_UNSAFE_ACCEPT_ANY_TAG disables authentication; fuzzing builds only"
#endif

static void noise_aead_encrypt(uint8_t *c, unsigned long long *c_len,
                               const uint8_t *m, size_t m_len,
                               const uint8_t *ad, size_t ad_len,
                               const uint8_t *nonce, const uint8_t *key)
{
#if defined(PIGEON_FUZZ_UNSAFE_ACCEPT_ANY_TAG)
    (void)ad; (void)ad_len; (void)nonce; (void)key;
    if (m_len > 0) memmove(c, m, m_len);
    memset(c + m_len, 0, PIGEON_NOISE_TAG_LEN);
    *c_len = (unsigned long long)m_len + PIGEON_NOISE_TAG_LEN;
#else
    crypto_aead_chacha20poly1305_ietf_encrypt(c, c_len, m, m_len, ad, ad_len, NULL, nonce, key);
#endif
}

static int noise_aead_decrypt(uint8_t *m, unsigned long long *m_len,
                              const uint8_t *c, size_t c_len,
                              const uint8_t *ad, size_t ad_len,
                              const uint8_t *nonce, const uint8_t *key)
{
#if defined(PIGEON_FUZZ_UNSAFE_ACCEPT_ANY_TAG)
    (void)ad; (void)ad_len; (void)nonce; (void)key;
    if (c_len < PIGEON_NOISE_TAG_LEN) return -1;
    size_t n = c_len - PIGEON_NOISE_TAG_LEN;
    if (n > 0) memmove(m, c, n);
    *m_len = n;
    return 0;
#else
    return crypto_aead_chacha20poly1305_ietf_decrypt(m, m_len, NULL, c, c_len, ad, ad_len, nonce, key);
#endif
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
    noise_aead_encrypt(out, &c_len, noise_nonnull(p, p_len), p_len,
                       noise_nonnull(ad, ad_len), ad_len, nonce, cs->k);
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
    if (noise_aead_decrypt(dest, &m_len, c, c_len,
                           noise_nonnull(ad, ad_len), ad_len, nonce, cs->k) != 0) {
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
    sodium_memzero(next_h, sizeof(next_h)); // a hash of the psk-mixed state: wiped on every path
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
#define PIGEON_RECORD_STATIC_KEY_LEN 32 // an X25519 public key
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

// Session route (section 6.7): RL || route, RL at most 128.
#define PIGEON_RECORD_ROUTE_MAX 128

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

// --- AEAD ---
//
// Every record-layer seal and open goes through these two functions.
//
// PIGEON_FUZZ_UNSAFE_ACCEPT_ANY_TAG (FUZZING ONLY) turns them into an
// identity cipher: the "ciphertext" is the plaintext followed by 16 zero
// bytes, and open accepts any tag. That lets a fuzzer reach the parsers
// behind authentication. It must never be defined in a shipped build:
// it requires FUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION (the libFuzzer
// convention), and the default-build test "record: tags are verified"
// (c/test/test_record.c) fails if it is on.
#if defined(PIGEON_FUZZ_UNSAFE_ACCEPT_ANY_TAG) && !defined(FUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION)
#error "PIGEON_FUZZ_UNSAFE_ACCEPT_ANY_TAG disables authentication; fuzzing builds only"
#endif

static void record_aead_encrypt(uint8_t *c, unsigned long long *c_len,
                                const uint8_t *m, size_t m_len,
                                const uint8_t *ad, size_t ad_len,
                                const uint8_t nonce[crypto_aead_chacha20poly1305_ietf_NPUBBYTES],
                                const uint8_t key[PIGEON_RECORD_KEY_LEN])
{
#if defined(PIGEON_FUZZ_UNSAFE_ACCEPT_ANY_TAG)
    (void)ad; (void)ad_len; (void)nonce; (void)key;
    if (m_len > 0) memmove(c, m, m_len);
    memset(c + m_len, 0, PIGEON_RECORD_TAG_LEN);
    *c_len = (unsigned long long)m_len + PIGEON_RECORD_TAG_LEN;
#else
    crypto_aead_chacha20poly1305_ietf_encrypt(c, c_len, m, m_len, ad, ad_len, NULL, nonce, key);
#endif
}

// Returns 0 when the tag verifies (and writes the plaintext), -1 otherwise.
static int record_aead_decrypt(uint8_t *m, unsigned long long *m_len,
                               const uint8_t *c, size_t c_len,
                               const uint8_t *ad, size_t ad_len,
                               const uint8_t nonce[crypto_aead_chacha20poly1305_ietf_NPUBBYTES],
                               const uint8_t key[PIGEON_RECORD_KEY_LEN])
{
#if defined(PIGEON_FUZZ_UNSAFE_ACCEPT_ANY_TAG)
    (void)ad; (void)ad_len; (void)nonce; (void)key;
    if (c_len < PIGEON_RECORD_TAG_LEN) return -1;
    size_t n = c_len - PIGEON_RECORD_TAG_LEN;
    if (n > 0) memmove(m, c, n);
    *m_len = n;
    return 0;
#else
    return crypto_aead_chacha20poly1305_ietf_decrypt(m, m_len, NULL, c, c_len, ad, ad_len, nonce, key);
#endif
}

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
    record_aead_encrypt(out + PIGEON_RECORD_TYPE_LEN, &c_len,
                        record_nonnull(p, p_len), p_len,
                        out, PIGEON_RECORD_TYPE_LEN, nonce, c->key);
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
    if (record_aead_decrypt(dest, &m_len,
                            rec + PIGEON_RECORD_TYPE_LEN, rec_len - PIGEON_RECORD_TYPE_LEN,
                            rec, PIGEON_RECORD_TYPE_LEN, nonce, c->key) != 0) {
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
    record_aead_encrypt(out + PIGEON_RECORD_DATAGRAM_SEQ_LEN, &c_len,
                        plain, p_len,
                        out, PIGEON_RECORD_DATAGRAM_SEQ_LEN, nonce, key);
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
    if (record_aead_decrypt(plain, &m_len,
                            in + PIGEON_RECORD_DATAGRAM_SEQ_LEN, c_len,
                            in, PIGEON_RECORD_DATAGRAM_SEQ_LEN, nonce, key) != 0) {
        sodium_memzero(plain, p_len > 0 ? p_len : 1);
        free(plain);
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

// A verified datagram part held for the receive of its own channel
// (section 12.5). The chunk is application plaintext; it is wiped when it
// is delivered, dropped or freed with the session.
typedef struct pigeon_dg_part pigeon_dg_part;
struct pigeon_dg_part {
    pigeon_dg_part               *next;
    pigeon_record_datagram_header hdr;
    size_t                        len;
    uint8_t                       data[];
};

struct pigeon_stream {
    pigeon_session       *session;
    pigeon_stream_handle *handle;
    // The name from the open body. A reserved library name starts with
    // 0x00, so name_len, not the NUL terminator, gives its length.
    char                  name[PIGEON_MAX_STREAM_NAME_LEN + 1]; // NUL-terminated
    size_t                name_len;
    uint8_t               opener_role;
    uint64_t              number;

    // Send side: the counter is taken and the record sent under one
    // lock, so records reach the wire in counter order.
    pthread_mutex_t       send_mu;
    pigeon_record_cipher  send;
    bool                  send_closed; // close record sent
    // Set by pigeon_stream_reset without send_mu, which a sender blocked
    // in the transport may hold; checked by every send under send_mu.
    atomic_bool           reset;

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

    // The peer, from the handshake (section 3), and the route the
    // initiator selected (section 6.7). Set before the session is handed
    // to any caller, then read-only.
    uint8_t               peer_static[PIGEON_RECORD_STATIC_KEY_LEN];
    char                  peer_instance_id[PIGEON_INSTANCE_ID_LEN + 1];
    char                  route[PIGEON_RECORD_ROUTE_MAX + 1];

    // When set, peer-opened streams with a reserved library name
    // (section 11.5) are delivered by pigeon_session_accept_next_stream
    // instead of being reset. Set before any accept; read-only after.
    bool                  deliver_library_streams;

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

    // Receive: dg_recv_mu guards the key, the window and the queue of
    // parts a receive of one channel drew for another (oldest first, at
    // most PIGEON_SESSION_DATAGRAM_QUEUE per channel).
    pthread_mutex_t       dg_recv_mu;
    uint8_t               dg_recv_key[PIGEON_RECORD_KEY_LEN];
    pigeon_record_window  dg_window;
    pigeon_dg_part       *dg_queue_head;
    pigeon_dg_part       *dg_queue_tail;
    // One reader at a time is inside the transport's datagram read
    // (dg_reading); the others wait on dg_cv, under dg_recv_mu.
    bool                  dg_reading;
    pthread_cond_t        dg_cv;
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
// Its only other callers are the C tests, which build sessions from
// chosen masters to check the record layer.
int pigeon_session_new_from_masters(const pigeon_session_masters_args *args,
                                    pigeon_session **out);

// Records the route the initiator selected (section 6.7). Called by the
// session handshake before the session is handed to any caller. The
// route must already be valid (at most PIGEON_RECORD_ROUTE_MAX bytes).
void pigeon_session_set_route(pigeon_session *s, const char *route, size_t route_len);

// --- Library streams (section 11.5) ---
//
// The reserved names 0x00 || "pigeon.enumerate", 0x00 || "pigeon.lan"
// and 0x00 || "pigeon.goaway" carry library signals (route discovery,
// the LAN offer, go-away) inside the sealed open record. A language
// binding that implements them opts in here; without it the core resets
// such streams (its local stream policy admits none of them).

// Deliver reserved-name streams from pigeon_session_accept_next_stream.
void pigeon_session_set_deliver_library_streams(pigeon_session *s, bool deliver);

// Accept the next peer-opened stream with this reserved library name
// (name_len bytes, first byte 0x00), buffering any other stream that
// arrives first for a later accept. Needs deliver_library_streams.
// PIGEON_ERR_NAME for a name that is not reserved. Otherwise as
// pigeon_session_accept_incoming_stream; a transport read deadline
// bounds the wait.
int pigeon_session_accept_library_stream(pigeon_session *s,
                                         const uint8_t *name, size_t name_len,
                                         pigeon_stream **out_stream);

// Open a stream with a reserved library name (name_len bytes, first byte
// 0x00). PIGEON_ERR_NAME for any other name. Otherwise as
// pigeon_session_open_stream.
int pigeon_session_open_library_stream(pigeon_session *s,
                                       const uint8_t *name, size_t name_len,
                                       pigeon_stream **out_stream);

// The stream's name bytes and length (a library name starts with 0x00).
const uint8_t *pigeon_stream_name_bytes(const pigeon_stream *st, size_t *out_len);

// The transport handle the stream runs on (for bindings that track
// their own per-handle state and must release it after
// pigeon_stream_free).
pigeon_stream_handle *pigeon_stream_transport_handle(const pigeon_stream *st);

// Receive the next valid datagram on any declared channel (parts held by
// earlier per-channel receives first, oldest first). Datagrams
// that fail the replay window, the tag or plaintext checks, or name an
// undeclared channel, are dropped and counted. Returns the chunk length
// and fills *channel_id and *part, PIGEON_ERR_TOO_LARGE when buf cannot
// hold the chunk (the datagram is consumed), or an error from the
// transport.
int pigeon_session_datagram_recv_any(pigeon_session *s,
                                     uint8_t *buf, size_t buf_len,
                                     uint64_t *channel_id,
                                     pigeon_datagram_part *part);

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

// --- Held datagram parts (section 12.5) ---
//
// A receive of one channel that draws another channel's datagram keeps it
// for that channel's receive instead of consuming it. Every function here
// runs with dg_recv_mu held.

static void dg_part_free(pigeon_dg_part *p)
{
    sodium_memzero(p->data, p->len);
    free(p);
}

// Frees every held part. Called with dg_recv_mu held.
static void dg_queue_clear(pigeon_session *s)
{
    pigeon_dg_part *p = s->dg_queue_head;
    while (p) {
        pigeon_dg_part *next = p->next;
        dg_part_free(p);
        p = next;
    }
    s->dg_queue_head = NULL;
    s->dg_queue_tail = NULL;
}

// Unlinks the held part after `prev` (the head when prev is NULL).
static pigeon_dg_part *dg_queue_unlink(pigeon_session *s, pigeon_dg_part *prev)
{
    pigeon_dg_part *p = prev ? prev->next : s->dg_queue_head;
    if (prev) prev->next = p->next;
    else s->dg_queue_head = p->next;
    if (s->dg_queue_tail == p) s->dg_queue_tail = prev;
    p->next = NULL;
    return p;
}

// Holds a verified part of another channel. When that channel already
// holds PIGEON_SESSION_DATAGRAM_QUEUE parts the oldest is dropped, the
// way a full transport queue drops its oldest; a dropped part is counted.
static void dg_queue_put(pigeon_session *s, const pigeon_record_datagram_header *hdr,
                         const uint8_t *chunk, size_t len)
{
    pigeon_dg_part *p = (pigeon_dg_part *)malloc(sizeof(*p) + len);
    if (!p) {
        atomic_fetch_add(&s->dg_dropped, 1);
        return;
    }
    p->next = NULL;
    p->hdr = *hdr;
    p->len = len;
    if (len > 0) memcpy(p->data, chunk, len);

    size_t held = 0;
    pigeon_dg_part *oldest_prev = NULL;
    bool have_oldest = false;
    pigeon_dg_part *prev = NULL;
    for (pigeon_dg_part *q = s->dg_queue_head; q; prev = q, q = q->next) {
        if (q->hdr.channel_id != hdr->channel_id) continue;
        if (!have_oldest) {
            have_oldest = true;
            oldest_prev = prev;
        }
        held++;
    }
    if (held >= PIGEON_SESSION_DATAGRAM_QUEUE) {
        dg_part_free(dg_queue_unlink(s, oldest_prev));
        atomic_fetch_add(&s->dg_dropped, 1);
    }
    if (s->dg_queue_tail) s->dg_queue_tail->next = p;
    else s->dg_queue_head = p;
    s->dg_queue_tail = p;
}

// --- Abort (section 14) ---

// Marks the session aborted, wipes every session-level key and closes
// the connection with application error 0x1 through the transport's
// abort hook. Callers must not hold any session lock. Stream keys are
// wiped by each stream the next time it is used, and by
// pigeon_stream_free.
static void session_abort(pigeon_session *s)
{
    if (atomic_exchange(&s->aborted, true)) return;
    if (s->transport.abort) s->transport.abort(s->transport.userdata, PIGEON_ABORT_ERROR_CODE);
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
    dg_queue_clear(s);
    pthread_cond_broadcast(&s->dg_cv); // a receiver waiting for the reader sees the abort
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
    atomic_init(&st->reset, false);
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

// The core is done with h: let the transport recycle it.
static void transport_release(pigeon_session *s, pigeon_stream_handle *h)
{
    if (s->transport.release_stream && h) s->transport.release_stream(s->transport.userdata, h);
}

// Resets a peer stream the session will not deliver, and releases it.
static void transport_discard(pigeon_session *s, pigeon_stream_handle *h)
{
    transport_reset(s, h);
    transport_release(s, h);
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

// Opens stream N = the next number with the given (already validated)
// name and writes its first frame (section 11.5).
static int session_open(pigeon_session *s, const uint8_t *name, size_t name_len,
                        pigeon_stream **out_stream)
{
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
        transport_discard(s, h);
        pthread_mutex_unlock(&s->open_mu);
        return PIGEON_ERR;
    }
    s->next_stream_number++;
    memcpy(st->name, name, name_len);
    st->name[name_len] = '\0';
    st->name_len = name_len;

    int rv = stream_derive(s, st);
    uint8_t frame[PIGEON_RECORD_OPEN_FRAME_MAX];
    size_t frame_len = 0;
    if (rv == PIGEON_OK &&
        pigeon_record_open_frame_seal(&st->send, st->number, name, name_len,
                                      frame, sizeof(frame), &frame_len) != PIGEON_RECORD_OK) {
        rv = PIGEON_ERR;
    }
    if (rv == PIGEON_OK &&
        s->transport.send_on_stream(s->transport.userdata, h, frame, frame_len) != 0) {
        rv = PIGEON_ERR;
    }
    pthread_mutex_unlock(&s->open_mu);

    if (rv != PIGEON_OK) {
        transport_discard(s, h);
        stream_destroy(st);
        return rv;
    }
    *out_stream = st;
    return PIGEON_OK;
}

int pigeon_session_open_stream(pigeon_session *s, const char *name,
                               pigeon_stream **out_stream)
{
    if (!s || !name || !out_stream) return PIGEON_ERR;
    *out_stream = NULL;
    size_t name_len = bounded_name_len(name);
    if (!pigeon_record_app_name_valid((const uint8_t *)name, name_len)) return PIGEON_ERR_NAME;
    return session_open(s, (const uint8_t *)name, name_len, out_stream);
}

int pigeon_session_open_library_stream(pigeon_session *s,
                                       const uint8_t *name, size_t name_len,
                                       pigeon_stream **out_stream)
{
    if (!s || !name || !out_stream) return PIGEON_ERR;
    *out_stream = NULL;
    if (!pigeon_record_reserved_name(name, name_len)) return PIGEON_ERR_NAME;
    return session_open(s, name, name_len, out_stream);
}

const uint8_t *pigeon_stream_name_bytes(const pigeon_stream *st, size_t *out_len)
{
    if (!st) {
        if (out_len) *out_len = 0;
        return NULL;
    }
    if (out_len) *out_len = st->name_len;
    return (const uint8_t *)st->name;
}

pigeon_stream_handle *pigeon_stream_transport_handle(const pigeon_stream *st)
{
    return st ? st->handle : NULL;
}

void pigeon_session_set_deliver_library_streams(pigeon_session *s, bool deliver)
{
    if (s) s->deliver_library_streams = deliver;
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
    if (pigeon_record_reserved_name(name, name_len) && !s->deliver_library_streams) {
        // A valid library name with no handler here: refused by local
        // stream policy with a reset (section 11.5).
        stream_destroy(st);
        return PIGEON_OK;
    }
    memcpy(st->name, name, name_len);
    st->name[name_len] = '\0';
    st->name_len = name_len;
    *outcome = FIRST_FRAME_OK;
    *out = st;
    return PIGEON_OK;
}

// Whether a stream carries exactly this name (name_len bytes; a library
// name starts with 0x00, which no application name does).
static bool stream_named(const pigeon_stream *st, const uint8_t *name, size_t name_len)
{
    return st->name_len == name_len && memcmp(st->name, name, name_len) == 0;
}

// Takes a buffered stream with this name (any name when name is NULL).
static pigeon_stream *take_buffered(pigeon_session *s, const uint8_t *name, size_t name_len)
{
    pigeon_stream *found = NULL;
    pthread_mutex_lock(&s->accept_mu);
    for (size_t i = 0; i < PIGEON_SESSION_MAX_INCOMING; i++) {
        if (s->incoming[i] && (!name || stream_named(s->incoming[i], name, name_len))) {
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

// Accepts the next peer-opened stream named `name` (name_len bytes), or
// any stream when name is NULL.
static int session_accept(pigeon_session *s, const uint8_t *name, size_t name_len,
                          pigeon_stream **out_stream)
{
    if (session_is_aborted(s)) return PIGEON_ERR_ABORTED;

    pigeon_stream *st = take_buffered(s, name, name_len);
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
        int t = s->transport.recv_on_stream(s->transport.userdata, h, frame,
                                            SESSION_FRAME_CAP, &got);
        if (t == PIGEON_TRANSPORT_FRAME_TOO_LARGE) {
            // A length over 1 MiB (section 4) aborts the session, whatever
            // stream carries it.
            transport_discard(s, h);
            session_abort(s);
            rv = PIGEON_ERR_PROTOCOL;
            break;
        }
        if (t != 0) {
            // The stream ended before its first frame was complete:
            // discard it without touching the seen-number state.
            transport_discard(s, h);
            continue;
        }
        first_frame_outcome outcome = FIRST_FRAME_DISCARD;
        pigeon_stream *in = NULL;
        rv = accept_first_frame(s, h, frame, got, &outcome, &in);
        if (rv != PIGEON_OK) {
            transport_discard(s, h);
            if (rv != PIGEON_ERR) session_abort(s);
            break;
        }
        if (outcome == FIRST_FRAME_DISCARD) {
            transport_discard(s, h);
            continue;
        }
        if (!name || stream_named(in, name, name_len)) {
            *out_stream = in;
            break;
        }
        if (!put_buffered(s, in)) {
            transport_discard(s, h);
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
    return session_accept(s, (const uint8_t *)name, name_len, out_stream);
}

int pigeon_session_accept_next_stream(pigeon_session *s, pigeon_stream **out_stream)
{
    if (!s || !out_stream) return PIGEON_ERR;
    *out_stream = NULL;
    return session_accept(s, NULL, 0, out_stream);
}

int pigeon_session_accept_library_stream(pigeon_session *s,
                                         const uint8_t *name, size_t name_len,
                                         pigeon_stream **out_stream)
{
    if (!s || !name || !out_stream) return PIGEON_ERR;
    *out_stream = NULL;
    if (!pigeon_record_reserved_name(name, name_len)) return PIGEON_ERR_NAME;
    return session_accept(s, name, name_len, out_stream);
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
    } else if (st->send_closed || atomic_load(&st->reset)) {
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
        if (t == PIGEON_TRANSPORT_FRAME_TOO_LARGE) {
            // A length over 1 MiB (section 4): an abort, not a reset of
            // this stream (section 14).
            rv = PIGEON_ERR_PROTOCOL;
            abort_session = true;
        } else if (t != 0) {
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
    } else if (atomic_load(&st->reset)) {
        rv = PIGEON_ERR;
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
    // No send_mu here: a sender may hold it while blocked in the
    // transport, and the reset is what unblocks it. The flag stops every
    // later send and close; the transport's reset fails the blocked one.
    atomic_store(&st->reset, true);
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
    if (!st) return;
    if (st->session) transport_release(st->session, st->handle);
    stream_destroy(st);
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
    int t = 0;
    pthread_mutex_lock(&s->primary_recv_mu);
    size_t got = 0;
    if (session_is_aborted(s)) {
        rv = PIGEON_ERR_ABORTED;
    } else if ((t = s->transport.recv_on_stream(s->transport.userdata, s->primary,
                                                frame, SESSION_FRAME_CAP, &got)) != 0) {
        if (t == PIGEON_TRANSPORT_FRAME_TOO_LARGE) rv = PIGEON_ERR_PROTOCOL; // section 4: abort
        else rv = t == PIGEON_TRANSPORT_TIMEOUT ? PIGEON_ERR_TIMEOUT : PIGEON_ERR_SESSION_LOST;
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
    dg_queue_clear(s);
    pthread_mutex_destroy(&s->masters_mu);
    pthread_mutex_destroy(&s->primary_send_mu);
    pthread_mutex_destroy(&s->primary_recv_mu);
    pthread_mutex_destroy(&s->open_mu);
    pthread_mutex_destroy(&s->accept_mu);
    pthread_mutex_destroy(&s->dg_send_mu);
    pthread_mutex_destroy(&s->dg_recv_mu);
    pthread_cond_destroy(&s->dg_cv);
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
    pthread_cond_init(&s->dg_cv, NULL);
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
        rv = primary_recv_empty(s, PIGEON_RECORD_TYPE_DATA);
        if (rv != PIGEON_OK && rv != PIGEON_ERR_TIMEOUT) rv = PIGEON_ERR_HANDSHAKE;
    }
    if (rv != PIGEON_OK) {
        session_destroy(s);
        return rv;
    }
    if (s->role == PIGEON_RECORD_ROLE_RESPONDER && s->transport.discard_datagrams) {
        // Every datagram that arrived before the confirm record verified
        // is dropped (section 7), not delivered once the session exists.
        s->transport.discard_datagrams(s->transport.userdata);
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
        // A handshake result builds at most one session. Nothing was
        // taken, but the buffers are wiped on this path as on every other.
        sodium_memzero(send_master, sizeof(send_master));
        sodium_memzero(recv_master, sizeof(recv_master));
        return PIGEON_ERR;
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
    uint8_t peer_static[PIGEON_RECORD_STATIC_KEY_LEN];
    char peer_id[PIGEON_INSTANCE_ID_LEN + 1];
    int rv = PIGEON_ERR;
    if (pigeon_noise_result_remote_static(args->handshake, peer_static) == PIGEON_NOISE_OK &&
        pigeon_instance_id_from_public_key(peer_static, peer_id, sizeof(peer_id)) == 0) {
        rv = pigeon_session_new_from_masters(&m, out);
    }
    if (rv == PIGEON_OK) {
        // Computed from the authenticated static key (section 3).
        memcpy((*out)->peer_static, peer_static, sizeof(peer_static));
        memcpy((*out)->peer_instance_id, peer_id, sizeof(peer_id));
    }
    sodium_memzero(send_master, sizeof(send_master));
    sodium_memzero(recv_master, sizeof(recv_master));
    return rv;
}

void pigeon_session_free(pigeon_session *s)
{
    if (!s) return;
    for (size_t i = 0; i < PIGEON_SESSION_MAX_INCOMING; i++) {
        if (s->incoming[i]) {
            transport_discard(s, s->incoming[i]->handle);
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

int pigeon_session_peer_static(const pigeon_session *s, uint8_t out[32])
{
    if (!s || !out) return PIGEON_ERR;
    memcpy(out, s->peer_static, sizeof(s->peer_static));
    return PIGEON_OK;
}

const char *pigeon_session_peer_instance_id(const pigeon_session *s)
{
    return s ? s->peer_instance_id : NULL;
}

const char *pigeon_session_route(const pigeon_session *s)
{
    return s ? s->route : NULL;
}

void pigeon_session_set_route(pigeon_session *s, const char *route, size_t route_len)
{
    if (!s || route_len > PIGEON_RECORD_ROUTE_MAX || (route_len > 0 && !route)) return;
    if (route_len > 0) memcpy(s->route, route, route_len);
    s->route[route_len] = '\0';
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
    if (rv != PIGEON_OK) {
        sodium_memzero(key, sizeof(key)); // never filled on this path; wiped like every other
        return rv;
    }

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

// Takes the oldest held part of this channel (of any channel when `any`).
// Called with dg_recv_mu held. Returns false when none is held; otherwise
// *rv is the chunk length, or PIGEON_ERR_TOO_LARGE when buf cannot hold it
// (the part is consumed).
static bool dg_take_held(pigeon_session *s, bool any, uint64_t channel,
                         uint8_t *buf, size_t buf_len,
                         pigeon_record_datagram_header *hdr, int *rv)
{
    pigeon_dg_part *prev = NULL;
    pigeon_dg_part *p = s->dg_queue_head;
    while (p && !any && p->hdr.channel_id != channel) {
        prev = p;
        p = p->next;
    }
    if (!p) return false;
    p = dg_queue_unlink(s, prev);
    if (p->len > buf_len) {
        *rv = PIGEON_ERR_TOO_LARGE;
    } else {
        if (p->len > 0) memcpy(buf, p->data, p->len);
        *hdr = p->hdr;
        *rv = (int)p->len;
    }
    dg_part_free(p);
    return true;
}

// Reads datagrams until one for this channel (any channel when `any`)
// passes every check (section 12.5), then returns its chunk length and
// header. A valid datagram of another declared channel is held for that
// channel's receive, not consumed.
//
// One reader at a time reads the transport (dg_reading). A receiver that
// finds a reader at work waits on dg_cv instead of entering the transport
// behind it, and re-checks the held parts every time the reader holds one
// for another channel or finishes: it never blocks in the transport with
// its own part already held. An abort wakes every waiter (session_abort).
static int session_datagram_recv(pigeon_session *s, bool any, uint64_t channel,
                                 uint8_t *buf, size_t buf_len,
                                 pigeon_record_datagram_header *hdr)
{
    if (!s->transport.recv_datagram) return PIGEON_ERR;
    int rv = PIGEON_ERR;
    pthread_mutex_lock(&s->dg_recv_mu);
    for (;;) {
        if (session_is_aborted(s)) {
            rv = PIGEON_ERR_ABORTED;
            pthread_mutex_unlock(&s->dg_recv_mu);
            return rv;
        }
        if (dg_take_held(s, any, channel, buf, buf_len, hdr, &rv)) {
            pthread_mutex_unlock(&s->dg_recv_mu);
            return rv;
        }
        if (!s->dg_reading) break;
        pthread_cond_wait(&s->dg_cv, &s->dg_recv_mu);
    }
    s->dg_reading = true;
    pthread_mutex_unlock(&s->dg_recv_mu);

    rv = PIGEON_ERR;
    uint8_t *in = (uint8_t *)malloc(SESSION_DATAGRAM_CAP);
    bool done = in == NULL;
    while (!done) {
        size_t got = 0;
        if (s->transport.recv_datagram(s->transport.userdata, in, SESSION_DATAGRAM_CAP, &got) != 0) {
            break;
        }
        // The plaintext cannot be longer than the datagram, so a scratch
        // of `got` bytes always holds the chunk; it is checked against the
        // caller's buffer only once the datagram is known to be theirs.
        uint8_t *chunk = (uint8_t *)malloc(got > 0 ? got : 1);
        if (!chunk) break;
        size_t chunk_len = 0;
        pthread_mutex_lock(&s->dg_recv_mu);
        bool aborted = session_is_aborted(s);
        int r = aborted ? PIGEON_RECORD_ERR_ARGUMENT
                        : pigeon_record_datagram_open(s->dg_recv_key, &s->dg_window, in, got,
                                                      hdr, chunk, got, &chunk_len);
        if (aborted) {
            rv = PIGEON_ERR_ABORTED;
            done = true;
        } else if (r == PIGEON_RECORD_ERR_ARGUMENT) {
            rv = PIGEON_ERR; // an allocation failed inside the record layer
            done = true;
        } else if (r != PIGEON_RECORD_OK || !datagram_channel_declared(s, hdr->channel_id)) {
            atomic_fetch_add(&s->dg_dropped, 1); // dropped silently and counted (section 12.5)
        } else if (any || hdr->channel_id == channel) {
            if (chunk_len > buf_len) {
                rv = PIGEON_ERR_TOO_LARGE; // consumed: it was this receiver's
            } else {
                if (chunk_len > 0) memcpy(buf, chunk, chunk_len);
                rv = (int)chunk_len;
            }
            done = true;
        } else {
            // Another channel's: keep it for its receive, and wake a
            // receiver that is waiting for exactly this.
            dg_queue_put(s, hdr, chunk, chunk_len);
            pthread_cond_broadcast(&s->dg_cv);
        }
        pthread_mutex_unlock(&s->dg_recv_mu);
        sodium_memzero(chunk, got > 0 ? got : 1);
        free(chunk);
    }
    free(in);

    pthread_mutex_lock(&s->dg_recv_mu);
    s->dg_reading = false;
    pthread_cond_broadcast(&s->dg_cv);
    pthread_mutex_unlock(&s->dg_recv_mu);
    return rv;
}

int pigeon_datagram_recv(pigeon_datagram *d, uint8_t *buf, size_t buf_len,
                         pigeon_datagram_part *part)
{
    if (!d || !d->session || !part || (buf_len > 0 && !buf)) return PIGEON_ERR;
    pigeon_record_datagram_header hdr;
    int rv = session_datagram_recv(d->session, false, d->channel_id, buf, buf_len, &hdr);
    if (rv < 0) return rv;
    part->msg_id = hdr.msg_id;
    part->index = hdr.index;
    part->total = hdr.total;
    return rv;
}

int pigeon_session_datagram_recv_any(pigeon_session *s,
                                     uint8_t *buf, size_t buf_len,
                                     uint64_t *channel_id,
                                     pigeon_datagram_part *part)
{
    if (!s || !channel_id || !part || (buf_len > 0 && !buf)) return PIGEON_ERR;
    pigeon_record_datagram_header hdr;
    int rv = session_datagram_recv(s, true, 0, buf, buf_len, &hdr);
    if (rv < 0) return rv;
    *channel_id = hdr.channel_id;
    part->msg_id = hdr.msg_id;
    part->index = hdr.index;
    part->total = hdr.total;
    return rv;
}

// --- Generated one-shot wire formats ---

//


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

// Handshake messages for the pairing purpose (section 6.7): message 1's
// payload is the relay's 32-byte admission challenge R (section 5.5);
// message 2 carries the 32-byte pairing secret.
#define PAIR_SECRET_LEN    PIGEON_NOISE_PSK_LEN
#define PAIR_CHALLENGE_LEN PIGEON_ADMIT_CHALLENGE_LEN
#define PAIR_MESSAGE1_LEN  (PIGEON_NOISE_MESSAGE1_OVERHEAD + PAIR_CHALLENGE_LEN)
#define PAIR_MESSAGE2_LEN  (PIGEON_NOISE_MESSAGE2_OVERHEAD + PAIR_SECRET_LEN)

_Static_assert(PAIR_MESSAGE1_LEN == 128, "pairing message 1 is 128 bytes");
_Static_assert(PAIR_MESSAGE2_LEN == 80, "pairing message 2 is 80 bytes");

// Primary-stream records (sections 7, 8.6, 11.4).
#define PAIR_CONFIRM_LEN        PIGEON_RECORD_OVERHEAD // data, empty
#define PAIR_VERDICT_LEN        1
#define PAIR_VERDICT_RECORD_LEN (PIGEON_RECORD_OVERHEAD + PAIR_VERDICT_LEN)
#define PAIR_CLOSE_LEN          PIGEON_RECORD_OVERHEAD // close, empty
#define PAIR_VERDICT_ACCEPT     0x01
#define PAIR_VERDICT_REJECT     0x00

// Every frame of the ceremony fits, with room to read (and refuse as a
// handshake failure) a session-shaped message 1; a larger one is
// refused by the transport (which never allocates more) and aborts the
// ceremony.
#define PAIR_FRAME_CAP 160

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

#define PAIRING_MS_PER_SECOND 1000u

// Wall-clock milliseconds, for the time left to a token's expiry.
static uint64_t pairing_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (uint64_t)ts.tv_sec * PAIRING_MS_PER_SECOND + (uint64_t)ts.tv_nsec / 1000000u;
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
    uint8_t  challenge[PAIR_CHALLENGE_LEN]; // initiator: the relay's R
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

// Arms (timeout_ms > 0) or clears (0) the transport's read deadline,
// when it has one (section 14).
static void pairing_deadline(pigeon_pairing *p, uint32_t timeout_ms, unsigned flags)
{
    if (p->transport.set_read_deadline) {
        (void)p->transport.set_read_deadline(p->transport.userdata, timeout_ms, flags);
    }
}

// Bounds the responder's blocking reads by the token's expiry (section
// 8.3): a listen parked before the first byte, or a handshake waiting for
// its next message, wakes when the token expires and fails with
// PIGEON_ERR_TOKEN_EXPIRED. This is independent of the handshake
// deadline, which does not start before the first byte (section 14).
// timeout_ms is clamped to what the hook takes; a wake before the expiry
// (a clamped wait) is a timeout, not an expiry (see pairing_recv).
static void pairing_arm_expiry(pigeon_pairing *p)
{
    if (!p->transport.set_read_cap) return;
    uint64_t now_ms = pairing_now_ms();
    uint64_t expiry = p->token->expiry;
    uint64_t left_ms = 0;
    if (expiry >= UINT64_MAX / PAIRING_MS_PER_SECOND) {
        left_ms = UINT32_MAX;
    } else if (expiry * PAIRING_MS_PER_SECOND > now_ms) {
        left_ms = expiry * PAIRING_MS_PER_SECOND - now_ms;
    }
    if (left_ms == 0) left_ms = 1; // already due: wake at once
    if (left_ms > UINT32_MAX) left_ms = UINT32_MAX;
    (void)p->transport.set_read_cap(p->transport.userdata, (uint32_t)left_ms);
}

static void pairing_clear_expiry(pigeon_pairing *p)
{
    if (p->transport.set_read_cap) (void)p->transport.set_read_cap(p->transport.userdata, 0);
}

// Aborts (section 14): wipes every key, steps the generated machine to
// Aborted, closes the connection with application error 0x1 through the
// transport's abort hook, and makes every later call fail. Returns rv
// for tail calls.
static int pairing_abort(pigeon_pairing *p, int rv)
{
    if (!p->aborted) {
        p->aborted = true;
        pairing_deadline(p, 0, 0);
        pairing_clear_expiry(p);
        if (p->transport.abort) p->transport.abort(p->transport.userdata, PIGEON_ABORT_ERROR_CODE);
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

// Reads one frame. A clean end of stream is PIGEON_ERR_SESSION_LOST, the
// deadline passing PIGEON_ERR_TIMEOUT (PIGEON_ERR_TOKEN_EXPIRED on a
// responder whose token has expired, section 8.3); a reset, a failure or
// a frame over PAIR_FRAME_CAP is PIGEON_ERR.
static int pairing_recv(pigeon_pairing *p, uint8_t frame[PAIR_FRAME_CAP], size_t *len)
{
    int rv = p->transport.recv_on_stream(p->transport.userdata, p->primary,
                                         frame, PAIR_FRAME_CAP, len);
    if (rv == PIGEON_TRANSPORT_STREAM_END) return PIGEON_ERR_SESSION_LOST;
    if (rv == PIGEON_TRANSPORT_TIMEOUT) {
        bool expired = p->role == PIGEON_PAIRING_ROLE_RESPONDER &&
                       pigeon_pairing_token_expired(p->token, pairing_now());
        return expired ? PIGEON_ERR_TOKEN_EXPIRED : PIGEON_ERR_TIMEOUT;
    }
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
    // The initiator's message 1 carries the relay's admission challenge.
    if (role == PIGEON_PAIRING_ROLE_INITIATOR && !a->challenge) return PIGEON_ERR;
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
    if (role == PIGEON_PAIRING_ROLE_INITIATOR) memcpy(p->challenge, a->challenge, PAIR_CHALLENGE_LEN);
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
    // The payload is the relay's admission challenge (section 5.5).
    uint8_t msg[PAIR_MESSAGE1_LEN];
    size_t n = 0;
    if (pigeon_noise_write_message1(p->hs, p->challenge, sizeof(p->challenge), msg, sizeof(msg),
                                    &n) != PIGEON_NOISE_OK ||
        n != PAIR_MESSAGE1_LEN) {
        return pairing_abort(p, PIGEON_ERR_HANDSHAKE);
    }
    // The initiator's deadline runs from the relay's challenge, just
    // before this call (section 14).
    pairing_deadline(p, PIGEON_PAIRING_DEADLINE_MS, 0);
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
    // The relay does not signal a match: the responder's deadline runs
    // from the first byte it reads (section 14).
    pairing_deadline(p, PIGEON_PAIRING_DEADLINE_MS, PIGEON_TRANSPORT_DEADLINE_FROM_FIRST_BYTE);
    pairing_arm_expiry(p);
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

    // The payload is the relay's admission challenge: the responder
    // checked it before the relay matched this listen
    // (pigeon_pairing_admit_check) and cannot know it here.
    uint8_t challenge[PAIR_CHALLENGE_LEN];
    size_t payload_len = 0;
    if (pigeon_noise_read_message1(p->hs, frame, n, challenge, sizeof(challenge), &payload_len) !=
            PIGEON_NOISE_OK ||
        payload_len != PAIR_CHALLENGE_LEN ||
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
    pairing_deadline(p, 0, 0); // the verdicts wait on people, not the network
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
    pairing_deadline(p, 0, 0); // the verdicts wait on people, not the network
    pairing_clear_expiry(p);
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
    // has arrived: once either primary stream ends the relay keeps the
    // bridge up only for a bounded drain, and a peer that closes early
    // could still lose a verdict in flight.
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

// --- Connect admission (🎯T97.7, section 5.5) ---

int pigeon_pairing_admit_check(void *userdata,
                               const uint8_t challenge[PIGEON_ADMIT_CHALLENGE_LEN],
                               const uint8_t *message1, size_t message1_len)
{
    const pigeon_pairing_admit_args *a = (const pigeon_pairing_admit_args *)userdata;
    if (!a || !a->token || !a->identity || !a->identity->dh || !challenge || !message1) {
        return PIGEON_ERR;
    }
    if (sodium_memcmp(a->token->responder_static, a->identity->public_key, PIGEON_NOISE_KEY_LEN) != 0) {
        return PIGEON_ERR;
    }
    // The exact length is checked before any DH (section 6.7).
    if (message1_len != PAIR_MESSAGE1_LEN) return PIGEON_ERR_HANDSHAKE;
    // The ceremony must be open: psk unconsumed, token unexpired.
    if (pigeon_pairing_token_expired(a->token, pairing_now())) return PIGEON_ERR_TOKEN_EXPIRED;
    if (pigeon_pairing_token_used(a->token)) return PIGEON_ERR_TOKEN_USED;
    if (sodium_init() < 0) return PIGEON_ERR;

    uint8_t prologue[PAIR_PROLOGUE_MAX];
    size_t prologue_len = pairing_prologue(a->token->relay_instance_id, prologue);
    pigeon_noise_handshake *hs = NULL;
    if (pigeon_noise_responder_new_with_static(&hs, a->identity, prologue, prologue_len) !=
        PIGEON_NOISE_OK) {
        return PIGEON_ERR;
    }
    // The responder's message 1 processing, as a pure check: the psk is
    // not needed until message 2, and nothing is written.
    uint8_t payload[PAIR_CHALLENGE_LEN];
    size_t payload_len = 0;
    int nrv = pigeon_noise_read_message1(hs, message1, message1_len, payload, sizeof(payload),
                                         &payload_len);
    pigeon_noise_handshake_free(hs);
    bool ok = nrv == PIGEON_NOISE_OK && payload_len == PAIR_CHALLENGE_LEN &&
              sodium_memcmp(payload, challenge, PAIR_CHALLENGE_LEN) == 0;
    sodium_memzero(payload, sizeof(payload));
    return ok ? PIGEON_OK : PIGEON_ERR_HANDSHAKE;
}

// --- Session handshake ---


// The protocol v2 session handshake (docs/protocol-v2.md sections 6, 7,
// 10 and 14): Noise_IKpsk2 with purpose "session" on the bridged primary
// stream, the route inside message 1's encrypted payload, the responder's
// record lookup by the initiator's authenticated static key, and key
// confirmation before the responder hands out a session.



// Message 1's payload is R || RL || route (section 6.7), R being the
// relay's admission challenge (section 5.5); message 2's is empty.
#define SESSION_CHALLENGE_LEN    PIGEON_ADMIT_CHALLENGE_LEN
#define SESSION_ROUTE_LEN_LEN    1
#define SESSION_PAYLOAD1_MIN     (SESSION_CHALLENGE_LEN + SESSION_ROUTE_LEN_LEN)
#define SESSION_PAYLOAD1_MAX     (SESSION_PAYLOAD1_MIN + PIGEON_SESSION_ROUTE_MAX)
#define SESSION_MESSAGE1_MIN_LEN (PIGEON_NOISE_MESSAGE1_OVERHEAD + SESSION_PAYLOAD1_MIN)
#define SESSION_MESSAGE1_MAX_LEN (PIGEON_NOISE_MESSAGE1_OVERHEAD + SESSION_PAYLOAD1_MAX)
#define SESSION_MESSAGE2_LEN     PIGEON_NOISE_MESSAGE2_OVERHEAD

_Static_assert(SESSION_MESSAGE1_MIN_LEN == 129, "session message 1 is at least 129 bytes");
_Static_assert(SESSION_MESSAGE1_MAX_LEN == 257, "session message 1 is at most 257 bytes");
_Static_assert(SESSION_MESSAGE1_MAX_LEN == PIGEON_ADMIT_MESSAGE1_MAX, "one message 1 limit");
_Static_assert(SESSION_MESSAGE2_LEN == 48, "session message 2 is 48 bytes");
_Static_assert(PIGEON_SESSION_ROUTE_MAX == PIGEON_RECORD_ROUTE_MAX, "one route limit");

// Every handshake frame fits; a larger one is refused by the transport
// (which never allocates more) and fails the handshake.
#define HS_FRAME_CAP SESSION_MESSAGE1_MAX_LEN

// Prologue (section 6.3): "pigeon/v2" || "session" || InstanceID(responder).
static const char k_session_prologue_version[] = "pigeon/v2";
static const char k_session_prologue_purpose[] = "session";
#define SESSION_PROLOGUE_LEN \
    (sizeof(k_session_prologue_version) - 1 + sizeof(k_session_prologue_purpose) - 1 + PIGEON_INSTANCE_ID_LEN)

typedef enum {
    HS_INITIATOR_START,
    HS_INITIATOR_SENT_MESSAGE1,
    HS_RESPONDER_START,
    HS_RESPONDER_SENT_MESSAGE2,
    HS_DONE, // a session was built, or the handshake failed
} hs_state;

struct pigeon_session_handshake {
    hs_state                state;
    bool                    initiator;
    pigeon_noise_handshake *noise;

    pigeon_transport        transport;
    pigeon_stream_handle   *primary;
    pigeon_dgchannel_def    datagrams[PIGEON_MAX_DATAGRAM_CHANNELS];
    size_t                  datagram_count;

    uint8_t                 local_static[PIGEON_NOISE_KEY_LEN];
    uint8_t                 psk[PIGEON_NOISE_PSK_LEN]; // initiator: from the record
    uint8_t                 challenge[SESSION_CHALLENGE_LEN]; // initiator: the relay's R
    char                    route[PIGEON_SESSION_ROUTE_MAX + 1];
    size_t                  route_len;

    pigeon_pairing_lookup_fn lookup;
    void                    *lookup_userdata;

    pigeon_noise_result    *result; // after message 2
};

// Arms (timeout_ms > 0) or clears (0) the transport's read deadline,
// when it has one (section 14).
static void hs_deadline(pigeon_session_handshake *hs, uint32_t timeout_ms, unsigned flags)
{
    if (hs->transport.set_read_deadline) {
        (void)hs->transport.set_read_deadline(hs->transport.userdata, timeout_ms, flags);
    }
}

// Ends the handshake: wipes every secret it holds. Returns rv.
static int hs_end(pigeon_session_handshake *hs, int rv)
{
    hs->state = HS_DONE;
    pigeon_noise_handshake_free(hs->noise);
    hs->noise = NULL;
    pigeon_noise_result_free(hs->result);
    hs->result = NULL;
    sodium_memzero(hs->psk, sizeof(hs->psk));
    sodium_memzero(hs->challenge, sizeof(hs->challenge));
    return rv;
}

// A failed handshake aborts (section 14): it ends, and the connection
// is closed with application error 0x1 so the peer learns nothing more.
static int hs_fail(pigeon_session_handshake *hs, int rv)
{
    hs_deadline(hs, 0, 0);
    if (hs->transport.abort) hs->transport.abort(hs->transport.userdata, PIGEON_ABORT_ERROR_CODE);
    return hs_end(hs, rv);
}

// A route is 0..128 bytes of UTF-8 with no 0x00 byte (section 6.7).
static bool route_valid(const char *route, size_t len)
{
    if (len > PIGEON_SESSION_ROUTE_MAX) return false;
    if (len == 0) return true;
    if (memchr(route, 0x00, len) != NULL) return false;
    return pigeon_record_utf8_valid((const uint8_t *)route, len);
}

static bool datagram_args_valid(const pigeon_session_handshake_args *a)
{
    return a->datagram_count <= PIGEON_MAX_DATAGRAM_CHANNELS &&
           (a->datagram_count == 0 || a->datagrams != NULL);
}

static int hs_alloc(const pigeon_session_handshake_args *a, bool initiator,
                    pigeon_session_handshake **out)
{
    pigeon_session_handshake *hs = (pigeon_session_handshake *)calloc(1, sizeof(*hs));
    if (!hs) return PIGEON_ERR;
    hs->initiator = initiator;
    hs->transport = *a->transport;
    hs->primary = a->primary;
    for (size_t i = 0; i < a->datagram_count; i++) hs->datagrams[i] = a->datagrams[i];
    hs->datagram_count = a->datagram_count;
    memcpy(hs->local_static, a->identity->public_key, PIGEON_NOISE_KEY_LEN);
    *out = hs;
    return PIGEON_OK;
}

static size_t session_prologue(const char instance_id[PIGEON_INSTANCE_ID_LEN + 1],
                               uint8_t out[SESSION_PROLOGUE_LEN])
{
    size_t off = 0;
    memcpy(out + off, k_session_prologue_version, sizeof(k_session_prologue_version) - 1);
    off += sizeof(k_session_prologue_version) - 1;
    memcpy(out + off, k_session_prologue_purpose, sizeof(k_session_prologue_purpose) - 1);
    off += sizeof(k_session_prologue_purpose) - 1;
    memcpy(out + off, instance_id, PIGEON_INSTANCE_ID_LEN);
    return off + PIGEON_INSTANCE_ID_LEN;
}

static bool common_args_valid(const pigeon_session_handshake_args *a)
{
    return a && a->identity && a->identity->dh && a->transport && a->primary &&
           a->transport->send_on_stream && a->transport->recv_on_stream &&
           datagram_args_valid(a);
}

int pigeon_session_handshake_initiator_new(const pigeon_session_handshake_args *a,
                                           pigeon_session_handshake **out)
{
    if (!out) return PIGEON_ERR;
    *out = NULL;
    if (!common_args_valid(a) || !a->record || !a->challenge) return PIGEON_ERR;
    const pigeon_pairing_record *rec = a->record;
    if (rec->role != PIGEON_PAIRING_ROLE_INITIATOR) return PIGEON_ERR;
    if (sodium_memcmp(rec->local_static_public, a->identity->public_key, PIGEON_NOISE_KEY_LEN) != 0) {
        return PIGEON_ERR;
    }
    const char *route = a->route ? a->route : "";
    size_t route_len = strnlen(route, PIGEON_SESSION_ROUTE_MAX + 1);
    if (!route_valid(route, route_len)) return PIGEON_ERR;
    if (sodium_init() < 0) return PIGEON_ERR;

    // The relay instance ID in the prologue is InstanceID(responder static
    // key), computed from the record's key, not taken from its ID field.
    char responder_id[PIGEON_INSTANCE_ID_LEN + 1];
    if (pigeon_instance_id_from_public_key(rec->peer_static_public, responder_id,
                                           sizeof(responder_id)) != 0) {
        return PIGEON_ERR;
    }
    pigeon_session_handshake *hs = NULL;
    if (hs_alloc(a, true, &hs) != PIGEON_OK) return PIGEON_ERR;
    memcpy(hs->psk, rec->pairing_secret, PIGEON_NOISE_PSK_LEN);
    memcpy(hs->challenge, a->challenge, SESSION_CHALLENGE_LEN);
    memcpy(hs->route, route, route_len);
    hs->route[route_len] = '\0';
    hs->route_len = route_len;

    uint8_t prologue[SESSION_PROLOGUE_LEN];
    size_t prologue_len = session_prologue(responder_id, prologue);
    if (pigeon_noise_initiator_new_with_static(&hs->noise, a->identity, rec->peer_static_public,
                                               prologue, prologue_len) != PIGEON_NOISE_OK) {
        pigeon_session_handshake_free(hs);
        return PIGEON_ERR;
    }
    hs->state = HS_INITIATOR_START;
    *out = hs;
    return PIGEON_OK;
}

int pigeon_session_handshake_responder_new(const pigeon_session_handshake_args *a,
                                           pigeon_session_handshake **out)
{
    if (!out) return PIGEON_ERR;
    *out = NULL;
    if (!common_args_valid(a) || !a->lookup) return PIGEON_ERR;
    if (sodium_init() < 0) return PIGEON_ERR;

    char own_id[PIGEON_INSTANCE_ID_LEN + 1];
    if (pigeon_instance_id_from_public_key(a->identity->public_key, own_id, sizeof(own_id)) != 0) {
        return PIGEON_ERR;
    }
    pigeon_session_handshake *hs = NULL;
    if (hs_alloc(a, false, &hs) != PIGEON_OK) return PIGEON_ERR;
    hs->lookup = a->lookup;
    hs->lookup_userdata = a->lookup_userdata;

    uint8_t prologue[SESSION_PROLOGUE_LEN];
    size_t prologue_len = session_prologue(own_id, prologue);
    if (pigeon_noise_responder_new_with_static(&hs->noise, a->identity,
                                               prologue, prologue_len) != PIGEON_NOISE_OK) {
        pigeon_session_handshake_free(hs);
        return PIGEON_ERR;
    }
    hs->state = HS_RESPONDER_START;
    *out = hs;
    return PIGEON_OK;
}

static int hs_send(pigeon_session_handshake *hs, const uint8_t *frame, size_t len)
{
    return hs->transport.send_on_stream(hs->transport.userdata, hs->primary, frame, len) == 0
               ? PIGEON_OK : PIGEON_ERR;
}

// Reads one frame. Any transport failure, a clean end of stream, or a
// frame over HS_FRAME_CAP fails the handshake; the deadline passing is
// PIGEON_ERR_TIMEOUT.
static int hs_recv(pigeon_session_handshake *hs, uint8_t frame[HS_FRAME_CAP], size_t *len)
{
    int rv = hs->transport.recv_on_stream(hs->transport.userdata, hs->primary,
                                          frame, HS_FRAME_CAP, len);
    if (rv == PIGEON_TRANSPORT_TIMEOUT) return PIGEON_ERR_TIMEOUT;
    return rv == 0 ? PIGEON_OK : PIGEON_ERR_HANDSHAKE;
}

int pigeon_session_handshake_write_message1(pigeon_session_handshake *hs)
{
    if (!hs) return PIGEON_ERR;
    if (hs->state != HS_INITIATOR_START) return PIGEON_ERR_STATE;

    // R || RL || route (sections 5.5 and 6.7).
    uint8_t payload[SESSION_PAYLOAD1_MAX];
    memcpy(payload, hs->challenge, SESSION_CHALLENGE_LEN);
    payload[SESSION_CHALLENGE_LEN] = (uint8_t)hs->route_len;
    memcpy(payload + SESSION_PAYLOAD1_MIN, hs->route, hs->route_len);
    size_t payload_len = SESSION_PAYLOAD1_MIN + hs->route_len;

    uint8_t msg[SESSION_MESSAGE1_MAX_LEN];
    size_t n = 0;
    int nrv = pigeon_noise_write_message1(hs->noise, payload, payload_len, msg, sizeof(msg), &n);
    sodium_memzero(payload, sizeof(payload));
    if (nrv != PIGEON_NOISE_OK || n != PIGEON_NOISE_MESSAGE1_OVERHEAD + payload_len) {
        return hs_fail(hs, PIGEON_ERR_HANDSHAKE);
    }
    // The initiator's deadline runs from the relay's challenge, which the
    // caller read just before this (section 14).
    hs_deadline(hs, PIGEON_SESSION_DEADLINE_MS, 0);
    if (hs_send(hs, msg, n) != PIGEON_OK) return hs_fail(hs, PIGEON_ERR);
    hs->state = HS_INITIATOR_SENT_MESSAGE1;
    return PIGEON_OK;
}

// Checks the record the lookup returned against the initiator's
// authenticated key and this side's identity (section 10, step 3).
static bool lookup_record_matches(const uint8_t local_static[PIGEON_NOISE_KEY_LEN],
                                  const pigeon_pairing_record *rec,
                                  const uint8_t rs[PIGEON_NOISE_KEY_LEN])
{
    return rec->role == PIGEON_PAIRING_ROLE_RESPONDER &&
           sodium_memcmp(rec->peer_static_public, rs, PIGEON_NOISE_KEY_LEN) == 0 &&
           sodium_memcmp(rec->local_static_public, local_static, PIGEON_NOISE_KEY_LEN) == 0;
}

// Parses payload1 = R || RL || route: the exact length, a valid route.
// Writes the route's offset and length.
static bool payload1_parse(const uint8_t *payload, size_t payload_len,
                           size_t *route_off, size_t *route_len)
{
    if (payload_len < SESSION_PAYLOAD1_MIN) return false;
    size_t rl = payload[SESSION_CHALLENGE_LEN];
    if (payload_len != SESSION_PAYLOAD1_MIN + rl) return false;
    if (!route_valid((const char *)payload + SESSION_PAYLOAD1_MIN, rl)) return false;
    *route_off = SESSION_PAYLOAD1_MIN;
    *route_len = rl;
    return true;
}

int pigeon_session_handshake_read_message1(pigeon_session_handshake *hs)
{
    if (!hs) return PIGEON_ERR;
    if (hs->state != HS_RESPONDER_START) return PIGEON_ERR_STATE;

    // The relay does not signal a match, so the responder's deadline
    // runs from the first byte it reads (section 14).
    hs_deadline(hs, PIGEON_SESSION_DEADLINE_MS, PIGEON_TRANSPORT_DEADLINE_FROM_FIRST_BYTE);
    uint8_t frame[HS_FRAME_CAP];
    size_t n = 0;
    int rv = hs_recv(hs, frame, &n);
    if (rv != PIGEON_OK) return hs_fail(hs, rv);
    // The exact length is checked before any DH (section 6.7).
    if (n < SESSION_MESSAGE1_MIN_LEN || n > SESSION_MESSAGE1_MAX_LEN) {
        return hs_fail(hs, PIGEON_ERR_HANDSHAKE);
    }

    uint8_t payload[SESSION_PAYLOAD1_MAX];
    size_t payload_len = 0;
    uint8_t rs[PIGEON_NOISE_KEY_LEN];
    if (pigeon_noise_read_message1(hs->noise, frame, n, payload, sizeof(payload),
                                   &payload_len) != PIGEON_NOISE_OK ||
        pigeon_noise_remote_static(hs->noise, rs) != PIGEON_NOISE_OK) {
        sodium_memzero(payload, sizeof(payload));
        return hs_fail(hs, PIGEON_ERR_HANDSHAKE);
    }
    // R || RL || route, with nothing after it. R is the relay's admission
    // challenge: the backend checked it before the relay matched this
    // listen (section 5.5), and the responder cannot know it, so it is
    // skipped here.
    size_t route_off = 0, route_len = 0;
    if (!payload1_parse(payload, payload_len, &route_off, &route_len)) {
        sodium_memzero(payload, sizeof(payload));
        return hs_fail(hs, PIGEON_ERR_HANDSHAKE);
    }
    memcpy(hs->route, payload + route_off, route_len);
    hs->route[route_len] = '\0';
    hs->route_len = route_len;
    sodium_memzero(payload, sizeof(payload));

    // The record is found by the authenticated static key, never by a
    // wire-supplied ID (section 10). No record: abort, and tell the peer
    // nothing (section 14).
    pigeon_pairing_record rec;
    memset(&rec, 0, sizeof(rec));
    bool found = hs->lookup(hs->lookup_userdata, rs, &rec) == 0 &&
                 lookup_record_matches(hs->local_static, &rec, rs);
    if (found) memcpy(hs->psk, rec.pairing_secret, PIGEON_NOISE_PSK_LEN);
    pigeon_pairing_record_wipe(&rec);
    if (!found) return hs_fail(hs, PIGEON_ERR_UNKNOWN_PEER);

    uint8_t msg[SESSION_MESSAGE2_LEN];
    int nrv = pigeon_noise_write_message2(hs->noise, hs->psk, NULL, 0, msg, sizeof(msg), &n);
    sodium_memzero(hs->psk, sizeof(hs->psk));
    if (nrv != PIGEON_NOISE_OK || n != SESSION_MESSAGE2_LEN) return hs_fail(hs, PIGEON_ERR_HANDSHAKE);
    if (pigeon_noise_handshake_finish(hs->noise, &hs->result) != PIGEON_NOISE_OK) {
        return hs_fail(hs, PIGEON_ERR_HANDSHAKE);
    }
    pigeon_noise_handshake_free(hs->noise);
    hs->noise = NULL;
    if (hs_send(hs, msg, n) != PIGEON_OK) return hs_fail(hs, PIGEON_ERR);
    hs->state = HS_RESPONDER_SENT_MESSAGE2;
    return PIGEON_OK;
}

// Builds the session from the finished handshake: the initiator's sends
// the confirm record, the responder's waits for it to verify (section 7).
static int hs_build_session(pigeon_session_handshake *hs, pigeon_session **out)
{
    pigeon_session_args sa = {
        .handshake = hs->result,
        .transport = &hs->transport,
        .primary = hs->primary,
        .datagrams = hs->datagram_count > 0 ? hs->datagrams : NULL,
        .datagram_count = hs->datagram_count,
    };
    pigeon_session *s = NULL;
    int rv = pigeon_session_new(&sa, &s);
    if (rv != PIGEON_OK) {
        // The responder's failed key confirmation is a handshake failure.
        if (!hs->initiator && rv != PIGEON_ERR_TIMEOUT) rv = PIGEON_ERR_HANDSHAKE;
        return hs_fail(hs, rv);
    }
    pigeon_session_set_route(s, hs->route, hs->route_len);
    hs_deadline(hs, 0, 0); // the handshake is done: the session has no deadline
    hs_end(hs, PIGEON_OK); // wipes what the handshake still holds
    *out = s;
    return PIGEON_OK;
}

int pigeon_session_handshake_read_message2(pigeon_session_handshake *hs, pigeon_session **out)
{
    if (!hs || !out) return PIGEON_ERR;
    *out = NULL;
    if (hs->state != HS_INITIATOR_SENT_MESSAGE1) return PIGEON_ERR_STATE;

    uint8_t frame[HS_FRAME_CAP];
    size_t n = 0;
    int rv = hs_recv(hs, frame, &n);
    if (rv != PIGEON_OK) return hs_fail(hs, rv);
    if (n != SESSION_MESSAGE2_LEN) return hs_fail(hs, PIGEON_ERR_HANDSHAKE);

    size_t payload_len = 0;
    int nrv = pigeon_noise_read_message2(hs->noise, hs->psk, frame, n, NULL, 0, &payload_len);
    sodium_memzero(hs->psk, sizeof(hs->psk));
    if (nrv != PIGEON_NOISE_OK || payload_len != 0) return hs_fail(hs, PIGEON_ERR_HANDSHAKE);
    if (pigeon_noise_handshake_finish(hs->noise, &hs->result) != PIGEON_NOISE_OK) {
        return hs_fail(hs, PIGEON_ERR_HANDSHAKE);
    }
    pigeon_noise_handshake_free(hs->noise);
    hs->noise = NULL;
    return hs_build_session(hs, out);
}

int pigeon_session_handshake_read_confirm(pigeon_session_handshake *hs, pigeon_session **out)
{
    if (!hs || !out) return PIGEON_ERR;
    *out = NULL;
    if (hs->state != HS_RESPONDER_SENT_MESSAGE2) return PIGEON_ERR_STATE;
    return hs_build_session(hs, out);
}

void pigeon_session_handshake_free(pigeon_session_handshake *hs)
{
    if (!hs) return;
    pigeon_noise_handshake_free(hs->noise);
    pigeon_noise_result_free(hs->result);
    sodium_memzero(hs, sizeof(*hs));
    free(hs);
}

int pigeon_session_connect(const pigeon_session_handshake_args *args, pigeon_session **out)
{
    if (!out) return PIGEON_ERR;
    *out = NULL;
    pigeon_session_handshake *hs = NULL;
    int rv = pigeon_session_handshake_initiator_new(args, &hs);
    if (rv == PIGEON_OK) rv = pigeon_session_handshake_write_message1(hs);
    if (rv == PIGEON_OK) rv = pigeon_session_handshake_read_message2(hs, out);
    pigeon_session_handshake_free(hs);
    return rv;
}

int pigeon_session_accept(const pigeon_session_handshake_args *args, pigeon_session **out)
{
    if (!out) return PIGEON_ERR;
    *out = NULL;
    pigeon_session_handshake *hs = NULL;
    int rv = pigeon_session_handshake_responder_new(args, &hs);
    if (rv == PIGEON_OK) rv = pigeon_session_handshake_read_message1(hs);
    if (rv == PIGEON_OK) rv = pigeon_session_handshake_read_confirm(hs, out);
    pigeon_session_handshake_free(hs);
    return rv;
}

// --- Connect admission (🎯T97.7, section 5.5) ---

int pigeon_session_admit_check(void *userdata,
                               const uint8_t challenge[PIGEON_ADMIT_CHALLENGE_LEN],
                               const uint8_t *message1, size_t message1_len)
{
    const pigeon_session_admit_args *a = (const pigeon_session_admit_args *)userdata;
    if (!a || !a->identity || !a->identity->dh || !a->lookup || !challenge || !message1) {
        return PIGEON_ERR;
    }
    // The exact length is checked before any DH (section 6.7).
    if (message1_len < SESSION_MESSAGE1_MIN_LEN || message1_len > SESSION_MESSAGE1_MAX_LEN) {
        return PIGEON_ERR_HANDSHAKE;
    }
    if (sodium_init() < 0) return PIGEON_ERR;
    char own_id[PIGEON_INSTANCE_ID_LEN + 1];
    if (pigeon_instance_id_from_public_key(a->identity->public_key, own_id, sizeof(own_id)) != 0) {
        return PIGEON_ERR;
    }
    uint8_t prologue[SESSION_PROLOGUE_LEN];
    size_t prologue_len = session_prologue(own_id, prologue);
    pigeon_noise_handshake *noise = NULL;
    if (pigeon_noise_responder_new_with_static(&noise, a->identity, prologue, prologue_len) !=
        PIGEON_NOISE_OK) {
        return PIGEON_ERR;
    }
    // The responder's message 1 processing, as a pure check: the
    // handshake is thrown away and nothing is written.
    uint8_t payload[SESSION_PAYLOAD1_MAX];
    size_t payload_len = 0;
    uint8_t rs[PIGEON_NOISE_KEY_LEN];
    int nrv = pigeon_noise_read_message1(noise, message1, message1_len, payload, sizeof(payload),
                                         &payload_len);
    if (nrv == PIGEON_NOISE_OK) nrv = pigeon_noise_remote_static(noise, rs);
    pigeon_noise_handshake_free(noise);
    size_t route_off = 0, route_len = 0;
    bool ok = nrv == PIGEON_NOISE_OK &&
              payload1_parse(payload, payload_len, &route_off, &route_len) &&
              sodium_memcmp(payload, challenge, SESSION_CHALLENGE_LEN) == 0;
    sodium_memzero(payload, sizeof(payload));
    if (!ok) return PIGEON_ERR_HANDSHAKE;

    pigeon_pairing_record rec;
    memset(&rec, 0, sizeof(rec));
    bool found = a->lookup(a->lookup_userdata, rs, &rec) == 0 &&
                 lookup_record_matches(a->identity->public_key, &rec, rs);
    pigeon_pairing_record_wipe(&rec);
    return found ? PIGEON_OK : PIGEON_ERR_UNKNOWN_PEER;
}

// The relay's admit requests are at most PIGEON_ADMIT_REQUEST_MAX bytes;
// a little slack lets an oversized one be read and refused rather than
// fail the control stream.
#define ADMIT_FRAME_CAP (PIGEON_ADMIT_REQUEST_MAX + 64)

int pigeon_admission_serve(const pigeon_transport *t, pigeon_stream_handle *control,
                           pigeon_admit_fn check, void *userdata)
{
    if (!t || !control || !check || !t->send_on_stream || !t->recv_on_stream) return PIGEON_ERR;
    uint8_t frame[ADMIT_FRAME_CAP];
    for (;;) {
        size_t n = 0;
        int rv = t->recv_on_stream(t->userdata, control, frame, sizeof(frame), &n);
        if (rv == PIGEON_TRANSPORT_STREAM_END) return PIGEON_OK;
        if (rv != 0) return PIGEON_ERR;
        // Without a sequence number there is nothing to answer.
        if (n < PIGEON_ADMIT_SEQ_LEN) continue;
        uint8_t verdict[PIGEON_ADMIT_VERDICT_LEN];
        memcpy(verdict, frame, PIGEON_ADMIT_SEQ_LEN);
        bool accept = false;
        size_t fixed = PIGEON_ADMIT_SEQ_LEN + PIGEON_ADMIT_CHALLENGE_LEN;
        if (n > fixed && n - fixed <= PIGEON_ADMIT_MESSAGE1_MAX) {
            accept = check(userdata, frame + PIGEON_ADMIT_SEQ_LEN, frame + fixed, n - fixed) ==
                     PIGEON_OK;
        }
        verdict[PIGEON_ADMIT_SEQ_LEN] = accept ? PIGEON_ADMIT_ACCEPT : PIGEON_ADMIT_REJECT;
        if (t->send_on_stream(t->userdata, control, verdict, sizeof(verdict)) != 0) {
            return PIGEON_ERR;
        }
    }
}

// --- Multi-client listener ---

//
// Multi-client listener (T45 remote-Listen L1). Mirrors Go's
// pigeon.Register / pigeon.Listener.Accept in api.go.
//
// Each accepted client rides its OWN end-to-end QUIC pipe: the backend
// holds one register control connection open for the instance's
// lifetime, then dials a fresh `listen` connection per client. The relay
// matches each arriving client to a parked listen and bridges the two
// connections opaquely. pigeon_listener_accept:
//
//   1. dials a listen connection (the dial-listen callback);
//   2. runs the v2 session handshake as the responder on its bridged
//      primary stream (docs/protocol-v2.md section 10), finding the
//      client's pairing record by its authenticated static key;
//   3. returns the session only after the client's confirm record
//      verifies (section 7). The session ADOPTS the listen transport
//      and closes it on pigeon_session_free.
//
// Admission (section 5.5): the relay sends admit requests on the
// register control stream; a thread started by pigeon_listener_init
// answers them with pigeon_session_admit_check before the relay matches
// any listen, and pigeon_listener_close joins it. When that thread ends
// on its own (the control stream ended or failed), the relay can admit
// no more connects for the instance: a blocked pigeon_listener_accept
// is woken (the listen transport is aborted) and it and every later
// accept fail with PIGEON_ERR_ADMISSION_ENDED (🎯T97.16).
//
// Memory: each accepted session owns its listen transport; the caller
// owns the session. The register control transport is owned by the
// listener and torn down by pigeon_listener_close.



struct pigeon_listener {
    // Register control transport. Kept open for the instance's
    // lifetime; the relay's admit requests arrive on its primary stream.
    pigeon_transport          control;
    pigeon_stream_handle     *control_primary;

    // Answers admit requests (section 5.5) while control_primary is set.
    pigeon_session_admit_args admit;
    pthread_t                 admit_thread;
    bool                      admit_running;

    // Guards admission_ended and inflight. The admission thread sets the
    // first when it ends and aborts the listen transport an accept is
    // blocked on (inflight, which that accept clears under the lock
    // before it lets the transport go).
    pthread_mutex_t           mu;
    bool                      admission_ended;
    pigeon_transport         *inflight;
    char                      instance_id[PIGEON_INSTANCE_ID_LEN + 1];
    pigeon_noise_static_key   identity;

    pigeon_listen_dialer      dial_listen;
    void                     *dial_userdata;
    void                    (*dial_userdata_free)(void *); // optional
    pigeon_listen_owner_fn    owner_close;
    pigeon_listen_owner_fn    owner_free;

    pigeon_pairing_lookup_fn  lookup;
    void                     *lookup_userdata;

    pigeon_dgchannel_def      datagrams[PIGEON_MAX_DATAGRAM_CHANNELS];
    size_t                    datagram_count;

    // Optional owned register-control closer, parked by pigeon_register
    // so pigeon_listener_close tears the control connection down. NULL
    // when the caller owns the control transport.
    void  (*owned_control_close)(void *t);
    void  (*owned_control_free)(void *t);
    void   *owned_control;

    bool                      closed;
};

// The admission thread: answers the relay's admit requests on the
// control stream until it ends or the listener closes it.
static void *admission_main(void *arg)
{
    pigeon_listener *l = (pigeon_listener *)arg;
    (void)pigeon_admission_serve(&l->control, l->control_primary, pigeon_session_admit_check,
                                 &l->admit);
    // The thread ends because the control stream did, or the listener is
    // being closed. Either way no accept can succeed from here on.
    pthread_mutex_lock(&l->mu);
    l->admission_ended = true;
    if (l->inflight != NULL && l->inflight->abort != NULL) {
        l->inflight->abort(l->inflight->userdata, PIGEON_ABORT_ERROR_CODE);
    }
    pthread_mutex_unlock(&l->mu);
    return NULL;
}

int pigeon_listener_init(const pigeon_listener_args *a, pigeon_listener **out)
{
    if (!out) return -1;
    *out = NULL;
    if (!a || !a->control || !a->identity || !a->identity->dh || !a->dial_listen || !a->lookup) {
        return -1;
    }
    if (a->datagram_count > PIGEON_MAX_DATAGRAM_CHANNELS ||
        (a->datagram_count > 0 && !a->datagrams)) {
        return -1;
    }
    // The same rules as the session: no channel ID 0, no duplicate IDs,
    // bounded names.
    for (size_t i = 0; i < a->datagram_count; i++) {
        if (a->datagrams[i].channel_id == 0) return -1;
        size_t nl = strnlen(a->datagrams[i].name, PIGEON_MAX_NAME_LEN);
        if (nl == 0 || nl >= PIGEON_MAX_NAME_LEN) return -1;
        for (size_t j = 0; j < i; j++) {
            if (a->datagrams[j].channel_id == a->datagrams[i].channel_id) return -1;
        }
    }

    pigeon_listener *l = (pigeon_listener *)calloc(1, sizeof(*l));
    if (!l) return -1;
    if (pigeon_instance_id_from_public_key(a->identity->public_key, l->instance_id,
                                           sizeof(l->instance_id)) != 0) {
        free(l);
        return -1;
    }
    if (pthread_mutex_init(&l->mu, NULL) != 0) {
        free(l);
        return -1;
    }
    l->control          = *a->control;
    l->identity         = *a->identity;
    l->dial_listen      = a->dial_listen;
    l->dial_userdata    = a->dial_userdata;
    l->owner_close      = a->owner_close;
    l->owner_free       = a->owner_free;
    l->lookup           = a->lookup;
    l->lookup_userdata  = a->lookup_userdata;
    for (size_t i = 0; i < a->datagram_count; i++) l->datagrams[i] = a->datagrams[i];
    l->datagram_count = a->datagram_count;
    l->control_primary  = a->control_primary;
    l->admit = (pigeon_session_admit_args){
        .identity = &l->identity,
        .lookup = l->lookup,
        .lookup_userdata = l->lookup_userdata,
    };
    if (l->control_primary != NULL) {
        if (pthread_create(&l->admit_thread, NULL, admission_main, l) != 0) {
            pthread_mutex_destroy(&l->mu);
            free(l);
            return -1;
        }
        l->admit_running = true;
    }
    *out = l;
    return 0;
}

const char *pigeon_listener_instance_id(const pigeon_listener *l)
{
    return l ? l->instance_id : NULL;
}

static bool listener_admission_ended(pigeon_listener *l)
{
    pthread_mutex_lock(&l->mu);
    bool ended = l->admission_ended;
    pthread_mutex_unlock(&l->mu);
    return ended;
}

int pigeon_listener_accept(pigeon_listener *l, pigeon_session **out_session)
{
    if (!out_session) return -1;
    *out_session = NULL;
    if (!l || l->closed) return -1;
    if (listener_admission_ended(l)) return PIGEON_ERR_ADMISSION_ENDED;

    // 1. Dial a fresh listen connection. The relay bridges a client onto
    //    it; message 1 is the first frame on the primary stream.
    pigeon_transport      tr;
    pigeon_stream_handle *primary = NULL;
    void                 *owner   = NULL;
    if (l->dial_listen(l->dial_userdata, &tr, &primary, &owner) != 0) {
        return listener_admission_ended(l) ? PIGEON_ERR_ADMISSION_ENDED : -1;
    }

    // Publish the listen transport so the admission thread can abort a
    // handshake blocked on it. If admission ended while the dial ran,
    // the abort already missed this transport: end it here.
    pthread_mutex_lock(&l->mu);
    bool ended = l->admission_ended;
    if (!ended) l->inflight = &tr;
    pthread_mutex_unlock(&l->mu);
    if (ended) {
        if (tr.abort) tr.abort(tr.userdata, PIGEON_ABORT_ERROR_CODE);
        if (l->owner_close && owner) l->owner_close(owner);
        if (l->owner_free  && owner) l->owner_free(owner);
        return PIGEON_ERR_ADMISSION_ENDED;
    }

    // 2. The session handshake, which returns a session only once the
    //    client's confirm record verified. A failed handshake tears the
    //    listen connection down and materialises no session.
    pigeon_session_handshake_args ha = {
        .identity = &l->identity,
        .lookup = l->lookup,
        .lookup_userdata = l->lookup_userdata,
        .transport = &tr,
        .primary = primary,
        .datagrams = l->datagram_count > 0 ? l->datagrams : NULL,
        .datagram_count = l->datagram_count,
    };
    pigeon_session *sess = NULL;
    int rv = pigeon_session_accept(&ha, &sess);
    pthread_mutex_lock(&l->mu);
    l->inflight = NULL;
    ended = l->admission_ended;
    pthread_mutex_unlock(&l->mu);
    if (rv != PIGEON_OK) {
        if (l->owner_close && owner) l->owner_close(owner);
        if (l->owner_free  && owner) l->owner_free(owner);
        // A handshake the admission thread cut short failed because of
        // that, not because of the client.
        return ended ? PIGEON_ERR_ADMISSION_ENDED : rv;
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
    // Stop the admission thread: closing (an owned) or aborting (a
    // borrowed) control transport fails its blocked read. Join it
    // before the transport's memory goes.
    if (l->owned_control != NULL && l->owned_control_close != NULL) {
        l->owned_control_close(l->owned_control);
    } else if (l->admit_running && l->control.abort) {
        l->control.abort(l->control.userdata, 0);
    }
    if (l->admit_running) {
        pthread_join(l->admit_thread, NULL);
        l->admit_running = false;
    }
    if (l->owned_control != NULL) {
        if (l->owned_control_free != NULL) l->owned_control_free(l->owned_control);
        l->owned_control = NULL;
    }
    if (l->dial_userdata_free != NULL && l->dial_userdata != NULL) {
        l->dial_userdata_free(l->dial_userdata);
        l->dial_userdata = NULL;
    }
    pthread_mutex_destroy(&l->mu);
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

    // Connection control (🎯T73.12). An abort on either endpoint closes
    // the pair: every later call on both fails. The deadline is recorded
    // only: loopback reads never block.
    bool     aborted;
    uint64_t abort_code;
    uint32_t deadline_ms;
    unsigned deadline_flags;
};

static bool lb_dead(const pigeon_loopback_endpoint *e)
{
    return !e || e->aborted;
}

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
    if (lb_dead(e)) return -1;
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
    if (lb_dead(e) || e->accept_count == 0) return -1;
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
    if (lb_dead(e) || !me || !me->in_use) return -1;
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
    loop_stream *me = (loop_stream *)h;
    if (lb_dead((pigeon_loopback_endpoint *)ud) || !me || !me->in_use) return -1;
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
    if (lb_dead(e) || !e->peer) return -1;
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
    if (lb_dead(e) || e->dgram_count == 0) return -1;
    size_t n = e->dgram_lens[e->dgram_head];
    if (n > buf_len) return -1;
    memcpy(buf, e->dgrams[e->dgram_head], n);
    e->dgram_head = (e->dgram_head + 1) % LOOP_MAX_PENDING;
    e->dgram_count--;
    *out_len = n;
    return 0;
}

static int lb_set_read_cap(void *ud, uint32_t timeout_ms)
{
    (void)timeout_ms; // loopback reads never block
    return ud ? 0 : -1;
}

static void lb_discard_datagrams(void *ud)
{
    pigeon_loopback_endpoint *e = (pigeon_loopback_endpoint *)ud;
    if (!e) return;
    e->dgram_head = e->dgram_tail = e->dgram_count = 0;
}

static int lb_set_read_deadline(void *ud, uint32_t timeout_ms, unsigned flags)
{
    pigeon_loopback_endpoint *e = (pigeon_loopback_endpoint *)ud;
    if (!e) return -1;
    e->deadline_ms = timeout_ms;
    e->deadline_flags = timeout_ms > 0 ? flags : 0;
    return 0;
}

static void lb_abort(void *ud, uint64_t app_error_code)
{
    pigeon_loopback_endpoint *e = (pigeon_loopback_endpoint *)ud;
    if (!e || e->aborted) return;
    e->aborted = true;
    e->abort_code = app_error_code;
    // The peer sees the connection close with the same code.
    if (e->peer && !e->peer->aborted) {
        e->peer->aborted = true;
        e->peer->abort_code = app_error_code;
    }
}

bool pigeon_loopback_aborted(const pigeon_loopback_endpoint *e, uint64_t *app_error_code)
{
    if (!e || !e->aborted) return false;
    if (app_error_code) *app_error_code = e->abort_code;
    return true;
}

uint32_t pigeon_loopback_read_deadline(const pigeon_loopback_endpoint *e, unsigned *flags)
{
    if (flags) *flags = e ? e->deadline_flags : 0;
    return e ? e->deadline_ms : 0;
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
    t->set_read_deadline = lb_set_read_deadline;
    t->abort           = lb_abort;
    t->set_read_cap    = lb_set_read_cap;
    t->discard_datagrams = lb_discard_datagrams;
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

// The responder's record lookup: the one record this pair holds.
static int test_pair_lookup(void *userdata, const uint8_t peer_static[PIGEON_NOISE_KEY_LEN],
                            pigeon_pairing_record *out)
{
    const pigeon_pairing_record *rec = (const pigeon_pairing_record *)userdata;
    if (memcmp(rec->peer_static_public, peer_static, PIGEON_NOISE_KEY_LEN) != 0) return -1;
    *out = *rec;
    return 0;
}

// Fills the record one side of a pairing would store (section 9).
static int test_pair_record(pigeon_pairing_record *r, uint8_t role,
                            const pigeon_keypair *local, const pigeon_keypair *peer,
                            const uint8_t secret[PIGEON_NOISE_PSK_LEN])
{
    memset(r, 0, sizeof(*r));
    r->role = role;
    memcpy(r->local_static_public, local->public_key, PIGEON_NOISE_KEY_LEN);
    memcpy(r->peer_static_public, peer->public_key, PIGEON_NOISE_KEY_LEN);
    memcpy(r->pairing_secret, secret, PIGEON_NOISE_PSK_LEN);
    return pigeon_instance_id_from_public_key(peer->public_key, r->peer_instance_id,
                                              sizeof(r->peer_instance_id));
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

    // Fresh static keys and a fresh pairing secret: no key is ever
    // supplied. The two records are what a pairing would have stored.
    pigeon_keypair ini, res;
    uint8_t secret[PIGEON_NOISE_PSK_LEN];
    pigeon_pairing_record ini_rec, res_rec;
    pigeon_session_handshake *ih = NULL;
    pigeon_session_handshake *rh = NULL;
    int rv = -1;
    if (pigeon_generate_keypair(&ini) != 0 || pigeon_generate_keypair(&res) != 0) goto out;
    pigeon_random_bytes(secret, sizeof(secret));
    if (test_pair_record(&ini_rec, PIGEON_PAIRING_ROLE_INITIATOR, &ini, &res, secret) != 0 ||
        test_pair_record(&res_rec, PIGEON_PAIRING_ROLE_RESPONDER, &res, &ini, secret) != 0) {
        goto out;
    }

    // The initiator's first stream is the primary stream (section 4).
    pigeon_stream_handle *ini_primary = NULL;
    pigeon_stream_handle *res_primary = NULL;
    pigeon_noise_static_key ini_key, res_key;
    pigeon_noise_static_key_from_keypair(&ini_key, &ini);
    pigeon_noise_static_key_from_keypair(&res_key, &res);
    if (it->open_stream(it->userdata, &ini_primary) != 0) goto out;
    // No relay, so no admission challenge: supply one (section 5.5).
    uint8_t challenge[PIGEON_ADMIT_CHALLENGE_LEN];
    pigeon_random_bytes(challenge, sizeof(challenge));
    pigeon_session_handshake_args ia = {
        .identity = &ini_key,
        .record = &ini_rec,
        .challenge = challenge,
        .transport = it,
        .primary = ini_primary,
        .datagrams = args->datagrams,
        .datagram_count = args->datagram_count,
    };
    if (pigeon_session_handshake_initiator_new(&ia, &ih) != PIGEON_OK) goto out;
    if (pigeon_session_handshake_write_message1(ih) != PIGEON_OK) goto out;

    if (rt->accept_stream(rt->userdata, &res_primary) != 0) goto out;
    pigeon_session_handshake_args ra = {
        .identity = &res_key,
        .lookup = test_pair_lookup,
        .lookup_userdata = &res_rec,
        .transport = rt,
        .primary = res_primary,
        .datagrams = args->datagrams,
        .datagram_count = args->datagram_count,
    };
    if (pigeon_session_handshake_responder_new(&ra, &rh) != PIGEON_OK) goto out;
    if (pigeon_session_handshake_read_message1(rh) != PIGEON_OK) goto out;

    // The initiator sends its confirm record first; the responder's
    // session exists only once that record verifies (section 7).
    if (pigeon_session_handshake_read_message2(ih, out_initiator) != PIGEON_OK) goto out;
    if (pigeon_session_handshake_read_confirm(rh, out_responder) != PIGEON_OK) {
        pigeon_session_free(*out_initiator);
        *out_initiator = NULL;
        goto out;
    }
    rv = 0;
out:
    pigeon_session_handshake_free(ih);
    pigeon_session_handshake_free(rh);
    pigeon_pairing_record_wipe(&ini_rec);
    pigeon_pairing_record_wipe(&res_rec);
    pigeon_secure_zero(&ini, sizeof(ini));
    pigeon_secure_zero(&res, sizeof(res));
    pigeon_secure_zero(secret, sizeof(secret));
    return rv;
}
