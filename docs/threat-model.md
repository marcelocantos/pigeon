# Threat model

Generated from [`docs/security-claims.yaml`](security-claims.yaml) by
`python3 -I scripts/check-security-claims.py --write`; do not edit it by hand.
`make bullseye` fails when this file differs from what the claims file produces,
and when a claim's check is missing, was skipped, did not run, or has never been
shown red. Each entry is a claim the documents make, the attacker it is against,
the attack, the defence, the check that decides it, and what it does not cover.

## Attackers

- **network** (12): An attacker on the network path between the endpoints and the relay, or between the endpoints.
- **relay** (30): The relay itself, or an attacker who controls it: it sees every connection and byte, and can drop, delay, reorder, replay, inject and truncate.
- **stranger** (11): A stranger who knows an instance ID but holds no pairing record and no token.
- **token-holder** (7): A holder of a copied pairing token (a QR code seen or copied before it is used or expires).
- **device-key** (7): A holder of a stolen device key: an endpoint's static private key, its pairing records, or both.
- **hostile-input** (9): Anyone who can put bytes in front of a parser: a peer, the relay, the network, or a file.
- **other-relay** (2): Another relay that an endpoint also uses, or that a client connects through.
- **build** (5): Whoever supplies the software to the user: the build, its dependencies, and the release path.
- **assurance** (11): Nobody: a claim about the verification itself (how the checks are run, and that they can fail), which every other claim relies on.

## Attacker: network

An attacker on the network path between the endpoints and the relay, or between the endpoints.

### `record-layer-construction`

Records are sealed with ChaCha20-Poly1305 under per-stream keys derived from the handshake, with a sealed stream name, authenticated close records, and datagrams under their own key with a replay window.

- **Attack:** A network or relay attacker who could read or alter records because the construction used one key, an unauthenticated type, or a plaintext name.
- **Defence:** Section 11 and 12's key derivation and record format.
- **Check:**
  - `ctest:test_record.c:KDF is HKDF-SHA256 with empty salt (independent libsodium oracle)` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `ctest:test_record.c:record = type || ChaChaPoly(key, 0^4||LE64(n), ad = type, p)` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `ctest:test_record.c:streams: first frame is LE64(N)||0x01||ct||tag; no name on the wire` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `proverif:records:RL1` (red: ProVerif mutant M11; ProVerif mutant M12; ProVerif mutant M13; ProVerif mutant M14; ProVerif mutant M15; ProVerif mutant M17)
  - `proverif:records:RL3` (red: ProVerif mutant M14; ProVerif mutant M16)
- **Residue:** The record models have no counters or replay windows (the TLA+ models cover them). The 64-entry window is checked by the window tests (record-datagram-once).
- **Made in:** `README.md`, `CLAUDE.md`

### `record-stream-in-order`

A stream delivers an in-order prefix of what was sent: no record is skipped, duplicated, reordered or replayed within a stream.

