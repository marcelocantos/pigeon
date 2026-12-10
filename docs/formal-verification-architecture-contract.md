# Formal verification architecture contract (v2)

**Target:** 🎯T55.1 (architecture contract). **Implementation of this contract**
(live guards, generated `SessionEnrollment.tla`, TLC cfg, negative oracle module)
is **🎯T55.2** — not claimed here.

**Audience:** protogen maintainers, TLC operators, and anyone arguing session
security from a green `make bullseye`.

> **Status under protocol v2 (🎯T73).** Nothing in this contract is a security
> claim about the shipped protocol. The v2 handshakes' security (key and
> pairing-secret secrecy, forward secrecy, injective agreement, route secrecy,
> pairing only with the token's psk) is checked by the ProVerif models in
> `formal/proverif` (`scripts/formal-proverif.sh`, a `make bullseye` step),
> within the abstractions those models list. TLC checks lifecycle only, with
> no attacker: honest-run invariants of the pairing flow
> (`PairingCeremony.tla`), the transport phase (`SessionMachine.tla`) and path
> switching (`PathSwitch.tla`). `SessionEnrollment.tla` (§2.2) does not exist,
> and the §5 invariants are not model-checked by TLC.

**Related:** [`formal-state-machines.md`](formal-state-machines.md),
[`session-protocol.md`](session-protocol.md), [`DESIGN.md`](DESIGN.md) §4,
[`audit/fable-2026-07.md`](audit/fable-2026-07.md) F7, bullseye 🎯T39.2 (achieved),
🎯T55 (identified).

---

## 1. Versioned supersession of 🎯T39.2

🎯T39.2 (achieved 2026-05-06) remains **historical fact** in the ledger: at that
time the authoritative model-checked pairing surface was
`formal/PairingCeremony.tla`, and the authoritative transport surface was
`formal/SessionMachine.tla`, joined by a `ValidPairingRecord(r)` operator.

**Contract v2** is a **forward supersession** for work under 🎯T55 / 🎯T55.2. It
does **not** rewrite or reopen 🎯T39.2. It names what must become true before
pigeon may claim the Session Phase-1 invariants are model-checked
(see §5).

| Aspect | 🎯T39.2 (achieved) | Contract v2 (🎯T55.1 → 🎯T55.2) |
|--------|-------------------|----------------------------------|
| Authoritative TLC modules | 2 (`PairingCeremony`, `SessionMachine`) | **4** (§2) |
| Session YAML Pairing phase (`Handshake` since 🎯T74) | Not exported (`Session_Pairing` suppressed) | Exported as **`SessionEnrollment.tla`** (§2.2) |
| Join to transport | `ValidPairingRecord` only | **`ValidPairingRecord`** (ceremony → enrollment) + **`EnrollmentComplete`** (enrollment → transport) (§3) |
| Composed session TLA+ | Forbidden (already) | Still forbidden; legacy names banned (§2.3) |
| PathSwitch | Not part of T39.2 acceptance | **Listed** as fourth module; documents `api.go` / legacy fidelity gap (§2.4) |

---

## 2. Four authoritative TLC modules

Each module is checked **independently** with its own `.cfg`. There is **no**
composed pairing+session+transport spec in TLC.

### 2.1 `formal/PairingCeremony.tla`

- **Source:** `protocol/pairing.yaml` via `cmd/protogen`.
- **Scope:** The v2 pairing flow (responder / initiator): handshake, code,
  verdicts and record (docs/protocol-v2.md section 8). Honest runs only;
  `protocol/tla.go` emits no adversary actions for it.
- **Role:** Proves ceremony-level properties and **`PairingProducesValidRecord`**
  (postcondition form of `ValidPairingRecord` on the implicit record at `Paired`).
- **CI:** `./tlc PairingCeremony` (existing `PairingCeremony.cfg`).

### 2.2 `formal/SessionEnrollment.tla` (planned — 🎯T55.2)

