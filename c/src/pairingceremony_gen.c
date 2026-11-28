// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Code generated from protocol/*.yaml. DO NOT EDIT.

#include "pairingceremony_gen.h"
#include <string.h>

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

