// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#ifndef PIGEON_PAIRING_DRIVER_FSM_H
#define PIGEON_PAIRING_DRIVER_FSM_H


// 🎯T60.4 — pairing ceremony FSM stepping for production + tests.
//
// protocol/pairing.yaml is the transition SSoT (generated into
// pairingceremony_gen.c). pigeon_pair_* in pairing.c performs wire I/O only;
// every step()/handle_message() on the generated machines goes through these
// helpers so tests replay the same trace and fail when YAML and the driver
// diverge without a matching edit here.

int pigeon_pair_driver_acceptor_setup(pigeon_acceptor_machine *m);
int pigeon_pair_driver_acceptor_on_hello(pigeon_acceptor_machine *m);
int pigeon_pair_driver_acceptor_on_reveal_ok(pigeon_acceptor_machine *m);
int pigeon_pair_driver_acceptor_on_commit_fail(pigeon_acceptor_machine *m);
int pigeon_pair_driver_acceptor_after_code_derived(pigeon_acceptor_machine *m);
int pigeon_pair_driver_acceptor_after_user_confirm(pigeon_acceptor_machine *m);
int pigeon_pair_driver_acceptor_on_peer_confirm(pigeon_acceptor_machine *m);

int pigeon_pair_driver_initiator_setup(pigeon_initiator_machine *m);
int pigeon_pair_driver_initiator_before_hello(pigeon_initiator_machine *m);
int pigeon_pair_driver_initiator_on_welcome(pigeon_initiator_machine *m);
int pigeon_pair_driver_initiator_after_reveal_sent(pigeon_initiator_machine *m);
int pigeon_pair_driver_initiator_after_user_confirm(pigeon_initiator_machine *m);
int pigeon_pair_driver_initiator_on_peer_confirm(pigeon_initiator_machine *m);

// Replay the production happy-path trace (no wire I/O). Returns 0 when both
// machines reach Paired; -1 if any generated transition rejects a step.
int pigeon_pair_driver_replay_happy_path(void);

#endif // PIGEON_PAIRING_DRIVER_FSM_H