- **Source:** `protocol/session.yaml` **Handshake** phase only (`ExportTLAPhase "Handshake"`;
  named Pairing before 🎯T74).
- **Scope:** Token lifecycle, ECDH + confirmation path in the unified session YAML,
  `paired_devices`, device secret, the v2 reconnect handshake
  (**`Paired` → `LookupRecord` → `AwaitConfirm` → `SessionActive`**) and
  `paired_devices`. Honest runs: `session.yaml` declares no adversary. 🎯T74
  removed the v1 enrollment sketch that shared the phase (token lifecycle,
  ECDH and code exchange, device secret) with its adversary actions and
  `adversary_guard`: no TLC module ever ran them.
- **Why technically required for 🎯T55:** The invariants in
  §5 live in the Handshake phase variables and transitions of `session.yaml`. They
  are **not** in `PairingCeremony.tla` (different protocol slice) and are **not**
  checked by `SessionMachine.tla` (Transport-only export). Without this module,
  F7’s “model-checked by nothing” gap remains.
- **Naming:** **`SessionEnrollment.tla`** is the canonical export name. Protogen
  must **not** emit `Session_Pairing.tla` (deprecated duplicate naming).

**Status at 🎯T55.1:** File **does not exist** yet; protogen still skips Pairing
phase export (see `cmd/protogen/main.go`). That is expected until 🎯T55.2.

### 2.3 `formal/SessionMachine.tla`

- **Source:** `protocol/session.yaml` **Transport** phase only.
- **Scope:** Path selection, candidate-pair handshake, health monitor, backoff,
  dispatcher bindings — **transport-only budget**.
- **Initial state:** `Init` sets `backend_state = backend_RelayConnected` (and
  matching client transport entry). Pairing/enrollment states may appear as
  constants in generated output but are **not** part of the checked transition
  system.
- **Properties:** Only Transport-phase invariants and leads-to properties listed
  in `SessionMachine.cfg` (see `docs/session-protocol.md` §Transport Properties).
- **CI:** `./tlc SessionMachine`.

**Forbidden artifacts (must not be reintroduced):**

| Artifact | Reason |
|----------|--------|
| `formal/Session.tla` | Composed cross-phase spec; state space explosion (historical incident) |
| `formal/Session_Pairing.tla` | Deprecated name; use `SessionEnrollment.tla` |

Protogen already suppresses composed `Session.tla`; Handshake phase export remains
off until renamed to `SessionEnrollment.tla` in 🎯T55.2.

### 2.4 `formal/PathSwitch.tla`

- **Source:** Generated from `protocol/pathswitch.yaml` (the legacy LAN
  path-switch slice), **not** from `session.yaml`; its cfg checks every
  property that YAML declares (🎯T97.1).
- **Role:** Standing TLC step in `make bullseye` alongside the two session-related
  specs today; guards against unbounded rot in path-switch semantics that
  `SessionMachine` alone does not pin to `api.go` (entropy audit ENT-006; 🎯T55
  fidelity gate).
- **Not** a substitute for `SessionEnrollment` or `PairingCeremony`.

---

## 3. Interface contracts (checkable predicates)

Cross-machine properties use **modus ponens** between local proofs, not a joined
TLC model.

### 3.1 `ValidPairingRecord(r)` — **PairingCeremony → SessionEnrollment**

**Definition** (already shared across specs):

```tla
ValidPairingRecord(r) ==
  r.peer_static_pub /= "none" /\ r.pairing_secret /= "none" /\
  r.peer_instance_id = InstanceIDOf(r.peer_static_pub)
```

This is the protocol v2 record shape (docs/protocol-v2.md section 9): the
peer's authenticated static key, the pairing secret (the session psk), and
an instance ID computed from the key. `protocol/pairing.yaml` and
`protocol/session.yaml` carry the same definition.

| Side | Obligation |
|------|------------|
| **Producer** (`PairingCeremony.tla`) | **`PairingProducesValidRecord`:** whenever acceptor or initiator reaches `Paired`, the record built from received peer fields satisfies `ValidPairingRecord`. |
| **Consumer** (`SessionEnrollment.tla`) | **Assumption:** any persisted enrollment input derived from ceremony success satisfies `ValidPairingRecord` before enrollment transitions mutate `paired_devices` / secrets. |