- **Attack:** A network attacker drops, duplicates, reorders or replays a record within a stream.
- **Defence:** A per-stream record counter in the nonce: the receiver accepts only the next counter (section 11.2).
- **Check:**
  - `tlc:RecordLayer:StreamInOrder` (red: TLC mutant of RecordLayer violating StreamInOrder)
  - `ctest:test_record.c:record: a forged record at the expected counter leaves state alone` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:c/test/csdke2e:TestTamper/drop-data/*` (red: tamper mutation `nonce-fixed` (8a73e34))
  - `go:c/test/csdke2e:TestTamper/dup-data/*` (red: tamper mutation `nonce-fixed` (8a73e34))
  - `go:c/test/csdke2e:TestTamper/reorder-data/*` (red: tamper mutation `nonce-fixed` (8a73e34))
  - `go:c/test/csdke2e:TestTamper/replay-in-stream/*` (red: tamper mutation `nonce-fixed` (8a73e34))
- **Residue:** TLA+ bounds are small (2 streams, 2 messages, 3 datagrams); abstractions (symbolic AEAD, one direction) are listed at the top of RecordLayer.tla.
- **Made in:** `README.md`, `SECURITY.md`

### `record-datagram-once`

Each datagram is delivered at most once: a duplicate, a replay within the 64-entry window and a replay older than the window are all dropped.

- **Attack:** A network attacker duplicates or replays datagrams.
- **Defence:** A 64-entry replay window over an explicit 64-bit sequence number (section 12.4).
- **Check:**
  - `tlc:RecordLayer:DatagramAtMostOnce` (red: TLC mutant of RecordLayer violating DatagramAtMostOnce)
  - `ctest:test_record.c:datagrams: duplicates dropped; a forgery at the next seq is harmless` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `ctest:test_record.c:window: in-order, reordered, duplicate, too-old, 2^64-1` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `ctest:test_record.c:datagrams: reordered within 64 accepted; 64 behind dropped` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:c/test/csdke2e:TestTamper/dg-dup-all/*` (red: tamper mutation `dg-window-skip` (8a73e34))
  - `go:c/test/csdke2e:TestTamper/dg-replay-window/*` (red: tamper mutation `dg-window-skip` (8a73e34))
  - `go:c/test/csdke2e:TestTamper/dg-replay-old/*` (red: tamper mutation `dg-window-too-old` (8a73e34))
- **Residue:** Nothing beyond the limits stated in the claim.
- **Made in:** `README.md`, `SECURITY.md`

### `record-window-authentic-only`

Only an authentic datagram moves the replay window, and replay and counter state change only after the tag verifies.

- **Attack:** An attacker injects forged datagrams or records with high sequence numbers to push the window past genuine traffic (audit M7).
- **Defence:** Replay and counter state are committed only after the AEAD tag verifies (sections 11.2, 11.6, 12.4).
- **Check:**
  - `tlc:RecordLayer:WindowFollowsAccepted` (red: TLC mutant of RecordLayer violating WindowFollowsAccepted)
  - `ctest:test_record.c:record: a forged record at the expected counter leaves state alone` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `ctest:test_record.c:datagrams: duplicates dropped; a forgery at the next seq is harmless` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:c/test/csdke2e:TestTamper/dg-inject/*` (red: tamper mutation `dg-tag-skip` (8a73e34))
  - `go:c/test/csdke2e:TestTamper/dg-flip-all/*` (red: tamper mutation `dg-tag-skip` (8a73e34))
- **Residue:** The audit named four ports; the claim 'one implementation' (one-implementation) is what makes the C tests cover them all.
- **Made in:** `README.md`, `SECURITY.md`, `docs/protocol-v2.md`

### `no-unencrypted-mode`

There is no unencrypted mode: Connect and Register run the protocol v2 handshake, and every stream record and datagram is sealed by the C core.

- **Attack:** A configuration, fallback or bug sends application data in the clear.
- **Defence:** The only session constructor runs the handshake (section 4, 11.4).
- **Check:**
  - `go:.:TestV2NoPlaintextIdentityRouteOrNameOnTheWire` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
- **Residue:** The test shows no application payload appears in the clear in one Go-to-Go session; it cannot show that no code path offers an unencrypted mode. The Swift PigeonConn pipe is out of scope (pigeonconn-no-application-data).
- **Made in:** `README.md`, `CLAUDE.md`

### `relay-tls-verified-by-default`

Every SDK verifies the relay's certificate chain and host by default, before the greeting (which carries the bearer token) is sent.

- **Attack:** A network attacker presents a self-signed or wrong-host certificate for the relay to steal the bearer token or terminate the connection (audit H2).
- **Defence:** Default TLS config verifies the chain and host; a client that cannot verify sends no greeting (section 4.1).
- **Check:**
  - `go:.:TestGoDefaultTLSRefusesUntrustedRelay` (red: commit 407de6d)
  - `go:.:TestGoDefaultTLSRefusesUntrustedRelayWebTransport` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:.:TestGoRefusesWrongHost` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:.:TestGoTrustsGivenCA` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:pairing:TestPairingDefaultTLSRefusesUntrustedRelay` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:c/test/csdke2e:TestCVerifyRefusesUntrustedRelay` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:c/test/csdke2e:TestCVerifyRefusesWrongHost` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:c/test/csdke2e:TestCVerifyRefusesWrongHostName` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `swift:RelayE2ETests.testDefaultTLSRefusesUntrustedRelay` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `kotlin:RelayTLSVerificationTest.defaultTLSRefusesAnUntrustedRelay` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
- **Residue:** TypeScript has no default-TLS test (a browser verifies by itself; the node transport used in tests is plain TCP). The platform trust stores (Security framework, Android CA store) are exercised only by the device oracle, which is not in the gate. The live-relay check (TestCVerifyLiveRelay) runs after each deploy.
- **Made in:** `README.md`, `CLAUDE.md`, `SECURITY.md`, `CLAUDE.md`

### `e2e-independent-of-relay-tls`

The end-to-end guarantees do not depend on TLS to the relay (relay TLS protects the bearer token and relay authentication).

- **Attack:** An attacker defeats or strips TLS to the relay.
- **Defence:** The handshake and records authenticate and encrypt end to end; the symbolic attacker controls the whole network.
- **Check:**
  - `proverif:session:L1a` (red: ProVerif mutant M1)
  - `proverif:session:L2` (red: ProVerif mutant M2)
- **Residue:** The models give the attacker the whole network, so they do not model TLS at all; they show the guarantees hold without it. Relay admission and the bearer token do depend on TLS.
- **Made in:** `docs/protocol-v2.md`

### `relay-validates-source-with-retry`

Both relay listeners validate a source address with a QUIC Retry before doing any handshake work for it.

- **Attack:** A spoofed-source flood or an amplification attack.
- **Defence:** Retry on the first Initial from an unvalidated source (🎯T97.7).
- **Check:**
  - `go:.:TestListenersValidateSourceAddresses` (red: commit 726eb01)
- **Residue:** Nothing beyond the limits stated in the claim.
- **Made in:** `docs/protocol-v2.md`

### `no-hardcoded-insecure-skip-verify`

No SDK opts out of relay certificate verification on its own: opting out is explicit and for development only, and the tests trust the relay's certificate rather than opting out.

- **Attack:** A build or library that disables certificate verification (InsecureSkipVerify) in shipped code.
- **Defence:** Verification is the default; the opt-out is a named argument in each SDK.
- **Check:**
  - `go:pairing:TestPairingGoNoHardcodedInsecureSkipVerify` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:pairing:TestPairingArgsTLSThreadedToRegister` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:pairing:TestPairingInitiateArgsTLSThreadedToConnect` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
- **Residue:** The test scans the Go sources only. Swift, Kotlin, C and TypeScript sources are not scanned for an unconditional opt-out.
- **Made in:** `README.md`

### `lan-upgrade-keeps-session`

Neither side loses the session to the other side's part in a LAN upgrade, however slow the LAN path is.

- **Attack:** An attacker on the LAN delays the backend's confirmation past the moment the backend leaves the relay, so the client, still on the relay, reads the end of its carrier as the loss of the session.
- **Defence:** The backend is on the LAN connection before the client is told so, and keeps its relay carrier until the client has left the relay or 10 s have passed (🎯T97.18).
- **Check:**
  - `tlc:LANPath:NoSelfInflictedLoss` (red: TLC mutant of LANPath violating NoSelfInflictedLoss)
  - `go:.:TestLANConfirmsOnlyAfterTheHandOff` (red: commit 4697726)
  - `go:c/test/csdke2e:TestTamperSlowLANPathKeepsTheSession` (red: commit 4697726)
- **Residue:** A LAN path that dies between the backend's move and the client's loses the session: there is no fall-back to the relay. A close record sent on the relay's primary stream more than 50 ms after the receiver moved is read as loss, not as a clean close. Only the Go SDK is the backend of an upgrade; the C client keeps its relay connection until it closes, which the backend's 10 s bound ends.
- **Made in:** `README.md`

### `constant-time-comparisons`

The C sources contain no variable-time comparison of secret data.

- **Attack:** A timing attack on a tag, key or MAC comparison.
- **Defence:** scripts/check-secrets.py fails on a variable-time comparison.
- **Check:**
  - `script:scripts/check-secrets.py:c-security:^check-secrets: \d+ key-holding structs wiped, no variable-time comparison` (red: commit 7e3ed56)
- **Residue:** A source scan of the C sources; the vendored libsodium and OpenSSL are not scanned; compiler-introduced variable time is not detected.
- **Made in:** `SECURITY.md`

### `pigeonconn-no-application-data` (NO CHECK)

The deprecated, unencrypted Swift PigeonConn relay pipe (backend side only: register and listen) carries no application data.

- **Attack:** An application that uses the unencrypted pipe for data.
- **Defence:** It is deprecated and documented as carrying none; it cannot produce a message 1.
- **Check:** none. Only a documentation lint (TestENT008PigeonConnExplicitlyDeprecated) touches it; nothing tests that no application data flows through the pipe.
- **Residue:** Out of scope in SECURITY.md.
- **Made in:** `SECURITY.md`

## Attacker: relay

The relay itself, or an attacker who controls it: it sees every connection and byte, and can drop, delay, reorder, replay, inject and truncate.

### `e2e-confidentiality`

The relay carries only ciphertext: it never sees application traffic and has no access to session keys.

- **Attack:** A relay (or anyone on the path) records or reads the bytes it bridges, hoping to read application data or learn the session keys.
- **Defence:** Every record is sealed by the C core under keys from a Noise_IKpsk2 handshake the relay is not a party to (sections 6, 11 and 12).
- **Check:**
  - `proverif:session:L1a` (red: ProVerif mutant M1)
  - `proverif:session:L1b` (red: ProVerif mutant M1)
  - `proverif:session:L1c` (red: ProVerif mutant M1)
  - `proverif:records:RL4` (red: ProVerif mutant M17)
  - `go:.:TestV2NoPlaintextIdentityRouteOrNameOnTheWire` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
- **Residue:** Symbolic proof under perfect cryptography; the record models start from master keys the session models show secret, and the composition is argued, not checked. The Go test taps a Go-to-Go session only. Metadata is not covered (relay-sees-metadata).
- **Made in:** `README.md`, `README.md`, `CLAUDE.md`, `SECURITY.md`

### `handshake-noise-ikpsk2`

Pairing and every reconnect run one handshake, Noise_IKpsk2_25519_ChaChaPoly_SHA256, with the psk from the token (pairing) or the stored pairing secret (reconnect).

- **Attack:** A relay or network attacker who could make a handshake weaker than the one specified, or make two implementations disagree on it.
- **Defence:** The handshake exists once, in the C core, and matches published Noise test vectors; a wrong psk fails message 2.
- **Check:**
  - `ctest:test_noise.c:published vectors (cacophony + flynn/noise)` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `ctest:test_noise.c:live handshake with random keys` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `ctest:test_noise.c:wrong psk fails message 2` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `web:vectors.test.ts:vector 1 (cacophony) replays byte for byte` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
- **Residue:** Known-answer and negative tests of the Noise layer; the claim that the whole pairing and session flow uses it rests on the other claims' checks. Revision 34 of the Noise specification is not independently re-derived.
- **Made in:** `README.md`, `CLAUDE.md`

### `fresh-ephemerals-in-session-keys`

Every session's keys mix fresh ephemerals from both sides, so two sessions from one pairing record have unrelated keys.

- **Attack:** A relay replays or splices recorded handshakes, hoping a new session reuses an old session's keys.
- **Defence:** Message 1 carries the initiator's fresh ephemeral and message 2 the responder's; ee and se enter the key schedule (section 6).
- **Check:**
  - `proverif:session:L5a` (red: ProVerif mutant M5)
  - `proverif:session:L5b` (red: ProVerif mutant M5)
  - `go:.:TestV2TwoSessionsFromOneRecordHaveDistinctKeys` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `ctest:test_pigeon.c:session handshake: two sessions from one record have distinct keys` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
- **Residue:** A symbolic model and two tests; no statistical test of the random source.
- **Made in:** `README.md`, `docs/protocol-v2.md`

### `handshake-keys-secret`

The session master keys and the pairing secret are secret against an attacker that controls the relay and the network.

- **Attack:** A Dolev-Yao attacker on the relay and the wire tries to learn a master key or the pairing secret.
- **Defence:** Noise_IKpsk2 mixes DH results from both parties' static and ephemeral keys and the psk into every key.
- **Check:**
  - `proverif:session:L1a` (red: ProVerif mutant M1)
  - `proverif:session:L1b` (red: ProVerif mutant M1)
  - `proverif:session:L1c` (red: ProVerif mutant M1)
  - `proverif:pairing:L1p` (red: ProVerif mutant M1)
  - `proverif:pairing:L1q` (red: ProVerif mutant M1)
  - `proverif:pairing:L1r` (red: ProVerif mutant M1)
- **Residue:** Perfect cryptography; honest runs only (compromise is in forward-secrecy and no-kci); composition of the models with each other is argued, not checked.
- **Made in:** `SECURITY.md`, `CLAUDE.md`

### `replay-never-accepted`

A recorded handshake or session, replayed to the backend, is never accepted: the responder accepts each session or pairing from a distinct run of the initiator and delivers nothing before the initiator's confirm record verifies.

- **Attack:** A relay records a client's whole session and plays it back to the backend (audit H1).
- **Defence:** A replayed message 1 meets a fresh responder ephemeral and carries a stale admission challenge; the responder delivers nothing until the initiator's confirm record verifies (section 7).
- **Check:**
  - `proverif:session:L2` (red: ProVerif mutant M2)
  - `proverif:pairing:L2p` (red: ProVerif mutant M2)
  - `go:.:TestV2ReplayedSessionNeverAccepted` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `ctest:test_pigeon.c:session handshake: replayed message 1 + confirm are refused` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `ctest:test_record.c:session: responder needs a verified confirm record (17 bytes)` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:.:TestDatagramBeforeConfirmIsNotDelivered` (red: commit 5291d55)
  - `go:c/test/csdke2e:TestTamperReplaySession/*` (red: tamper mutation `confirm-unchecked` (8a73e34))
  - `journey:^PASS relay-position replay refused at admission` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
- **Residue:** The Go test and the journey replay a Go client's session; TestTamperReplaySession covers Go and C. Swift, Kotlin and TypeScript responders are never replayed against (they are clients; only Go and C backends exist).
- **Made in:** `README.md`, `SECURITY.md`, `docs/protocol-v2.md`

### `route-secret`

The route a client asks for travels inside the encrypted payload of handshake message 1, so the relay cannot read which service a client asked for.

- **Attack:** A relay reads the route of a connect to learn which service a client wants (audit M5).
- **Defence:** The route is in message 1's encrypted payload (section 6.7), keyed from es and ss, and the payload enters the handshake hash.
- **Check:**
  - `proverif:session:L4` (red: ProVerif mutant M4)
  - `go:.:TestV2NoPlaintextIdentityRouteOrNameOnTheWire` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `ctest:test_pigeon.c:session handshake: message 1 has no plaintext route or ID` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
- **Residue:** Not secret after a later leak of the responder's static key (route-exposed-by-responder-key); traffic metadata may hint at it; route metadata is opaque application bytes.
- **Made in:** `README.md`, `SECURITY.md`, `docs/protocol-v2.md`

### `pairing-verdicts-authentic`

Pairing verdicts cannot be forged, moved or flipped: each side stores a pairing only if its own verdict and the peer's, read and verified, are both accept.

- **Attack:** A relay flips, forges or replays a verdict record to make one side store a pairing the other rejected.
- **Defence:** Verdicts are sealed records under the handshake's keys, bound to this ceremony (section 8.6).
- **Check:**
  - `proverif:confirm:PV1` (red: ProVerif mutant M19)
  - `proverif:confirm:PV2` (red: ProVerif mutant M19)
  - `go:c/test/csdke2e:TestTamperPairing/pair-responder-verdict-flip/*` (red: tamper mutation `pairing-verdict-unchecked` (8a73e34))
- **Residue:** The harness covers the Go and C peers; the Swift, Kotlin and TypeScript pairing code is not run against a flipped verdict.
- **Made in:** `SECURITY.md`, `CLAUDE.md`

### `pairing-stores-only-if-both-accept`

Only if both users accept does each side store a pairing record; a reject on either side means neither stores anything.

- **Attack:** A relay or a rejecting user's peer ends up with a stored pairing record after a rejected ceremony.
- **Defence:** Each side stores only after its own verdict and the peer's verified verdict are both accept (section 8.1 step 8, 8.6).
- **Check:**
  - `go:pairing:TestRejectVerdictStoresNothing` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:cwire:TestPairingRejectStoresNothing` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `swift:PairingTests.testRejectStoresNothing` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `proverif:confirm:PV1` (red: ProVerif mutant M19)
  - `proverif:confirm:PV2` (red: ProVerif mutant M19)
- **Residue:** Kotlin and TypeScript have no reject test in the gate.
- **Made in:** `README.md`

### `record-only-as-sealed`

A stream record, close record or datagram is accepted only as the peer sealed it, for that stream, direction, datagram channel and record type.

- **Attack:** A relay forges, flips, truncates, re-targets or injects records.
- **Defence:** AEAD with the stream, direction and type bound into the key or the AAD (sections 11 and 12).
- **Check:**
  - `proverif:records:RL1` (red: ProVerif mutant M11; ProVerif mutant M12; ProVerif mutant M13; ProVerif mutant M14; ProVerif mutant M15; ProVerif mutant M17)
  - `proverif:records:RL2` (red: ProVerif mutant M11; ProVerif mutant M12; ProVerif mutant M14; ProVerif mutant M15)
  - `proverif:records:RL3` (red: ProVerif mutant M14; ProVerif mutant M16)
  - `ctest:test_record.c:streams: a record whose tag fails aborts the whole session` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:c/test/csdke2e:TestTamper/flip-data/*` (red: tamper mutation `record-tag-skip` (8a73e34))
  - `go:c/test/csdke2e:TestTamper/flip-tag/*` (red: tamper mutation `record-tag-skip` (8a73e34))
  - `go:c/test/csdke2e:TestTamper/truncate-data/*` (red: tamper mutation `record-tag-skip` (8a73e34))
  - `go:c/test/csdke2e:TestTamper/inject-data/*` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
- **Residue:** Go and C peers run every tamper class against each other. The Swift, Kotlin and TypeScript clients run the session classes (TestTamperProcessClients: 50 scenario classes in make bullseye's tamper-clients step) but not the pairing ceremony, the replayed session or the lossy LAN path, and the planted defects of make tamper-mutations were applied to the Go and C peers only.
- **Made in:** `SECURITY.md`, `CLAUDE.md`

### `record-clean-close`

A stream ends cleanly only after the sender's authenticated close record: a FIN without a close record is a truncation error, and a reset is a reset.

- **Attack:** A relay cuts a stream short with a FIN, a reset or a dropped close record so that the receiver sees a complete stream.
- **Defence:** The close record's type is in the AAD; the receiver reports EOF only after verifying it (section 11.7).
- **Check:**
  - `tlc:RecordLayer:CleanCloseOnlyAfterClose` (red: TLC mutant of RecordLayer violating CleanCloseOnlyAfterClose)
  - `ctest:test_record.c:streams: close record = EOF; bare FIN = truncation; RESET = reset` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:.:TestStreamCloseIsEOFAndTruncationIsDistinct` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:cwire:TestStreamCloseIsEOFResetIsNot` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:c/test/csdke2e:TestTamper/drop-close/*` (red: tamper mutation `fin-as-clean-close` (8a73e34))
  - `go:c/test/csdke2e:TestTamper/drop-tail/*` (red: tamper mutation `fin-as-clean-close` (8a73e34))
  - `go:c/test/csdke2e:TestTamper/fin-early/*` (red: tamper mutation `fin-as-clean-close` (8a73e34))
  - `go:c/test/csdke2e:TestTamper/reset-stream/*` (red: tamper mutation `reset-as-clean-close` (8a73e34))
- **Residue:** Go and C peers run every tamper class against each other. The Swift, Kotlin and TypeScript clients run the session classes (TestTamperProcessClients: 50 scenario classes in make bullseye's tamper-clients step) but not the pairing ceremony, the replayed session or the lossy LAN path, and the planted defects of make tamper-mutations were applied to the Go and C peers only.
- **Made in:** `README.md`, `SECURITY.md`, `docs/protocol-v2.md`

### `record-no-cross-stream`

No record surfaces on another stream: a record spliced from one stream into another is rejected.

- **Attack:** A relay copies or moves a frame from one stream to another.
- **Defence:** The stream number is in every stream key (section 11.1).
- **Check:**
  - `tlc:RecordLayer:NoCrossStream` (red: TLC mutant of RecordLayer violating NoCrossStream)
  - `proverif:records:RL1` (red: ProVerif mutant M11; ProVerif mutant M12; ProVerif mutant M13; ProVerif mutant M14; ProVerif mutant M15; ProVerif mutant M17)
  - `ctest:test_record.c:streams: two streams with one name have unrelated keystreams` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:c/test/csdke2e:TestTamper/splice-copy/*` (red: tamper mutation `stream-binding-dropped` (8a73e34))
  - `go:c/test/csdke2e:TestTamper/splice-streams/*` (red: tamper mutation `stream-binding-dropped` (8a73e34))
- **Residue:** Nothing beyond the limits stated in the claim.
- **Made in:** `README.md`, `SECURITY.md`

### `record-no-cross-channel`

No datagram surfaces on another channel, and a datagram is not delivered as another direction's.

- **Attack:** A relay moves a datagram between channels or reflects a peer's datagram back.
- **Defence:** The channel ID is inside the sealed plaintext and the datagram key is directional (section 12).
- **Check:**
  - `tlc:RecordLayer:NoCrossChannel` (red: TLC mutant of RecordLayer violating NoCrossChannel)
  - `proverif:records:RL3` (red: ProVerif mutant M14; ProVerif mutant M16)
  - `ctest:test_record.c:datagrams: invalid header or undeclared channel dropped after tag` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:c/test/csdke2e:TestTamper/baseline/*` (red: tamper mutation `dg-channel-ignored` (8a73e34))
- **Residue:** The harness has no scenario that moves a datagram between channels; the mutation shows the clean baseline workload notices a wrong channel.
- **Made in:** `README.md`, `SECURITY.md`

### `record-stream-opened-once`

Each stream is opened once: a replayed first frame (a seen stream number) aborts the session.

- **Attack:** A relay replays or clones a stream's open frame to make the receiver open a second stream with old keys (audit H3).
- **Defence:** The receiver refuses a stream number it has seen (section 11.6).
- **Check:**
  - `tlc:RecordLayer:StreamOpenedOnce` (red: TLC mutant of RecordLayer violating StreamOpenedOnce)
  - `ctest:test_record.c:streams: a replayed first frame (seen number) aborts the session` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:c/test/csdke2e:TestTamper/clone-open/*` (red: tamper mutation `stale-stream-number` (8a73e34))
- **Residue:** Nothing beyond the limits stated in the claim.
- **Made in:** `README.md`, `SECURITY.md`

### `datagram-header-sealed`

The datagram channel ID and fragment header are inside the sealed plaintext; the only cleartext is the sequence number.

- **Attack:** A relay rewrites a datagram's channel or fragment header (audit M4).
- **Defence:** Section 12.3: the header is part of the AEAD plaintext.
- **Check:**
  - `proverif:records:RL3` (red: ProVerif mutant M14; ProVerif mutant M16)
  - `ctest:test_record.c:datagrams: whole and split messages; header inside the plaintext` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
- **Residue:** Nothing beyond the limits stated in the claim.
- **Made in:** `README.md`, `docs/protocol-v2.md`

### `stream-name-sealed`

A stream's name travels only inside its first sealed record.

- **Attack:** A relay reads or alters a stream's name on the wire.
- **Defence:** The open record seals the name; the open frame carries only a stream number (section 11.5).
- **Check:**
  - `go:.:TestV2NoPlaintextIdentityRouteOrNameOnTheWire` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `ctest:test_record.c:streams: first frame is LE64(N)||0x01||ct||tag; no name on the wire` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
- **Residue:** The stream number, record types and sizes stay visible (relay-sees-metadata).
- **Made in:** `README.md`

### `stream-keys-distinct`

Stream keys derive from the opener role and a stream number the opener never reuses; the name is not a key input, so two streams with one name have unrelated keys.

- **Attack:** A relay (or a buggy sender) causes a key and nonce to be reused across streams (audit H3).
- **Defence:** Section 11.1: KDF over role and number; the receiver refuses a number it has seen.
- **Check:**
  - `proverif:records:RL1` (red: ProVerif mutant M11; ProVerif mutant M12; ProVerif mutant M13; ProVerif mutant M14; ProVerif mutant M15; ProVerif mutant M17)
  - `proverif:records:RL2` (red: ProVerif mutant M11; ProVerif mutant M12; ProVerif mutant M14; ProVerif mutant M15)
  - `ctest:test_record.c:streams: two streams with one name have unrelated keystreams` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:c/test/csdke2e:TestInteropSameNameStreams` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
- **Residue:** Nothing beyond the limits stated in the claim.
- **Made in:** `docs/protocol-v2.md`

### `reserved-names-sealed`

Reserved names, go-away included, travel only inside the sealed open record, so a plaintext header cannot trigger them.

- **Attack:** A relay injects a go-away or other reserved control by forging a plaintext header (audit M6).
- **Defence:** Section 11.5: reserved names are accepted only from a verified open record.
- **Check:**
  - `ctest:test_record.c:streams: a reserved name with no handler is reset, not delivered` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `ctest:test_record.c:names: 1..64 bytes of UTF-8; reserved names need the 0x00 prefix` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
- **Residue:** Nothing beyond the limits stated in the claim.
- **Made in:** `docs/protocol-v2.md`

### `data-after-close-aborts`

Bytes after a stream's close record abort the session.

- **Attack:** A relay replays data after a close record.
- **Defence:** The receiver reads on to the FIN after the close record and aborts if anything follows (section 11.7).
- **Check:**
  - `go:cwire:TestBytesAfterCloseRecordAbortTheSession` (red: commit b8ddf6d)
  - `ctest:test_record.c:streams: data after close, non-empty close, unknown type all abort` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:c/test/csdke2e:TestTamper/data-after-close/*` (red: tamper mutation `data-after-close-ignored` (8a73e34))
- **Residue:** Nothing beyond the limits stated in the claim.
- **Made in:** `README.md`

### `session-close-authenticated`

A session closes with a sealed record on the primary stream; a forged close record or a missing one is not mistaken for a clean end.

- **Attack:** A relay forges a close record, or drops it so the session looks cleanly ended.
- **Defence:** Section 13: the close record is sealed and authenticated; a lost one is an error.
- **Check:**
  - `go:.:TestSessionCloseIsCleanThroughTheRelay` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:c/test/csdke2e:TestTamper/close-flip/*` (red: tamper mutation `close-unchecked` (8a73e34))
  - `go:c/test/csdke2e:TestTamper/close-drop/*` (red: tamper mutation `lost-as-clean-close` (8a73e34))
- **Residue:** Nothing beyond the limits stated in the claim.
- **Made in:** `docs/protocol-v2.md`

### `peer-id-from-authenticated-key`

Each side computes the peer's instance ID from the authenticated static key, and the relay instance ID is bound into the handshake prologue.

- **Attack:** A relay rewrites the instance ID on the wire to make a peer believe it talks to someone else (audit M3).
- **Defence:** The static key is the identity; the prologue includes the relay instance ID (sections 3 and 6.3).
- **Check:**
  - `ctest:test_pigeon.c:session handshake: route, peer IDs and a stream (v2)` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `ctest:test_noise.c:wrong prologue fails message 1` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:cwire:TestAcceptRefusesMismatchedRecord` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `web:wasm.test.ts:derives the instance ID from the public key (protocol-v2 section 3)` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
- **Residue:** Nothing beyond the limits stated in the claim.
- **Made in:** `docs/protocol-v2.md`

### `availability-errors-not-silence`

A relay or network that drops, delays, resets or truncates traffic turns that into errors (truncation, reset, timeout, session lost), never into data the application mistakes for complete.

- **Attack:** A relay drops, truncates, resets or delays frames.
- **Defence:** Authenticated close records, counters and deadlines (sections 11.7, 13, 14).
- **Check:**
  - `go:c/test/csdke2e:TestTamper/drop-tail/*` (red: tamper mutation `fin-as-clean-close` (8a73e34))
  - `go:c/test/csdke2e:TestTamper/drop-close/*` (red: tamper mutation `fin-as-clean-close` (8a73e34))
  - `go:c/test/csdke2e:TestTamper/reset-stream/*` (red: tamper mutation `reset-as-clean-close` (8a73e34))
  - `go:c/test/csdke2e:TestTamper/delay-long/*` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:c/test/csdke2e:TestTamper/close-drop/*` (red: tamper mutation `lost-as-clean-close` (8a73e34))
  - `go:c/test/csdke2e:TestCTransportIdleTimeoutDropsSilentPeer` (red: commit bd8540c)
- **Residue:** Nothing beyond the limits stated in the claim.
- **Made in:** `docs/protocol-v2.md`

### `availability-not-protected` (accepted concession, NO CHECK)

Concession: the relay or the network can drop, delay, reset or truncate anything; v2 cannot prevent it.

- **Attack:** Any relay or network denial of service.
- **Defence:** None.
- **Check:** none. An absence of protection: there is nothing to check.
- **Residue:** See availability-errors-not-silence for what v2 does promise.
- **Made in:** `docs/protocol-v2.md`

### `relay-can-deny-service` (accepted concession, NO CHECK)

Concession: a relay the backend is registered with can still deny service.

- **Attack:** The relay refuses or stalls connects.
- **Defence:** None.
- **Check:** none. An absence of protection: there is nothing to check.
- **Residue:** Nothing beyond the limits stated in the claim.
- **Made in:** `docs/protocol-v2.md`

### `relay-sees-metadata` (accepted concession, NO CHECK)

Concession: the relay sees instance IDs, addresses and their changes, connection times, the size, timing and direction of every frame and datagram, stream numbers, record types, datagram sequence numbers and which connections are pairing ceremonies.

- **Attack:** The relay observes and records traffic metadata.
- **Defence:** None; the initiator's static key is encrypted, so the relay does not learn which paired client connects except through network metadata.
- **Check:** none. An absence of protection: there is nothing to check. TestV2NoPlaintextIdentityRouteOrNameOnTheWire shows the route, names, IDs and payloads are not visible, which is the complement.
- **Residue:** Nothing beyond the limits stated in the claim.
- **Made in:** `docs/protocol-v2.md`, `README.md`

### `lan-no-attacker-path`

A session never moves to a LAN path the attacker terminates.

- **Attack:** An attacker on the relay or the LAN answers for the offered address, or dials the backend's LAN listener, to become the session's path.
- **Defence:** The backend accepts a LAN connection only after the offered challenge, sealed on the session, is proven (🎯T48, 🎯T97.2).
- **Check:**
  - `tlc:LANPath:NoAttackerPath` (red: TLC mutant of LANPath violating NoAttackerPath)
  - `go:.:TestLANWrongChallengeKeepsPendingEntry` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
- **Residue:** The model is small (2 attacker dials); the Go and C code are not model-checked.
- **Made in:** `README.md`

### `lan-challenge-secret`

The backend's LAN challenge never reaches the attacker: the client pins the LAN server's certificate to the hash in the sealed offer and sends the challenge only to it.

- **Attack:** An attacker stands up its own LAN server at the offered address.
- **Defence:** Certificate pinning to the offer's hash (README LAN Upgrade).
- **Check:**
  - `tlc:LANPath:ChallengeSecret` (red: TLC mutant of LANPath violating ChallengeSecret)
  - `go:.:TestLANDialChecksOfferedCertHash` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:c/test/csdke2e:TestCClientLANRefusesUnpinnedServer` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
- **Residue:** Nothing beyond the limits stated in the claim.
- **Made in:** `README.md`, `README.md`

### `lan-no-silent-path`

A client is never left on a direct connection nobody serves.

- **Attack:** A verified LAN connection the session does not take is confirmed to the client and left open with no owner.
- **Defence:** The session takes the connection before the client is told "ok"; a refused connection is closed and never confirmed (found by TLC, fixed 2026-12).
- **Check:**
  - `tlc:LANPath:NoSilentPath` (red: TLC mutant of LANPath violating NoSilentPath)
  - `go:.:TestLANRefusedHandOffIsNotConfirmed` (red: commit 4697726)
- **Residue:** Nothing beyond the limits stated in the claim.
- **Made in:** `README.md`

### `journey-every-sdk`

Every SDK runs the full journey against a Go backend through the relay binary, and a replayed session and a one-byte handshake tamper at the relay position are rejected; every client verifies the relay's certificate and host.

- **Attack:** A relay position that replays a session or flips one byte of a handshake message.
- **Defence:** Admission and the handshake's authentication (see replay-never-accepted).
- **Check:**
  - `journey:^PASS sdk=go ` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `journey:^PASS sdk=c ` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `journey:^PASS sdk=swift ` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `journey:^PASS sdk=kotlin ` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `journey:^PASS sdk=typescript ` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `journey:^PASS relay-position replay refused at admission` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `journey:^PASS relay-position tamper message 1 ` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `journey:^PASS relay-position tamper message 2 ` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:cmd/pigeon-journey:TestSkipIsAFailure` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
- **Residue:** A byte flip is tried at one position per message; the tamper harness (misbehaving-relay-handled) covers more.
- **Made in:** `SECURITY.md`

### `misbehaving-relay-handled`

Against a relay that drops, duplicates, reorders, delays, truncates, flips, injects, splices, replays, ends and resets frames, every SDK delivers what was sent or ends as section 14 says.

- **Attack:** A relay (the tag-gated tamper relay stands for it) misbehaves in every way the harness knows.
- **Defence:** The record layer, the handshake and the lifecycle rules (sections 11-14).
- **Check:**
  - `go:c/test/csdke2e:TestTamper/*` (red: tamper mutation `dg-window-skip` (8a73e34); tamper mutation `record-tag-skip` (8a73e34); tamper mutation `nonce-fixed` (8a73e34); tamper mutation `fin-as-clean-close` (8a73e34))
  - `go:c/test/csdke2e:TestTamperPairing/*` (red: tamper mutation `pairing-verdict-unchecked` (8a73e34); tamper mutation `noise-tag-skip` (8a73e34))
  - `go:c/test/csdke2e:TestTamperReplaySession/*` (red: tamper mutation `confirm-unchecked` (8a73e34))
  - `go:c/test/csdke2e:TestTamperLANDatagrams/*` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:c/test/csdke2e:TestTamperProcessClients/*` (red: commit a0846b5)
- **Residue:** The Go and C peers get every class; the TypeScript, Swift and Kotlin clients get the m2-dup session classes. The harness's oracle is the harness author's reading of section 14.
- **Made in:** `CLAUDE.md`

### `fuzz-stateful-real-cipher`

c/fuzz/fuzz_stateful.c builds two sessions with the real handshake and ciphers, puts the fuzzer between them (drop, duplicate, reorder, truncate, flip, splice) and asserts what each side delivers against sections 11 and 12.

- **Attack:** A fuzzer-driven relay between two real sessions.
- **Defence:** The harness's oracle checks delivery against the record-layer rules.
- **Check:**
  - `fuzz:stateful` (red: commit c7c3c15)
- **Residue:** Nothing beyond the limits stated in the claim.
- **Made in:** `SECURITY.md`

## Attacker: stranger

A stranger who knows an instance ID but holds no pairing record and no token.

### `pairing-needs-token-psk`

Nobody can pair with the responder without the token's psk, even when the responder's static key is public.

- **Attack:** A stranger who knows the responder's static public key and instance ID dials the responder and tries to complete a pairing.
- **Defence:** Message 1 is keyed with the token's one-time psk; without it the attacker cannot read message 2 or send a valid confirm record.
- **Check:**
  - `proverif:pairing:L6` (red: ProVerif mutant M6)
  - `go:cwire:TestPairingAttackerWithoutTokenCannotCompleteResponder` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `ctest:test_noise.c:wrong psk fails message 2` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
- **Residue:** Expiry is not modelled symbolically; single use is over-approximated (see token-single-use).
- **Made in:** `SECURITY.md`, `docs/protocol-v2.md`

### `relay-auth-key-holder`

Each register or listen the relay accepts for a key-derived instance ID matches a distinct proof by the key's holder for that challenge and role: a stranger cannot register or listen as someone else's instance.

- **Attack:** A stranger who knows a victim's instance ID registers or parks a listen to squat or hijack it.
- **Defence:** A relay-auth proof (an HMAC tag keyed from the endpoint's private key over the challenge and role) is required (section 5).
- **Check:**
  - `proverif:relayauth:RA1` (red: ProVerif mutant M7; ProVerif mutant M8; ProVerif mutant M9; ProVerif mutant M10)
  - `go:.:TestRelayAuthRegisterWithoutKeyRefused` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:.:TestRelayAuthListenWithoutKeyRefused` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:.:TestRelayAuthProofBinding` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:.:TestRelayAuthVector` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:c/test/csdke2e:TestCSDKRegisterRefusesWrongKey` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:.:TestHubRegisterRejectsLiveIDHijack` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
- **Residue:** Bearer tokens, deadlines and the relay-assigned listen capability are absent from the model.
- **Made in:** `SECURITY.md`, `CLAUDE.md`

### `connect-admission-binds-challenge`

The backend admits a session message 1 only if a holder of a key it is paired with made it, for that very relay challenge; a captured message 1 is never admitted under another challenge.

- **Attack:** A stranger, or a relay replaying a captured message 1, tries to be admitted.
- **Defence:** Message 1's payload starts with the relay's fresh challenge R; the backend decrypts it, checks R and looks up a pairing record before the relay matches a listen (section 5.5).
- **Check:**
  - `proverif:admission:AD1` (red: ProVerif mutant M23; ProVerif mutant M24)
  - `proverif:admission:AD2` (red: ProVerif mutant M23)
  - `go:.:TestAdmissionRefusals` (red: commit 666c9e9)
  - `go:.:TestAdmissionBackendVerdicts` (red: commit 666c9e9)
  - `go:.:TestV2UnknownClientRefused` (red: commit 666c9e9)
  - `ctest:test_pigeon.c:admission: session check admits only a paired message 1 under its own R` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
- **Residue:** Only the backend's check is modelled; the relay's own matching is in stranger-holds-no-listen.
- **Made in:** `SECURITY.md`, `CLAUDE.md`

### `stranger-holds-no-listen`

A connect occupies a backend's listen only after the backend has admitted its message 1, so a stranger cannot hold listens by connecting and staying silent or sending garbage.

- **Attack:** A stranger (or 24 of them) connects and stays silent or sends garbage, to exhaust the backend's parked listens.
- **Defence:** The relay matches a listen only after the backend admits message 1 (section 5.5); silent connects time out.
- **Check:**
  - `go:.:TestRelaySilentConnectHoldsNoListen` (red: commit 666c9e9)
  - `go:.:TestAdmissionFlood` (red: commit 666c9e9)
  - `go:.:TestAdmissionFloodRelayBinary` (red: commit b255258)
  - `go:.:TestAdmissionRelayChecksLength` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
- **Residue:** A flood from many validated addresses can still crowd out clients (many-source-flood-crowds-out-clients).
- **Made in:** `docs/protocol-v2.md`

### `relay-greeting-bounded`

A new connection has GreetingTimeout (10 s) to send a greeting of at most MaxGreetingSize (4 KiB), and at most MaxHandshaking connections may be in the greeting or key-proof phase at once.

- **Attack:** A stranger opens connections and stays silent, or sends a huge greeting, to exhaust the relay.
- **Defence:** Relay limits (pigeon.RelayLimits).
- **Check:**
  - `go:.:TestRelayGreetingDeadline` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:.:TestRelayGreetingSizeCap` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:.:TestRelayHandshakingCeiling` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
- **Residue:** Defaults are not tested against the documented numbers (10 s, 4 KiB) except by reading the limits' defaults.
- **Made in:** `docs/protocol-v2.md`

### `relay-ceilings`

Instances, parked listens (per instance and in total), connects waiting for a listen (per instance and in total) and admitted connects each have a ceiling, beyond which requests are refused rather than queued.

- **Attack:** A stranger registers, parks or connects without end.
- **Defence:** Hub and relay ceilings (pigeon.RelayLimits).
- **Check:**
  - `go:.:TestHubInstanceCeiling` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:.:TestHubListenCeilings` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:.:TestHubWaiterCeilings` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:.:TestRelayInstanceCeiling` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:.:TestRelayBridgeCeiling` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
- **Residue:** Nothing beyond the limits stated in the claim.
- **Made in:** `docs/protocol-v2.md`

### `relay-instance-id-validated`

Every role on both transports checks the instance ID (1 to 64 base64url characters).

- **Attack:** A stranger sends an oversized or malformed instance ID.
- **Defence:** The relay refuses an invalid ID in every role.
- **Check:**
  - `go:.:TestValidInstanceID` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:.:TestHubRefusesInvalidInstanceID` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:.:TestRelayRefusesInvalidInstanceID` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
- **Residue:** Nothing beyond the limits stated in the claim.
- **Made in:** `docs/protocol-v2.md`

### `relay-per-source-limit`

Each source (an IPv4 address or an IPv6 /64) may hold at most MaxPerSource connections that have not yet passed their key proof or admission.

- **Attack:** One host opens many unauthenticated connections.
- **Defence:** A per-source limit; for a tunnelled connection the real TCP peer is counted.
- **Check:**
  - `go:.:TestAdmissionPerSourceLimit` (red: commit 666c9e9)
  - `go:.:TestSourceLimitCountsTunnelPeers` (red: commit 825ab02)
- **Residue:** IPv6 /64 grouping and IPv4 are not distinguished by a test of their own.
- **Made in:** `docs/protocol-v2.md`

### `many-source-flood-crowds-out-clients` (accepted concession, NO CHECK)

Concession: a flood from many validated addresses can exceed an instance's pending-admit ceiling and crowd out its clients; each attempt costs the backend one small frame and one or two DH operations.

- **Attack:** A botnet of validated addresses sends admission attempts for a known instance ID.
- **Defence:** Per-source limits bound one address only; only relay-side verification would stop it, and was rejected.
- **Check:** none. An absence of protection. TestAdmissionFlood shows a paired client served under 24 strangers on a loopback host, which says nothing about many addresses.
- **Residue:** Nothing beyond the limits stated in the claim.
- **Made in:** `docs/protocol-v2.md`

### `instance-existence-oracle` (accepted concession, NO CHECK)

Concession: an unknown instance ID is refused at once and a registered one gets a challenge, so a stranger can test whether an instance exists.

- **Attack:** A stranger probes instance IDs.
- **Defence:** None.
- **Check:** none. An absence of protection: there is nothing to check.
- **Residue:** Nothing beyond the limits stated in the claim.
- **Made in:** `docs/protocol-v2.md`

### `bearer-token-gates-registration`

When PIGEON_TOKEN is set, the relay requires the bearer token for backend registration (and is open if unset).

- **Attack:** A stranger registers a backend on a relay that asked for a token.
- **Defence:** The default BearerTokenAuth verifier compares the token; a custom pigeon.Auth can replace it.
- **Check:**
  - `go:.:TestBearerTokenAuthAcceptsMatchingToken` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:.:TestBearerTokenAuthRejectsMismatch` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:.:TestBearerTokenAuthEmptyTokenIsOpen` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
- **Residue:** These test the verifier alone. No test starts the relay binary with PIGEON_TOKEN set and shows a registration refused; the token's confidentiality depends on relay TLS (relay-tls-verified-by-default). The bearer token is not what protects an instance ID: relay-auth-key-holder is.
- **Made in:** `README.md`

## Attacker: token-holder

A holder of a copied pairing token (a QR code seen or copied before it is used or expires).

### `responder-impersonation-needs-static-key`

Impersonating the responder needs its static private key: a holder of the token alone cannot make an initiator complete a pairing.

- **Attack:** An attacker with a copy of the token (so the psk) sits where the responder should be and forges message 2 (audit M2).
- **Defence:** Message 2 depends on es, ss and se, which need the responder's static private key (sections 6 and 8).
- **Check:**
  - `go:cwire:TestPairingAttackerWithTokenCannotImpersonateResponder` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `proverif:kci-a:KA1` (red: ProVerif mutant M20)
- **Residue:** For the pairing handshake the evidence is one Go test; ProVerif's KA1 is the reconnect handshake with the initiator compromised. No lemma states initiator-side agreement for a pairing.
- **Made in:** `docs/protocol-v2.md`

### `token-copy-keeps-pairing-secret`

A token copied in transit does not reveal the pairing secret of the real pairing.

- **Attack:** An attacker copies the QR token before the initiator uses it, then watches or interferes with the ceremony.
- **Defence:** The pairing secret is chosen by the responder and sent in message 2, sealed under keys that include the initiator's static and ephemeral keys, which the copier lacks.
- **Check:**
  - `proverif:pairing:L1q` (red: ProVerif mutant M1)
  - `proverif:pairing:L1r` (red: ProVerif mutant M1)
- **Residue:** The attacker can still pair as itself if the users do not compare the confirmation code (token-holder-pairs-unless-compared).
- **Made in:** `SECURITY.md`, `CLAUDE.md`

### `token-holder-pairs-unless-compared` (accepted concession)

Concession: whoever holds the QR token before it is used or expires can pair as themselves; a copier gets its key stored by the responder only if the responder's user does not compare the confirmation code.

- **Attack:** An attacker copies the token in transit and completes a pairing with the responder as itself.
- **Defence:** The confirmation code (a 6-digit function of the final handshake hash) lets the users notice, if they compare it.
- **Check:**
  - `proverif:confirm:PV3` (red: ProVerif mutant M18)
  - `proverif:confirm:PC2=false` (red: none: An expected-false lemma: it is the demonstration that the property is absent; no mutant makes it true.)
- **Residue:** If the users do not compare, the attacker's key is stored. The model treats the code as collision-free; the real collision probability is in confirmation-code-collision-bound.
- **Made in:** `docs/protocol-v2.md`, `SECURITY.md`, `README.md`

### `token-single-use`

A pairing token is single use: after the first pairing whose confirm record verifies, the responder aborts every further handshake with the same psk.

- **Attack:** A second party with the token tries to pair after the genuine initiator.
- **Defence:** The responder discards the psk once it is consumed (section 8.4).
- **Check:**
  - `go:pairing:TestCeremonyEndToEnd` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
- **Residue:** TestCeremonyEndToEnd asserts a second initiator fails, among other things; ProVerif over-approximates single use (the responder accepts any number of handshakes per psk). Go responder only.
- **Made in:** `README.md`

### `token-expiry-enforced`

A pairing token carries an expiry that both sides enforce.

- **Attack:** A token is used after its expiry, from a stale QR code or a leaked copy.
- **Defence:** The initiator refuses an expired token before any network I/O and the responder enforces its own expiry whatever the token says (section 8.3).
- **Check:**
  - `go:pairing:TestExpiredTokenFailsOnBothSides` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `swift:PairingTests.testExpiredTokenIsRefusedBeforeAnyIO` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
- **Residue:** Expiry is not modelled symbolically. The C core's expiry timer was fixed in 65acf40 and has its own C test; it is not cited here because the test's name is not in the log.
- **Made in:** `README.md`

### `confirmation-code`

A 6-digit code from the final handshake hash is shown on both devices during pairing, so the user can tell the device in their hand is the one that paired.

- **Attack:** A man in the middle pairs with each side separately and hopes the users do not notice.
- **Defence:** Both sides derive the code from the final handshake hash, which differs between two separate handshakes; the responder's user accepts only if the codes match (section 8.5).
- **Check:**
  - `proverif:confirm:PV3` (red: ProVerif mutant M18)
  - `swift:RelayE2ETests.testCrossLanguageConfirmationCode` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
- **Residue:** The users must compare the codes. A 6-digit code collides by chance (confirmation-code-collision-bound).
- **Made in:** `README.md`, `CLAUDE.md`

### `confirmation-code-collision-bound` (NO CHECK)

A real 6-digit confirmation code matches by chance with probability 10^-6 per ceremony.

- **Attack:** An attacker whose handshake differs from the initiator's hopes its code equals the initiator's.
- **Defence:** The code is a function of the final handshake hash, which the attacker cannot see or retry within a ceremony.
- **Check:** none. Arithmetic plus an assumption: no test measures that the code is uniform over 10^6 values, and ProVerif treats the code as collision-free.
- **Residue:** The probability applies if the code is a uniform function of the hash; neither is tested.
- **Made in:** `SECURITY.md`

## Attacker: device-key

A holder of a stolen device key: an endpoint's static private key, its pairing records, or both.

### `forward-secrecy`

The session master keys and the pairing secret stay secret after every long-term key (and every token psk) leaks.

- **Attack:** An attacker records a session or pairing, then later obtains both static private keys and the token psk.
- **Defence:** ee and se depend on ephemeral keys that are never stored (section 6.8).
- **Check:**
  - `proverif:session:L5a` (red: ProVerif mutant M5)
  - `proverif:session:L5b` (red: ProVerif mutant M5)
  - `proverif:pairing:L5p` (red: ProVerif mutant M5)
  - `proverif:kci-a:KA3c` (red: ProVerif mutant M5)
  - `proverif:kci-a:KA3d` (red: ProVerif mutant M5)
  - `proverif:kci-b:KB3c` (red: ProVerif mutant M1)
  - `proverif:kci-b:KB3d` (red: ProVerif mutant M1)
- **Residue:** The route is not forward-secret (route-exposed-by-responder-key). Compromise of ephemeral keys, a static key leaked with the pairing secrets intact, and both parties at once are not modelled; post-compromise security is not claimed.
- **Made in:** `SECURITY.md`, `CLAUDE.md`

### `route-exposed-by-responder-key` (accepted concession)

Concession: a later leak of the responder's static private key reveals the route of a recorded message 1; nothing else does.

- **Attack:** An attacker records message 1, later learns the responder's static private key, and reads the route.
- **Defence:** None: message 1 is keyed by es and ss only, the known property of the IK pattern. The route stays secret when only the initiator's keys leak.
- **Check:**
  - `proverif:session:C1=false` (red: none: An expected-false lemma: it is the demonstration that the property is absent; no mutant makes it true.)
  - `proverif:kci-a:KA4` (red: ProVerif mutant M20)
- **Residue:** Transport data keeps forward secrecy; only the route does not. Section 18 states it. 'Nothing else' rests on KA4 (the initiator's keys) and C1 (the responder's key, later): with the responder compromised before a run, kci-b.pv has no route query (it explains why), so that case is argued, not checked.
- **Made in:** `SECURITY.md`, `docs/protocol-v2.md`

### `pairing-record-holds-no-private-key`

A stored pairing record holds no private key: it holds the peer's static key and the pairing secret.

- **Attack:** An attacker who copies a pairing record from storage wants the device's static private key.
- **Defence:** The static private key stays in the identity (section 9); the record has no field for it.
- **Check:**
  - `swift:PairingTests.testRecordHoldsNoPrivateKey` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
- **Residue:** Checked in Swift only. The record does hold the pairing secret, which with the peer's key is enough to impersonate this device to that peer only together with the device's static key (endpoint-compromise-impersonation).
- **Made in:** `README.md`

### `no-kci`

No key-compromise impersonation: with one party's static key and all its pairing secrets leaked, the attacker still cannot pose as the other party to it.

- **Attack:** An attacker holds A's static key and pairing secrets and tries to pose as B to A (or B's, to B).
- **Defence:** Message 2 needs B's static private key (se) and message 1 needs A's ephemeral (section 6).
- **Check:**
  - `proverif:kci-a:KA1` (red: ProVerif mutant M20)
  - `proverif:kci-b:KB1` (red: ProVerif mutant M21)
- **Residue:** kci-a leaves out B's sessions with attacker devices (ProVerif does not finish); the KAC1 mirror for B is not in kci-b. Only the scenarios in pigeon-v2.pvl's list are modelled.
- **Made in:** `SECURITY.md`, `CLAUDE.md`

### `kci-session-keys-secret`

With one party compromised before a run, its session keys stay secret, and stay secret when the other party's key leaks later.

- **Attack:** An attacker holds one party's static key and pairing secrets, then the other party's key later.
- **Defence:** ee and se enter every session key (section 6.8).
- **Check:**
  - `proverif:kci-a:KA3a` (red: ProVerif mutant M1)
  - `proverif:kci-a:KA3b` (red: ProVerif mutant M1)
  - `proverif:kci-a:KA3c` (red: ProVerif mutant M5)
  - `proverif:kci-a:KA3d` (red: ProVerif mutant M5)
  - `proverif:kci-b:KB3a` (red: ProVerif mutant M1)
  - `proverif:kci-b:KB3b` (red: ProVerif mutant M1)
  - `proverif:kci-b:KB3c` (red: ProVerif mutant M1)
  - `proverif:kci-b:KB3d` (red: ProVerif mutant M1)
- **Residue:** Same limits as no-kci.
- **Made in:** `SECURITY.md`

### `endpoint-compromise-impersonation` (accepted concession)

Concession: an attacker with a device's static private key and its pairing records can impersonate that device to its peers until they delete the records.

- **Attack:** A stolen device, or a copy of its key store.
- **Defence:** None: deleting the record on the peer is the remedy (section 9).
- **Check:**
  - `proverif:kci-a:KAC1=false` (red: none: An expected-false lemma: it is the demonstration that the property is absent; no mutant makes it true.)
- **Residue:** KAC1 shows impersonation of A to B after A's key and pairing secrets leak; the mirror for B is not modelled.
- **Made in:** `docs/protocol-v2.md`

### `one-of-two-secrets-cannot-handshake`

With only a device's static private key, or only its pairing records, an attacker cannot complete a session handshake.

- **Attack:** A stolen static key without the pairing secrets, or stolen pairing records without the static key.
- **Defence:** A session handshake needs both: the static key for es/ss/se and the pairing secret as the psk.
- **Check:**
  - `ctest:test_noise.c:wrong psk fails message 2` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:cwire:TestWrongPairingSecretFails` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
- **Residue:** Only the half 'static key without the pairing secret' (wrong psk) is tested. 'Pairing records without the static private key' has no test; ProVerif does not model a static key leaked with the pairing secrets intact, or the reverse.
- **Made in:** `docs/protocol-v2.md`

## Attacker: hostile-input

Anyone who can put bytes in front of a parser: a peer, the relay, the network, or a file.

### `counters-never-overflow`

A stream number, record counter or datagram sequence of 2^64-1 is rejected before any arithmetic, so no increment overflows.

- **Attack:** A peer sends the maximum counter to overflow an increment (audit M7: Swift trapped on seq + 1).
- **Defence:** Section 11.9 and 12.4: the maximum value is refused before use.
- **Check:**
  - `ctest:test_record.c:record: counter 2^64-1 is never used to seal or open` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `ctest:test_record.c:exhaustion: stream number and record counter 2^64-1 refused` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `ctest:test_record.c:exhaustion: datagram sequence 2^64-1 is never sent` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `ctest:test_record.c:window: in-order, reordered, duplicate, too-old, 2^64-1` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
- **Residue:** C core only; the other SDKs run it, so the claim holds for them if 'one implementation' does.
- **Made in:** `docs/protocol-v2.md`

### `stream-name-limits`

Stream names over 64 bytes (or invalid) are refused with an error before anything is sent; there is no unencrypted fallback.

- **Attack:** A name that makes key derivation fail and falls back to plaintext (audit M1).
- **Defence:** The name is not a KDF input; the open path refuses an invalid name first (section 11.5).
- **Check:**
  - `ctest:test_record.c:streams: invalid names return PIGEON_ERR_NAME and send nothing` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `ctest:test_record.c:names: 1..64 bytes of UTF-8; reserved names need the 0x00 prefix` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:.:TestOpenStreamRefusesInvalidNames` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
- **Residue:** Nothing beyond the limits stated in the claim.
- **Made in:** `docs/protocol-v2.md`

### `session-only-from-handshake`

A session can only be built from a completed handshake, and send and receive keys always come from the two distinct directional outputs of the handshake split.

- **Attack:** An integration passes the same key for both directions (audit H4: Swift keyed both directions with one key).
- **Defence:** The C core builds a session only from a finished handshake result (sections 2 and 6.8).
- **Check:**
  - `ctest:test_record.c:session: built only from a finished handshake, once per result` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `proverif:records:RL1` (red: ProVerif mutant M14)
- **Residue:** Nothing beyond the limits stated in the claim.
- **Made in:** `docs/protocol-v2.md`

### `no-raw-key-api` (NO CHECK)

No public API of any SDK takes raw keys, and there is no plaintext session mode.

- **Attack:** An application (or a future change) builds a session from raw keys, or sends application data unencrypted.
- **Defence:** The public APIs take identities and pairing records only (sections 2, 4, 11.4).
- **Check:** none. An absence of an API is not decided by any test or script: only reading the public API surfaces of the five SDKs shows it.
- **Residue:** The C core's session constructor is tested (session-only-from-handshake); the Go, Swift, Kotlin and TypeScript surfaces are not.
- **Made in:** `docs/protocol-v2.md`

### `session-reports-authenticated-peer`

v2 tells the application which paired peer it is talking to; what that peer may do is the application's decision.

- **Attack:** An application trusts a peer identity the protocol did not authenticate.
- **Defence:** The session exposes the peer's instance ID computed from its authenticated static key.
- **Check:**
  - `ctest:test_pigeon.c:session handshake: route, peer IDs and a stream (v2)` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:cwire:TestAcceptUnknownPeer` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
- **Residue:** Authorisation is out of scope (host-side-and-application-out-of-scope).
- **Made in:** `docs/protocol-v2.md`

### `c-core-memory-safety` (accepted concession)

Concession: a memory-safety bug in the C core affects every SDK; fuzzing under sanitizers is the mitigation, not a removal of the risk.

- **Attack:** A peer or relay sends bytes that corrupt the C core's memory.
- **Defence:** Fuzzing (fuzz-c-core), the surface check (fuzz-surface-covered) and sanitizer test runs.
- **Check:**
  - `fuzz:record` (red: none: A fuzz harness has no planted defect: it goes red only on a crash it finds, and none is recorded for it.)
  - `fuzz:session_handshake` (red: none: A fuzz harness has no planted defect: it goes red only on a crash it finds, and none is recorded for it.)
  - `fuzz:stateful` (red: commit c7c3c15)
- **Residue:** The parsers inside the vendored ngtcp2 and OpenSSL are not fuzzed here, nor Apple's Security.framework evaluation.
- **Made in:** `docs/protocol-v2.md`

### `peer-held-resources-bounded`

What a paired peer can make a session hold is bounded: at most the QUIC allowance of 100 incoming streams open at once and, of the streams no AcceptStream has asked for, at most one per name parked for two seconds, the rest reset at once.

- **Attack:** A paired peer opens streams and never finishes them, or opens streams nobody accepts.
- **Defence:** Per-name parking cap and rendezvous timeout in the Go session.
- **Check:**
  - `go:.:TestE2EWhatAPeerCanMakeASessionHold` (red: commit 25c4c76)
  - `go:.:TestDeliverIncomingStreamCapsPerName` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:.:TestDeliverIncomingStreamExpiresUnmatched` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
- **Residue:** The bound is checked for the Go session; Swift, Kotlin and C have their own stream-release tests but not this bound.
- **Made in:** `README.md`

### `stream-allowlist`

RegisterArgs.Streams and ConnectArgs.Streams, if non-empty, allowlist accepted stream names; undeclared opens are reset immediately.

- **Attack:** A peer opens a stream named something the application did not declare.
- **Defence:** The session resets undeclared opens.
- **Check:**
  - `go:.:TestE2EStreamAdmissionAllowlist` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:.:TestDeliverIncomingStreamRespectsAllowlist` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
- **Residue:** Nothing beyond the limits stated in the claim.
- **Made in:** `README.md`

### `fuzz-c-core`

The C core is fuzzed under AddressSanitizer and UndefinedBehaviorSanitizer with libFuzzer, one harness per attack-surface group, and pull-request CI replays the checked-in corpus.

- **Attack:** Hostile bytes from a peer, the relay or the network reaching a decoder, a record open, a handshake read, the greeting readers, the LAN offer parser, the ngtcp2 callbacks or the TLS trust inputs.
- **Defence:** Harnesses in c/fuzz/ replay a corpus on every gate run (make check-fuzz-coverage) and run nightly for 30 minutes each.
- **Check:**
  - `fuzz:noise` (red: none: A fuzz harness has no planted defect: it goes red only on a crash it finds, and none is recorded for it.)
  - `fuzz:pairing_codec` (red: none: A fuzz harness has no planted defect: it goes red only on a crash it finds, and none is recorded for it.)
  - `fuzz:session_handshake` (red: none: A fuzz harness has no planted defect: it goes red only on a crash it finds, and none is recorded for it.)
  - `fuzz:pairing_ceremony` (red: none: A fuzz harness has no planted defect: it goes red only on a crash it finds, and none is recorded for it.)
  - `fuzz:admission` (red: none: A fuzz harness has no planted defect: it goes red only on a crash it finds, and none is recorded for it.)
  - `fuzz:record` (red: none: A fuzz harness has no planted defect: it goes red only on a crash it finds, and none is recorded for it.)
  - `fuzz:wire` (red: none: A fuzz harness has no planted defect: it goes red only on a crash it finds, and none is recorded for it.)
  - `fuzz:ngtcp2_recv` (red: none: A fuzz harness has no planted defect: it goes red only on a crash it finds, and none is recorded for it.)
  - `fuzz:trust` (red: none: A fuzz harness has no planted defect: it goes red only on a crash it finds, and none is recorded for it.)
  - `fuzz:lan_offer` (red: none: A fuzz harness has no planted defect: it goes red only on a crash it finds, and none is recorded for it.)
  - `fuzz:stateful` (red: commit c7c3c15)
- **Residue:** The gate replays the corpus; it does not fuzz. The nightly deep run (fuzz-deep.yml) is not part of the gate. Parsers inside the vendored ngtcp2 and OpenSSL, and Apple's Security.framework trust evaluation, are not fuzzed here.
- **Made in:** `SECURITY.md`

## Attacker: other-relay

Another relay that an endpoint also uses, or that a client connects through.

### `relay-auth-bound-to-connection`

The relay-auth proof covers the TLS exporter of its connection, so a relay the endpoint also uses cannot forward another relay's challenge and register or listen as the endpoint there.

- **Attack:** Relay X, which an endpoint also uses, opens its own connection to relay Y and forwards Y's challenge to the endpoint to obtain a proof.
- **Defence:** The tag covers the TLS exporter of the connection it is sent on, so a proof made on a connection to X fails at Y (🎯T97.15, section 5.3).
- **Check:**
  - `proverif:relayauth:RC1` (red: ProVerif mutant M22)
  - `go:.:TestRelayAuthProofBoundToConnection` (red: commit 90f4b8f)
  - `go:c/test/csdke2e:TestCSDKRelayAuthProofBoundToConnection` (red: commit 90f4b8f)
- **Residue:** The model assumes TLS 1.3 gives every handshake its own exporter. Browser clients cannot read an exporter, so the binding is not available to them.
- **Made in:** `SECURITY.md`, `CLAUDE.md`

### `admission-not-bound-to-relay-connection` (accepted concession)

Concession: admission is not bound to the relay connection; a relay X a client connects through can spend relay Y's challenge and gains one admitted connect at Y per genuine connect, and nothing else.

- **Attack:** Relay X opens its own connect to the backend's instance at Y, gives the client Y's challenge as its own, and forwards the client's message 1 to Y.
- **Defence:** None for the admitted connect. X gains no data, no pairing and no session: message 2 and everything after are keyed by keys X never has.
- **Check:**
  - `proverif:admission:AX1=false` (red: none: An expected-false lemma: it is the demonstration that the property is absent; no mutant makes it true.)
  - `proverif:admission:AX2` (red: ProVerif mutant M25)
- **Residue:** Binding R to the TLS connection would remove it, but a browser client has no TLS exporter, so the binding could not be mandatory.
- **Made in:** `SECURITY.md`, `docs/protocol-v2.md`

## Attacker: build

Whoever supplies the software to the user: the build, its dependencies, and the release path.

### `shipped-relay-has-no-tamper-code`

The shipped relay has no tamper-relay code: the misbehaving bridge exists only in a build with the pigeon_tamper tag.

- **Attack:** A hostile bridge compiled into the relay that users run.
- **Defence:** The tamper relay is tag-gated; a test builds the shipped relay and rejects the seam.
- **Check:**
  - `go:cmd/pigeon:TestShippedRelayHasNoTamperSeam` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `go:cmd/pigeon:TestNoUntaggedCodeSetsTheBridgeTap` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
- **Residue:** Nothing beyond the limits stated in the claim.
- **Made in:** `CLAUDE.md`

### `shipped-builds-hardened` (NO CHECK)

The built relay binaries, the core's object code, libpigeon.a and the Android .so files have stack protection, fortified libc calls, full RELRO, PIE and a non-executable stack where the platform has them.

- **Attack:** A binary built without the hardening flags.
- **Defence:** scripts/check-hardening.py inspects the built artifacts (make check-hardening, CI's hardening job).
- **Check:** none. The inspection of the built artifacts runs in CI's hardening job and in `make check-hardening`; neither is a step of make bullseye, so the gate holds no log that shows it ran.
- **Residue:** Its own tests (hardening-inspector-fails-on-missing-flag) run in the gate.
- **Made in:** `SECURITY.md`

### `release-checksums-and-provenance` (NO CHECK)

Every GitHub release after v0.36.0 carries SHA256SUMS over its relay tarballs, and each tarball and SHA256SUMS has a GitHub build provenance attestation.

- **Attack:** A tampered release artifact, or one built outside the release workflow.
- **Defence:** The release workflow publishes SHA256SUMS and Sigstore-signed attestations (README, Verifying a release).
- **Check:** none. Only an actual release run decides it; no test or script in the gate reads the release workflow's output.
- **Residue:** The Homebrew formula and the Android AAR are not covered by an attestation, as the README says.
- **Made in:** `README.md`

### `relay-image-hardened` (NO CHECK)

The relay image is a static binary on distroless (base images pinned by digest, no shell) running as uid 65532 with a read-only-capable root filesystem.

- **Attack:** A relay image with a shell, a root user or unpinned base images.
- **Defence:** The Dockerfile and the CI image checks (hardening job, image-scan).
- **Check:** none. The image is built and inspected only in CI (the hardening and image-scan jobs); make bullseye holds no log of either.
- **Residue:** Nothing beyond the limits stated in the claim.
- **Made in:** `README.md`

### `vendored-sources-pinned` (NO CHECK)

Every vendor build script refuses to build unless the submodule gitlink, the checked-out commit and the pin all agree and no tracked file differs.

- **Attack:** A vendored library (libsodium, OpenSSL, ngtcp2) swapped for a modified one.
- **Defence:** c/vendor/pins.txt and the build scripts' checks; go run ./scripts/vendorosv checks the pins against OSV weekly.
- **Check:** none. No test plants a mismatch to show a build script refuses; scripts/check-pinned-refs.sh checks CI and release references, not the vendor scripts.
- **Residue:** Nothing beyond the limits stated in the claim.
- **Made in:** `README.md`

## Attacker: assurance

Nobody: a claim about the verification itself (how the checks are run, and that they can fail), which every other claim relies on.

### `one-implementation` (NO CHECK)

The handshake and record layer exist once, in the C core; Go (cgo), Swift, Kotlin (JNI) and TypeScript (WebAssembly) all run it.

- **Attack:** Four ports of the crypto that disagree or each carry their own bugs (audit M7, M9).
- **Defence:** One C implementation behind cgo, CPigeon, JNI and WebAssembly.
- **Check:** none. No test or script asserts that no second handshake or AEAD implementation exists in Go, Swift, Kotlin or TypeScript; the journey shows only that the SDKs agree on the wire.
- **Residue:** Interoperation (journey-every-sdk) is evidence the ports agree, not that they are ports of one source.
- **Made in:** `README.md`, `CLAUDE.md`, `docs/protocol-v2.md`

### `typescript-runs-c-core`

TypeScript runs the C core as WebAssembly, so each stream has its own key and a sealed name and datagrams have their own key.

- **Attack:** A separate TypeScript crypto implementation (audit M9) with plaintext names and shared keys.
- **Defence:** The web SDK loads the committed WASM build of the C core (🎯T73.9).
- **Check:**
  - `web:wasm.test.ts:were built from the current C core and shim (else run `make wasm`)` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `web:vectors.test.ts:vector 2 (flynn) replays byte for byte` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
  - `journey:^PASS sdk=typescript ` (red: none: No red run of this check is recorded: no commit message names a defect planted to make it fail, and the gate has no mutant for it.)
- **Residue:** That the TypeScript source contains no other crypto is not checked.
- **Made in:** `docs/protocol-v2.md`

### `host-side-and-application-out-of-scope` (accepted concession, NO CHECK)

Concession: host-side attacks (side channels, debuggers, malicious peripherals, process memory) and application-level authorisation are out of scope.

- **Attack:** An attacker on the device, or an application that trusts the wrong peer.
- **Defence:** None.
- **Check:** none. An absence of protection: there is nothing to check.
- **Residue:** Nothing beyond the limits stated in the claim.
- **Made in:** `docs/protocol-v2.md`

### `tamper-mutations-red` (NO CHECK)

`make tamper-mutations` plants one defect per tamper class in the C core and requires the harness to go red.

- **Attack:** A tamper harness that cannot fail.
- **Defence:** A mutation runner (c/test/csdke2e/mutate) with a green control run.
- **Check:** none. make tamper-mutations is excluded from the gate (scripts/test-target-exclusions.txt: it edits c/src) and from CI; its red run is recorded only in the message of commit 8a73e34 ('All 17 went red').
- **Residue:** The 17 mutations are cited as red runs of the tamper checks above; whether they still go red is never re-checked.
- **Made in:** `CLAUDE.md`

### `tlc-vacuity-gate`

No TLC model passes unless the run also reaches every state of every honest actor and the premise of every checked implication, and the gate rejects the March 2026 model that TLC passed vacuously.

- **Attack:** An invariant that passes because the states it talks about never happen.
- **Defence:** cmd/tlcgate runs the model and its witnesses in one TLC run; the March 2026 fixture must be rejected.
- **Check:**
  - `script:scripts/ci-run-tlc.sh:tlc:^tlcgate: \w+: passed, not vacuous$` (red: the tlc step's own planted failure (`rejected as vacuous, as it must`))
  - `script:scripts/ci-run-tlc.sh:tlc:^tlc: 5 models passed the vacuity gate; the March 2026 model was rejected` (red: the tlc step's own planted failure (`rejected as vacuous, as it must`))
- **Residue:** The gate's own unit tests (cmd/tlcgate) skip under -short and are not cited.
- **Made in:** `CLAUDE.md`, `README.md`

### `tlc-mutants-red`

Each TLC model has a mutant, made fresh from the spec, that TLC must reject, so a run that cannot go red fails.

- **Attack:** A model checker run that cannot fail.
- **Defence:** scripts/ci-run-tlc.sh check_mutant for each invariant.
- **Check:**
  - `script:scripts/ci-run-tlc.sh:tlc:^tlc: \d+ models passed the vacuity gate; the March 2026 model was rejected; \d+ mutants failed as they must$` (red: the tlc step's own planted failure (`^tlc: \d+ models passed the vacuity gate`))
- **Residue:** The generated lifecycle models have only three mutants (HonestPairingMatchesCodes, BackoffResetsOnSuccess twice); the invariants of those models that are not named in check_mutant have no mutant. They make no security claim.
- **Made in:** `CLAUDE.md`, `README.md`

### `proverif-mutants-falsify`

Every ProVerif lemma expected true is the target of at least one mutant of the model that must falsify it, and every mutant does.

- **Attack:** A symbolic proof that holds because the lemma is vacuous.
- **Defence:** scripts/formal-proverif.sh builds each mutant by sed and requires false on every target lemma.
- **Check:**
  - `script:scripts/formal-proverif.sh:proverif:^formal-proverif: all lemmas proved; every mutant falsifies its target$` (red: the proverif step's own planted failure (`^  ok   M\d+ `))
- **Residue:** A mutant is a one-line edit made by the same author; whether it is the right defect is judged by reading.
- **Made in:** `SECURITY.md`, `README.md`

### `fuzz-surface-covered`

Every C entry point that parses or acts on bytes from a peer or the relay has a fuzz harness, or an exception with a reason.

- **Attack:** A new decoder or callback that no harness reaches.
- **Defence:** scripts/check-fuzz-surface.py derives the entry points from the source and fails when one has no harness.
- **Check:**
  - `script:scripts/check-fuzz-surface.py:c-security:^check-fuzz-surface: \d+ entry points, \d+ fuzzed, \d+ excluded with a reason$` (red: commit 1f5b72a)
- **Residue:** The 26 excluded entry points are listed with reasons in c/fuzz/surface-exclusions.txt; whether each reason is sound is a judgement.
- **Made in:** `SECURITY.md`

### `fuzz-coverage-ratchet`

Line and branch coverage of c/src under the fuzz corpus is measured per file and ratcheted in both directions.

- **Attack:** Corpus or harness decay that silently stops reaching code.
- **Defence:** scripts/fuzz-coverage.py check against c/fuzz/coverage-baseline.txt.
- **Check:**
  - `script:scripts/fuzz-coverage.py:c-security:^fuzz-coverage: real: lines .* at the baseline$` (red: commit 8a1c7c5)
  - `script:scripts/fuzz-coverage.py:c-security:^fuzz-coverage: identity: lines .* at the baseline$` (red: commit 8a1c7c5)
- **Residue:** The baseline is tied to a toolchain and host; it runs in make bullseye on the maintainer's machine, not in CI.
- **Made in:** `SECURITY.md`

### `key-material-wiped`

A struct holding key material is wiped by its free or close path, and a local key buffer is wiped on every exit path.

- **Attack:** Key material left in freed or stack memory.
- **Defence:** scripts/check-secrets.py checks structs and exit paths.
- **Check:**
  - `script:scripts/check-secrets.py:c-security:every key-holding local wiped on every exit path$` (red: commit 7e3ed56)
- **Residue:** Wiping the C core's memory does not wipe copies the SDKs make (Go, Swift, Kotlin and TypeScript hold identities; see IdentityWipeTest and the Swift identity tests). Host-side memory attacks are out of scope.
- **Made in:** `SECURITY.md`

### `hardening-inspector-fails-on-missing-flag`

scripts/check-hardening.py fails on each missing hardening property: its own tests build files with each flag removed.

- **Attack:** A hardening inspector that cannot fail.
- **Defence:** scripts/tests/test_check_hardening.py.
- **Check:**
  - `script:scripts/tests/test_check_hardening.py:c-security:^Ran \d+ tests in [\d.]+s$` (red: the c-security step's own planted failure (`^Ran \d+ tests in [\d.]+s$`))
- **Residue:** This shows the inspector can fail, not that the shipped binaries pass (shipped-builds-hardened).
- **Made in:** `SECURITY.md`
