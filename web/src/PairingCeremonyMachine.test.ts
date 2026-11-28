// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Unit tests for the regenerated pairing-ceremony state machines (protocol
// v2, docs/protocol-v2.md section 8). These exercise the spec produced by
// `cmd/protogen protocol/pairing.yaml` and pin the TypeScript outputs to
// the same shape used by Go, Swift, Kotlin, C, and TLA+.

import { describe, it } from "node:test";
import assert from "node:assert/strict";
import {
  PairingCeremonyResponderState,
  PairingCeremonyInitiatorState,
  PairingCeremonyProtocol,
  PairingCeremonyResponderMachine,
  PairingCeremonyInitiatorMachine,
} from "./PairingCeremonyMachine.js";

const Ev = PairingCeremonyProtocol.EventID;
const Act = PairingCeremonyProtocol.ActionID;

describe("responder state machine", () => {
  it("starts in Idle", () => {
    const m = new PairingCeremonyResponderMachine();
    assert.equal(m.state, PairingCeremonyResponderState.Idle);
  });

  it("walks the happy path with the spec's action firing order", () => {
    const m = new PairingCeremonyResponderMachine();
    const fired: PairingCeremonyProtocol.ActionID[] = [];
    for (const id of [Act.RegisterRelay, Act.MintToken, Act.WriteMessage2, Act.VerifyConfirm, Act.StoreRecord]) {
      m.actions.set(id, () => { fired.push(id); });
    }

    m.handleEvent(Ev.PairBegin);
    assert.equal(m.state, PairingCeremonyResponderState.RegisteringRelay);
    m.handleEvent(Ev.RelayRegistered);
    assert.equal(m.state, PairingCeremonyResponderState.WaitingForMessage1);
    m.handleEvent(Ev.RecvMessage1);
    assert.equal(m.state, PairingCeremonyResponderState.AwaitingConfirm);
    m.handleEvent(Ev.RecvConfirm);
    assert.equal(m.state, PairingCeremonyResponderState.AwaitingUserVerdict);
    assert.equal(m.responderPskConsumed, "true");
    m.handleEvent(Ev.UserAccept);
    assert.equal(m.state, PairingCeremonyResponderState.AwaitingPeerVerdict);
    m.handleEvent(Ev.RecvAcceptToResponder);
    assert.equal(m.state, PairingCeremonyResponderState.Paired);

    assert.deepEqual(fired, [Act.RegisterRelay, Act.MintToken, Act.WriteMessage2, Act.VerifyConfirm, Act.StoreRecord]);
  });

  it("ends Rejected on either side's reject verdict", () => {
    const own = new PairingCeremonyResponderMachine();
    for (const ev of [Ev.PairBegin, Ev.RelayRegistered, Ev.RecvMessage1, Ev.RecvConfirm, Ev.UserReject]) {
      own.handleEvent(ev);
    }
    assert.equal(own.state, PairingCeremonyResponderState.Rejected);

    const peer = new PairingCeremonyResponderMachine();
    for (const ev of [Ev.PairBegin, Ev.RelayRegistered, Ev.RecvMessage1, Ev.RecvConfirm, Ev.UserAccept,
      Ev.RecvRejectToResponder]) {
      peer.handleEvent(ev);
    }
    assert.equal(peer.state, PairingCeremonyResponderState.Rejected);
  });

  it("aborts before confirm without consuming the psk", () => {
    const m = new PairingCeremonyResponderMachine();
    for (const ev of [Ev.PairBegin, Ev.RelayRegistered, Ev.RecvMessage1, Ev.Abort]) {
      m.handleEvent(ev);
    }
    assert.equal(m.state, PairingCeremonyResponderState.Aborted);
    assert.equal(m.responderPskConsumed, "false");
  });

  it("propagates an action that throws", () => {
    const m = new PairingCeremonyResponderMachine();
    class Boom extends Error {}
    m.actions.set(Act.RegisterRelay, () => {
      throw new Boom();
    });
    assert.throws(() => m.handleEvent(Ev.PairBegin), Boom);
  });
});

describe("initiator state machine", () => {
  it("starts in Idle", () => {
    const m = new PairingCeremonyInitiatorMachine();
    assert.equal(m.state, PairingCeremonyInitiatorState.Idle);
  });

  it("walks the happy path with the spec's action firing order", () => {
    const m = new PairingCeremonyInitiatorMachine();
    const fired: PairingCeremonyProtocol.ActionID[] = [];
    for (const id of [Act.DecodeToken, Act.WriteMessage1, Act.ReadMessage2, Act.StoreRecord]) {
      m.actions.set(id, () => { fired.push(id); });
    }

    m.handleEvent(Ev.TokenAccepted);
    assert.equal(m.state, PairingCeremonyInitiatorState.ConnectingRelay);
    m.handleEvent(Ev.RelayConnected);
    assert.equal(m.state, PairingCeremonyInitiatorState.AwaitingMessage2);
    m.handleEvent(Ev.RecvMessage2);
    assert.equal(m.state, PairingCeremonyInitiatorState.AwaitingUserVerdict);
    m.handleEvent(Ev.UserAccept);
    assert.equal(m.state, PairingCeremonyInitiatorState.AwaitingPeerVerdict);
    m.handleEvent(Ev.RecvAcceptToInitiator);
    assert.equal(m.state, PairingCeremonyInitiatorState.Paired);

    assert.deepEqual(fired, [Act.DecodeToken, Act.WriteMessage1, Act.ReadMessage2, Act.StoreRecord]);
  });

  it("aborts on an expired token", () => {
    const m = new PairingCeremonyInitiatorMachine();
    m.handleEvent(Ev.Abort);
    assert.equal(m.state, PairingCeremonyInitiatorState.Aborted);
  });

  it("ends Rejected on the responder's reject verdict", () => {
    const m = new PairingCeremonyInitiatorMachine();
    for (const ev of [Ev.TokenAccepted, Ev.RelayConnected, Ev.RecvMessage2, Ev.UserAccept, Ev.RecvRejectToInitiator]) {
      m.handleEvent(ev);
    }
    assert.equal(m.state, PairingCeremonyInitiatorState.Rejected);
  });
});

describe("protocol surface", () => {
  it("MessageType wire values match the YAML", () => {
    assert.equal(PairingCeremonyProtocol.MessageType.Message1, "message1");
    assert.equal(PairingCeremonyProtocol.MessageType.Message2, "message2");
    assert.equal(PairingCeremonyProtocol.MessageType.Confirm, "confirm");
    assert.equal(PairingCeremonyProtocol.MessageType.AcceptToInitiator, "accept_to_initiator");
    assert.equal(PairingCeremonyProtocol.MessageType.RejectToInitiator, "reject_to_initiator");
    assert.equal(PairingCeremonyProtocol.MessageType.AcceptToResponder, "accept_to_responder");
    assert.equal(PairingCeremonyProtocol.MessageType.RejectToResponder, "reject_to_responder");
  });

  it("ActionID wire values match the YAML", () => {
    assert.equal(Act.RegisterRelay, "register_relay");
    assert.equal(Act.MintToken, "mint_token");
    assert.equal(Act.WriteMessage2, "write_message2");
    assert.equal(Act.VerifyConfirm, "verify_confirm");
    assert.equal(Act.StoreRecord, "store_record");
    assert.equal(Act.DecodeToken, "decode_token");
    assert.equal(Act.WriteMessage1, "write_message1");
    assert.equal(Act.ReadMessage2, "read_message2");
  });
});
