// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#ifndef PIGEON_PAIRING_DRIVER_FSM_H
#define PIGEON_PAIRING_DRIVER_FSM_H

#include <stdbool.h>

// 🎯T60.4 — pairing ceremony FSM stepping for production + tests.
//
// protocol/pairing.yaml is the transition SSoT (generated into
// pairingceremony_gen.c). The v2 pairing driver in pairing.c performs the
// wire I/O and cryptography; every step()/handle_message() on the
// generated machines goes through these helpers, so tests replay the
// same trace and fail when the YAML and the driver diverge without a
// matching edit here. Each helper returns 0 when the generated machine
// accepted the step and -1 when it rejected it.

// Responder (the side that shows the QR code).
int pigeon_pair_driver_responder_setup(pigeon_responder_machine *m);      // token minted, listen parked
int pigeon_pair_driver_responder_on_message1(pigeon_responder_machine *m); // message 2 sent
int pigeon_pair_driver_responder_on_confirm(pigeon_responder_machine *m);  // confirm verified; code exists
int pigeon_pair_driver_responder_user_verdict(pigeon_responder_machine *m, bool accept);
int pigeon_pair_driver_responder_peer_verdict(pigeon_responder_machine *m, bool accept);
int pigeon_pair_driver_responder_abort(pigeon_responder_machine *m);

// Initiator (the side that scans the QR code).
int pigeon_pair_driver_initiator_setup(pigeon_initiator_machine *m);           // token accepted
int pigeon_pair_driver_initiator_before_message1(pigeon_initiator_machine *m); // relay connected
int pigeon_pair_driver_initiator_on_message2(pigeon_initiator_machine *m);     // confirm sent; code exists
int pigeon_pair_driver_initiator_user_verdict(pigeon_initiator_machine *m, bool accept);
int pigeon_pair_driver_initiator_peer_verdict(pigeon_initiator_machine *m, bool accept);
int pigeon_pair_driver_initiator_abort(pigeon_initiator_machine *m);

// Replay the production happy-path trace (no wire I/O). Returns 0 when
// both machines reach Paired; -1 if any generated transition rejects a
// step.
int pigeon_pair_driver_replay_happy_path(void);

#endif // PIGEON_PAIRING_DRIVER_FSM_H
