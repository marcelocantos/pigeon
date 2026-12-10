# Security policy

## Reporting a vulnerability

Report vulnerabilities privately through GitHub's private vulnerability
reporting: open
https://github.com/marcelocantos/pigeon/security/advisories/new
and describe the issue, the affected component and version or commit,
and how to reproduce it. Please do not open a public issue or pull
request for a vulnerability before it is fixed. If that form is not
available, open a public issue that asks for a private contact and
contains no details of the vulnerability.

You will get an acknowledgement, and a fix or an assessment, as soon as
the maintainer can provide one. Pigeon is pre-1.0 and maintained by one
person, so there is no guaranteed response time.

## Scope

In scope:

- The protocol v2 implementation: the C core (`c/`, `dist/pigeon.c`,
  `dist/pigeon.h`), including the Noise_IKpsk2 handshake, the record
  layer, the pairing token and record codecs, and the ngtcp2 transport.
- The SDK bindings to it: Go (root package, `cwire/`, `crypto/`,
  `pairing/`), Swift (`Sources/`), Kotlin (`android/pigeon/`) and
  TypeScript (`web/src/`, including the WebAssembly build).
- The relay server (`cmd/pigeon`, `webtransport.go`, `quicserver.go`),
  including relay authentication of register and listen.
- A mismatch between the implementation and the specification in
  [`docs/protocol-v2.md`](docs/protocol-v2.md): the specification is
  normative, and where the code disagrees, the code is wrong.

Out of scope, because protocol v2 does not claim to protect against
them: everything listed in section 18 of
[`docs/protocol-v2.md`](docs/protocol-v2.md) ("What v2 does not
protect"), including metadata the relay sees, availability (the relay or
the network can drop, delay, reset or truncate traffic), a pairing token
used by whoever holds it before it is used or expires, route secrecy
after a later compromise of the responder's static key, compromise of an
endpoint, host-side attacks, and application-level authorisation. A
report that one of these is worse than section 18 describes is in scope.

Also out of scope: the deprecated, unencrypted Swift `PigeonConn` relay
pipe (it is documented as carrying no application data), example code
under `examples/`, and test fixtures and harnesses (`cmd/pigeon-journey`,
`cmd/pigeon-web-fixture`, `cmd/pigeon-android-fixture`, `faultproxy/`).

## What is verified, and how

- Protocol v2's security properties are checked symbolically by the
  ProVerif models in `formal/proverif` (`bash scripts/formal-proverif.sh`,
  in CI); every lemma is also run against a mutant of the model that
  must falsify it. What holds, against an attacker that controls the
  relay and the network:
  - Handshakes: the session master keys and the pairing secret are
    secret, also after every long-term key leaks (forward secrecy); the
    responder accepts each session or pairing from a distinct run of the
    initiator (replay resistance); the route is secret; nobody pairs
    with the responder without the token's psk, and a token copied in
    transit does not reveal the pairing secret of the real pairing.
  - Compromise before a run (one party's static key and all of its
    pairing secrets): the attacker still cannot pose as the other party
    to it (no key-compromise impersonation), its session keys stay
    secret, and stay secret when the other party's key leaks later. The
    route is exposed by the responder's static key and by nothing else.
  - Pairing confirmation: verdicts cannot be forged, moved or flipped.
    A holder of a token copied in transit can get the responder to store
    its key only if the responder's user does not compare the
    confirmation code with the initiator's screen. The model treats the
    code as collision-free; a real 6-digit code matches by chance with
    probability 10^-6 per ceremony.
  - Record layer: a stream record, close record or datagram is accepted
    only as the peer sealed it, for that stream, direction, datagram
    channel and record type, so a truncated stream never reads as a
    clean close; record contents are secret.
  - Relay authentication: each register or listen the relay accepts for
    a key-derived instance ID matches a distinct proof by the key's
    holder for that challenge and role. The proof does not name the
    relay, so a relay the endpoint also uses can forward another relay's
    challenge and register or listen as the endpoint there.
  The limits are listed at the top of `formal/proverif/pigeon-v2.pvl`:
  perfect cryptography; record counters and replay windows left to the
  TLA+ models; compromise of a static key with the pairing secrets
  intact, of both parties at once, or of ephemeral keys, not modelled;
  the uncompromised party plays both roles only in the compromise
  models; the models are checked separately, not composed.
- The C core is fuzzed under AddressSanitizer and UndefinedBehaviorSanitizer
  (`make fuzz`, and in CI).
- `make journey` runs every SDK against a Go backend through the relay
  binary, and checks that a replayed session and a one-byte handshake
  tamper at the relay position are rejected. Every client in it verifies
  the relay's certificate (signed by the run's CA) and host.
- Relay certificate verification (`docs/protocol-v2.md` section 4.1) has
  live negative tests: a default-config client refuses a self-signed
  relay and a trusted certificate for the wrong host, and sends no
  greeting (C: `c/test/csdke2e/tls_verify_test.go`; Go:
  `tls_verify_test.go`, `pairing/pairing_test.go`; Swift:
  `RelayE2ETests.testDefaultTLSRefusesUntrustedRelay`).

Past audits are in [`docs/audit/`](docs/audit/).
