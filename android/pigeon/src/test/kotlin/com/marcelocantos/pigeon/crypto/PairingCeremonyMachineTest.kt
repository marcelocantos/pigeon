// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package com.marcelocantos.pigeon.crypto

import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFailsWith

/**
 * Unit tests for the regenerated pairing-ceremony state machines (protocol
 * v2, docs/protocol-v2.md section 8). These exercise the spec produced by
 * `cmd/protogen protocol/pairing.yaml` — Go, Swift, Kotlin, C, TS, and
 * TLA+ outputs all share the same structure, and these tests pin the
 * Kotlin side to the spec.
 */
class PairingCeremonyMachineTest {

    // ---------- responder ----------

    @Test
    fun responderInitialStateIsIdle() {
        val m = PairingCeremonyResponderMachine()
        assertEquals(PairingCeremonyResponderState.Idle, m.state)
    }

    @Test
    fun responderHappyPath() {
        val m = PairingCeremonyResponderMachine()
        val fired = mutableListOf<PairingCeremonyProtocol.ActionID>()
        for (id in listOf(
            PairingCeremonyProtocol.ActionID.RegisterRelay,
            PairingCeremonyProtocol.ActionID.MintToken,
            PairingCeremonyProtocol.ActionID.WriteMessage2,
            PairingCeremonyProtocol.ActionID.VerifyConfirm,
            PairingCeremonyProtocol.ActionID.StoreRecord,
        )) {
            m.actions[id] = { fired.add(id) }
        }

        m.handleEvent(PairingCeremonyProtocol.EventID.PairBegin)
        assertEquals(PairingCeremonyResponderState.RegisteringRelay, m.state)
        m.handleEvent(PairingCeremonyProtocol.EventID.RelayRegistered)
        assertEquals(PairingCeremonyResponderState.WaitingForMessage1, m.state)
        m.handleEvent(PairingCeremonyProtocol.EventID.RecvMessage1)
        assertEquals(PairingCeremonyResponderState.AwaitingConfirm, m.state)
        m.handleEvent(PairingCeremonyProtocol.EventID.RecvConfirm)
        assertEquals(PairingCeremonyResponderState.AwaitingUserVerdict, m.state)
        m.handleEvent(PairingCeremonyProtocol.EventID.UserAccept)
        assertEquals(PairingCeremonyResponderState.AwaitingPeerVerdict, m.state)
        m.handleEvent(PairingCeremonyProtocol.EventID.RecvAcceptToResponder)
        assertEquals(PairingCeremonyResponderState.Paired, m.state)

        assertEquals(
            listOf(
                PairingCeremonyProtocol.ActionID.RegisterRelay,
                PairingCeremonyProtocol.ActionID.MintToken,
                PairingCeremonyProtocol.ActionID.WriteMessage2,
                PairingCeremonyProtocol.ActionID.VerifyConfirm,
                PairingCeremonyProtocol.ActionID.StoreRecord,
            ),
            fired,
        )
    }

    @Test
    fun responderRejectVerdicts() {
        val own = PairingCeremonyResponderMachine()
        own.handleEvent(PairingCeremonyProtocol.EventID.PairBegin)
        own.handleEvent(PairingCeremonyProtocol.EventID.RelayRegistered)
        own.handleEvent(PairingCeremonyProtocol.EventID.RecvMessage1)
        own.handleEvent(PairingCeremonyProtocol.EventID.RecvConfirm)
        own.handleEvent(PairingCeremonyProtocol.EventID.UserReject)
        assertEquals(PairingCeremonyResponderState.Rejected, own.state)

        val peer = PairingCeremonyResponderMachine()
        peer.handleEvent(PairingCeremonyProtocol.EventID.PairBegin)
        peer.handleEvent(PairingCeremonyProtocol.EventID.RelayRegistered)
        peer.handleEvent(PairingCeremonyProtocol.EventID.RecvMessage1)
        peer.handleEvent(PairingCeremonyProtocol.EventID.RecvConfirm)
        peer.handleEvent(PairingCeremonyProtocol.EventID.UserAccept)
        peer.handleEvent(PairingCeremonyProtocol.EventID.RecvRejectToResponder)
        assertEquals(PairingCeremonyResponderState.Rejected, peer.state)
    }

    @Test
    fun responderAbortBeforeConfirmKeepsPsk() {
        val m = PairingCeremonyResponderMachine()
        m.handleEvent(PairingCeremonyProtocol.EventID.PairBegin)
        m.handleEvent(PairingCeremonyProtocol.EventID.RelayRegistered)
        m.handleEvent(PairingCeremonyProtocol.EventID.RecvMessage1)
        assertEquals(PairingCeremonyResponderState.AwaitingConfirm, m.state)
        m.handleEvent(PairingCeremonyProtocol.EventID.Abort)
        assertEquals(PairingCeremonyResponderState.Aborted, m.state)
        assertEquals("false", m.responderPskConsumed)
    }

