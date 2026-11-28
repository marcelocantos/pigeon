// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package cwire

/*
#include "pigeon.h"
*/
import "C"
import "errors"

// The production pairing driver's FSM steps (c/src/pairing_driver_fsm.c),
// exposed so tests can replay them against the generated machines
// (🎯T60.4 conformance oracle). pairing.c calls exactly these helpers.

// PairingDriverReplayHappyPath replays the production pairing trace
// against the generated C machines.
func PairingDriverReplayHappyPath() error {
	if C.pigeon_pair_driver_replay_happy_path() != 0 {
		return errors.New("cwire: pairing driver trace rejected by generated machines")
	}
	return nil
}

func driverResult(rv C.int, actor string) error {
	if rv != 0 {
		return errors.New("cwire: " + actor + ": production driver step rejected by generated machine")
	}
	return nil
}

// DriverSetup: token minted, listen parked.
func (m *ResponderMachine) DriverSetup() error {
	return driverResult(C.pigeon_pair_driver_responder_setup(m.c), "responder")
}

// DriverOnMessage1: message 1 read, message 2 sent.
func (m *ResponderMachine) DriverOnMessage1() error {
	return driverResult(C.pigeon_pair_driver_responder_on_message1(m.c), "responder")
}

// DriverOnConfirm: confirm record verified; the code exists.
func (m *ResponderMachine) DriverOnConfirm() error {
	return driverResult(C.pigeon_pair_driver_responder_on_confirm(m.c), "responder")
}

// DriverUserVerdict: this side's verdict sent.
func (m *ResponderMachine) DriverUserVerdict(accept bool) error {
	return driverResult(C.pigeon_pair_driver_responder_user_verdict(m.c, C.bool(accept)), "responder")
}

// DriverPeerVerdict: the peer's verdict read.
func (m *ResponderMachine) DriverPeerVerdict(accept bool) error {
	return driverResult(C.pigeon_pair_driver_responder_peer_verdict(m.c, C.bool(accept)), "responder")
}

// DriverAbort: any failure.
func (m *ResponderMachine) DriverAbort() error {
	return driverResult(C.pigeon_pair_driver_responder_abort(m.c), "responder")
}

// DriverSetup: token accepted (version and expiry checked).
func (m *InitiatorMachine) DriverSetup() error {
	return driverResult(C.pigeon_pair_driver_initiator_setup(m.c), "initiator")
}

// DriverBeforeMessage1: relay connected; message 1 sent.
func (m *InitiatorMachine) DriverBeforeMessage1() error {
	return driverResult(C.pigeon_pair_driver_initiator_before_message1(m.c), "initiator")
}

// DriverOnMessage2: message 2 read, confirm sent; the code exists.
func (m *InitiatorMachine) DriverOnMessage2() error {
	return driverResult(C.pigeon_pair_driver_initiator_on_message2(m.c), "initiator")
}

// DriverUserVerdict: this side's verdict sent.
func (m *InitiatorMachine) DriverUserVerdict(accept bool) error {
	return driverResult(C.pigeon_pair_driver_initiator_user_verdict(m.c, C.bool(accept)), "initiator")
}

// DriverPeerVerdict: the peer's verdict read.
func (m *InitiatorMachine) DriverPeerVerdict(accept bool) error {
	return driverResult(C.pigeon_pair_driver_initiator_peer_verdict(m.c, C.bool(accept)), "initiator")
}

// DriverAbort: any failure.
func (m *InitiatorMachine) DriverAbort() error {
	return driverResult(C.pigeon_pair_driver_initiator_abort(m.c), "initiator")
}
