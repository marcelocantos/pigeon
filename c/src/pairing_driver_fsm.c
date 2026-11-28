// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#include "pigeon/pigeon.h" // the generated machine types
#include "pigeon/pairing_driver_fsm.h"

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
