// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#include "pigeon/pairing_driver_fsm.h"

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