This preserves the 🎯T39.2 join **and** refines it: ceremony hands off to
**enrollment**, not directly to transport.

### 3.2 `EnrollmentComplete(e)` — **SessionEnrollment → SessionMachine**

**Definition** (contract; to be emitted into TLA+ in 🎯T55.2):

```tla
EnrollmentComplete(e) ==
  /\ e.peer_static \in e.paired_devices
  /\ e.backend_session = backend_SessionActive
  /\ e.client_session = client_SessionActive
  /\ e.confirmed_session_key = SessionKey(e.client_eph, e.backend_eph)
```

Where `e` bundles the enrollment-facing slice of state at the
**`SessionActive` choke point** (both actors), immediately before
`session_established` moves the backend/client into Transport (`RelayConnected`).

| Side | Obligation |
|------|------------|
| **Producer** (`SessionEnrollment.tla`) | **`EnrollmentCompletes`:** any reachable state where both sides have completed enrollment (backend and client in `SessionActive` with consistent `paired_devices`, a verified confirm record) satisfies `EnrollmentComplete`. |
| **Consumer** (`SessionMachine.tla`) | **Assumption:** transport execution starts from a world where enrollment has completed — equivalently, reconnection may skip ceremony/enrollment and begin at `RelayConnected` with a **`ValidPairingRecord`**-compatible persisted record, but **must not** violate transport invariants under that axiom. |

**Note:** `SessionMachine` today does not re-check Phase-1 invariants; it
**assumes** enrollment already enforced them. That is intentional (transport-only
budget).

---

## 4. Bounded state space (`SessionEnrollment.cfg`)

🎯T55.2 must ship a TLC config that keeps enrollment checking **sub-second** on
developer machines (same engineering bar as `SessionMachine`):

1. **Phase export only** — Handshake phase variables from `session.yaml`;
   no Transport states in the same module.
2. **Channel elimination** — protogen’s single-slot `received_*` structs (no
   sequence channels).
3. **No adversary** — `session.yaml` declares none (🎯T74); attacker
   properties are ProVerif's (`formal/proverif/session.pv`).
4. **Finite constants** — bounded static-key/ephemeral-key universes (pattern:
   `PairingCeremony.cfg` / `SessionMachine.cfg`); document chosen bounds in the
   cfg comment block.
5. **No composed spec** — do not “fix” vacuity by joining modules.

---

## 5. 🎯T55 invariants (SessionEnrollment scope)

These must be listed in **`SessionEnrollment.cfg` `INVARIANTS`** and must be
**non-vacuous** when 🎯T55 closes:

| Property | Intent |
|----------|--------|
| `AuthRequiresCompletedPairing` | `SessionActive` ⇒ device ∈ `paired_devices` |
| `SessionRequiresKeyConfirmation` | `SessionActive` ⇒ the accepted confirm record was sealed under this handshake's keys (§5.1) |

Until 🎯T74 this table listed five invariants. `NoTokenReuse`,
`DeviceSecretSecrecy` and `MitMPrevented` (and `MitMDetectedByCodeMismatch`)
were properties of the v1 enrollment sketch and its adversary, and were
removed with it. With no adversary in the phase, the two that remain are
honest-run lifecycle properties; the security they once stood for is
ProVerif's.

### 5.1 `SessionRequiresKeyConfirmation` (protocol v2, 🎯T73.4)

Protocol v2 removed the v1 plaintext activation exchange and its
client-chosen nonce (docs/protocol-v2.md section 19), so the v1
`NoNonceReuse` property and `nonce_fresh` guard are gone. Replay protection is key confirmation
(docs/protocol-v2.md section 7): a replayed message 1 meets a fresh
responder ephemeral, and only a confirm record sealed under keys from both
of this handshake's ephemerals moves the backend to `SessionActive`.

