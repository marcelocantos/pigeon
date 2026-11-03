// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package cwire

/*
#include "pigeon.h"
*/
import "C"
import "errors"

// PairingDriverReplayHappyPath replays the production pigeon_pair_* FSM trace
// against the generated C machines (🎯T60.4 conformance oracle).
func PairingDriverReplayHappyPath() error {
	if C.pigeon_pair_driver_replay_happy_path() != 0 {
		return errors.New("cwire: pairing driver trace rejected by generated machines")
	}
	return nil
}

func (m *AcceptorMachine) driverErr() error {
	return errors.New("cwire: acceptor: production driver trace rejected by generated machine")
}

func (m *AcceptorMachine) DriverSetup() error {
	if C.pigeon_pair_driver_acceptor_setup(m.c) != 0 {
		return m.driverErr()
	}
	return nil
}

func (m *AcceptorMachine) DriverOnHello() error {
	if C.pigeon_pair_driver_acceptor_on_hello(m.c) != 0 {
		return m.driverErr()
	}
	return nil
}

func (m *AcceptorMachine) DriverOnRevealOK() error {
	if C.pigeon_pair_driver_acceptor_on_reveal_ok(m.c) != 0 {
		return m.driverErr()
	}
	return nil
}

func (m *AcceptorMachine) DriverAfterCodeDerived() error {
	if C.pigeon_pair_driver_acceptor_after_code_derived(m.c) != 0 {
		return m.driverErr()
	}
	return nil
}

func (m *AcceptorMachine) DriverAfterUserConfirm() error {
	if C.pigeon_pair_driver_acceptor_after_user_confirm(m.c) != 0 {
		return m.driverErr()
	}
	return nil
}

func (m *AcceptorMachine) DriverOnPeerConfirm() error {
	if C.pigeon_pair_driver_acceptor_on_peer_confirm(m.c) != 0 {
		return m.driverErr()
	}
	return nil
}

func (m *InitiatorMachine) driverErr() error {
	return errors.New("cwire: initiator: production driver trace rejected by generated machine")
}

func (m *InitiatorMachine) DriverSetup() error {
	if C.pigeon_pair_driver_initiator_setup(m.c) != 0 {
		return m.driverErr()
	}
	return nil
}

func (m *InitiatorMachine) DriverBeforeHello() error {
	if C.pigeon_pair_driver_initiator_before_hello(m.c) != 0 {
		return m.driverErr()
	}
	return nil
}

func (m *InitiatorMachine) DriverOnWelcome() error {
	if C.pigeon_pair_driver_initiator_on_welcome(m.c) != 0 {
		return m.driverErr()
	}
	return nil
}

func (m *InitiatorMachine) DriverAfterRevealSent() error {
	if C.pigeon_pair_driver_initiator_after_reveal_sent(m.c) != 0 {
		return m.driverErr()
	}
	return nil
}

func (m *InitiatorMachine) DriverAfterUserConfirm() error {
	if C.pigeon_pair_driver_initiator_after_user_confirm(m.c) != 0 {
		return m.driverErr()
	}
	return nil
}

func (m *InitiatorMachine) DriverOnPeerConfirm() error {
	if C.pigeon_pair_driver_initiator_on_peer_confirm(m.c) != 0 {
		return m.driverErr()
	}
	return nil
}