    @Test
    fun responderActionThrowingPropagates() {
        class Boom : RuntimeException()
        val m = PairingCeremonyResponderMachine()
        m.actions[PairingCeremonyProtocol.ActionID.RegisterRelay] = { throw Boom() }
        assertFailsWith<Boom> {
            m.handleEvent(PairingCeremonyProtocol.EventID.PairBegin)
        }
    }

    // ---------- initiator ----------

    @Test
    fun initiatorInitialStateIsIdle() {
        val m = PairingCeremonyInitiatorMachine()
        assertEquals(PairingCeremonyInitiatorState.Idle, m.state)
    }

    @Test
    fun initiatorHappyPath() {
        val m = PairingCeremonyInitiatorMachine()
        val fired = mutableListOf<PairingCeremonyProtocol.ActionID>()
        for (id in listOf(
            PairingCeremonyProtocol.ActionID.DecodeToken,
            PairingCeremonyProtocol.ActionID.WriteMessage1,
            PairingCeremonyProtocol.ActionID.ReadMessage2,
            PairingCeremonyProtocol.ActionID.StoreRecord,
        )) {
            m.actions[id] = { fired.add(id) }
        }

        m.handleEvent(PairingCeremonyProtocol.EventID.TokenAccepted)
        assertEquals(PairingCeremonyInitiatorState.ConnectingRelay, m.state)
        m.handleEvent(PairingCeremonyProtocol.EventID.RelayConnected)
        assertEquals(PairingCeremonyInitiatorState.AwaitingMessage2, m.state)
        m.handleEvent(PairingCeremonyProtocol.EventID.RecvMessage2)
        assertEquals(PairingCeremonyInitiatorState.AwaitingUserVerdict, m.state)
        m.handleEvent(PairingCeremonyProtocol.EventID.UserAccept)
        assertEquals(PairingCeremonyInitiatorState.AwaitingPeerVerdict, m.state)
        m.handleEvent(PairingCeremonyProtocol.EventID.RecvAcceptToInitiator)
        assertEquals(PairingCeremonyInitiatorState.Paired, m.state)

        assertEquals(
            listOf(
                PairingCeremonyProtocol.ActionID.DecodeToken,
                PairingCeremonyProtocol.ActionID.WriteMessage1,
                PairingCeremonyProtocol.ActionID.ReadMessage2,
                PairingCeremonyProtocol.ActionID.StoreRecord,
            ),
            fired,
        )
    }

    @Test
    fun initiatorExpiredTokenAborts() {
        val m = PairingCeremonyInitiatorMachine()
        m.handleEvent(PairingCeremonyProtocol.EventID.Abort)
        assertEquals(PairingCeremonyInitiatorState.Aborted, m.state)
    }

    @Test
    fun initiatorPeerReject() {
        val m = PairingCeremonyInitiatorMachine()
        m.handleEvent(PairingCeremonyProtocol.EventID.TokenAccepted)
        m.handleEvent(PairingCeremonyProtocol.EventID.RelayConnected)
        m.handleEvent(PairingCeremonyProtocol.EventID.RecvMessage2)
        m.handleEvent(PairingCeremonyProtocol.EventID.UserAccept)
        m.handleEvent(PairingCeremonyProtocol.EventID.RecvRejectToInitiator)
        assertEquals(PairingCeremonyInitiatorState.Rejected, m.state)
    }

    // ---------- protocol surface ----------

    @Test
    fun messageTypeWireValuesMatchYAML() {
        assertEquals("message1", PairingCeremonyProtocol.MessageType.Message1.value)
        assertEquals("message2", PairingCeremonyProtocol.MessageType.Message2.value)
        assertEquals("confirm", PairingCeremonyProtocol.MessageType.Confirm.value)
        assertEquals("accept_to_initiator", PairingCeremonyProtocol.MessageType.AcceptToInitiator.value)
        assertEquals("reject_to_initiator", PairingCeremonyProtocol.MessageType.RejectToInitiator.value)
        assertEquals("accept_to_responder", PairingCeremonyProtocol.MessageType.AcceptToResponder.value)
        assertEquals("reject_to_responder", PairingCeremonyProtocol.MessageType.RejectToResponder.value)
    }

    @Test
    fun actionIDWireValuesMatchYAML() {
        assertEquals("register_relay", PairingCeremonyProtocol.ActionID.RegisterRelay.value)
        assertEquals("mint_token", PairingCeremonyProtocol.ActionID.MintToken.value)
        assertEquals("write_message2", PairingCeremonyProtocol.ActionID.WriteMessage2.value)
        assertEquals("verify_confirm", PairingCeremonyProtocol.ActionID.VerifyConfirm.value)
        assertEquals("store_record", PairingCeremonyProtocol.ActionID.StoreRecord.value)
        assertEquals("decode_token", PairingCeremonyProtocol.ActionID.DecodeToken.value)
        assertEquals("write_message1", PairingCeremonyProtocol.ActionID.WriteMessage1.value)
        assertEquals("read_message2", PairingCeremonyProtocol.ActionID.ReadMessage2.value)
    }
}