In `session.yaml` the backend's only way into `SessionActive` is
`AwaitConfirm → SessionActive` on `recv session_confirm` guarded by
`confirm_valid`, and the invariant is:

```tla
SessionRequiresKeyConfirmation ==
  backend_state = backend_SessionActive =>
    (backend_session_eph /= "none" /\
     confirmed_session_key = SessionKey(received_client_eph, backend_session_eph))
```

`protocol/formal_verification_contract_test.go` checks the guard and that
the invariant mentions the fresh ephemeral. `session.yaml` no longer models
the replaying attacker: its `session_replay` adversary action went with the
v1 adversary block (🎯T74). Replay resistance is ProVerif's injective
agreement (`formal/proverif/session.pv`).

### 5.2 Semantic negative oracle (🎯T55.2)

Following `formal/PairingCeremonyOracleBroken.tla`, ship
**`formal/SessionEnrollmentOracleBroken.tla`**: a deliberate mutation (e.g. drop
the `confirm_valid` guard) such that TLC **must**
report an invariant violation. Wired into CI negative-control script (same class
as existing pairing oracle broken test).

**At 🎯T55.1:** only the **pattern** is specified; the broken module is **not**
required to exist yet. **`protocol/formal_verification_contract_test.go`**
enforces wiring **when** `SessionEnrollment.tla` exists — it does not fail
merely because 🎯T55.2 landed.

---

## 6. What bullseye runs today vs contract v2

| Module | In `make bullseye` TLC step today | Checks 🎯T55 invariants |
|--------|-----------------------------------|------------------------------|
| `PairingCeremony` | Yes | No (ceremony slice) |
| `SessionMachine` | Yes | No (transport only) |
| `PathSwitch` | Yes | No |
| `SessionEnrollment` | **No** (not generated) | **Required** for 🎯T55 |

Do **not** claim Session Phase-1 security invariants are model-checked until
`SessionEnrollment` is on the bullseye TLC line with §4–§5 satisfied.

---

## 7. Explicit non-claims

- **No** runtime Session security implementation (wire fixes, executor changes)
  is part of 🎯T55.1 or this contract.
- **No** claim that `SessionEnrollment.tla` already exists in the tree.
- **No** composed `Session.tla` / `Session_Pairing.tla`.
- **`SessionMachine` stays transport-only** — do not add Phase-1 invariants to
  `SessionMachine.cfg` as a shortcut.

---

## 8. 🎯T55.2 implementation checklist (reference)

1. Protogen: export the Handshake phase as `formal/SessionEnrollment.tla`; keep
   suppressing `Session.tla` and `Session_Pairing.tla`.
2. Add `SessionEnrollment.cfg` (§4) with §5 invariants.
3. Keep `SessionRequiresKeyConfirmation` and the `confirm_valid` guard
   (protocol v2, §5.1) in `session.yaml`; regenerate.
4. Add `SessionEnrollmentOracleBroken.tla` + CI negative oracle (§5.2).
5. Extend `make bullseye` TLC step: `./tlc SessionEnrollment` and bump expected
   success count.
6. Update prose in `session-protocol.md` / `DESIGN.md` only as needed to point
   here; preserve 🎯T39.2 achievement text in bullseye history.

---

## 9. One-paragraph summary

> Verify pigeon session security with **four independent TLC modules**
> (`PairingCeremony`, **`SessionEnrollment`**, `SessionMachine`, `PathSwitch`),
> never a composed session spec. Ceremony proves **`ValidPairingRecord`** into
> enrollment; enrollment proves **`EnrollmentComplete`** into transport.
> **`SessionMachine` keeps a transport-only property budget.** The 🎯T55
> invariants are checked only in **`SessionEnrollment`**, with the
> **`confirm_valid`** guard and **`SessionRequiresKeyConfirmation`**, plus a
> **semantic negative oracle**. 🎯T39.2 remains achieved history; this document
> is **versioned forward supersession** for 🎯T55.2 implementation.
