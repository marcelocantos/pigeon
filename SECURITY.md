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

- The handshakes' security properties are checked symbolically by the
  ProVerif models in `formal/proverif`, within the abstractions those
  models list (perfect cryptography, one role per party, compromise only
  after the honest runs, a record layer reduced to the confirm record).
- The record layer (`docs/protocol-v2.md` sections 11 and 12) is
  model-checked by TLC in `formal/RecordLayer.tla` against an attacker
  that owns the channel (drops, duplicates, reorders, truncates, replays
  across streams, directions, sessions and between streams and
  datagrams, and injects): streams deliver an in-order prefix, a clean
  end only after the close record, no record on another stream or
  channel, each stream opened once, each datagram at most once, and only
  authentic datagrams move the replay window. Abstractions (symbolic
  AEAD, one direction, small bounds) are listed at the top of the model.
- The C core is fuzzed under AddressSanitizer and UndefinedBehaviorSanitizer
  with libFuzzer (`make fuzz`; harnesses in `c/fuzz/`, listed in
  `c/fuzz/harnesses.txt`):
  - `scripts/check-fuzz-surface.py` derives every C entry point that
    parses or acts on bytes from a peer or the relay (decoders, record
    opens, handshake reads, the relay greeting readers, the LAN offer
    parser, the ngtcp2 callbacks, the TLS trust inputs) from the source and
    fails when one has no harness; the exceptions, each with a reason, are
    in `c/fuzz/surface-exclusions.txt`. The parsers inside the vendored
    ngtcp2 and OpenSSL are not fuzzed here, and neither is the Apple
    Security.framework trust evaluation.
  - Most harnesses run with a fuzzing-only identity cipher so that they
    get past authentication. `c/fuzz/fuzz_stateful.c` does not: it builds
    two sessions with the real handshake and ciphers and puts the fuzzer
    between them (drop, duplicate, reorder, truncate, flip, splice), and
    asserts what each side delivers against `docs/protocol-v2.md`
    sections 11 and 12.
  - Pull-request CI replays the checked-in corpus (`c/fuzz/corpus`, seeds
    plus inputs a deep run grew, and any reproducer). `fuzz-deep.yml`, a
    nightly workflow, fuzzes each harness for 30 minutes with a corpus
    kept between runs and uploads a reproducer on a crash.
  - `scripts/fuzz-coverage.py` measures line and branch coverage of
    `c/src` per file under that corpus, for the shipped cipher and the
    fuzzing one, and ratchets it in both directions
    (`c/fuzz/coverage-baseline.txt`). It runs in `make bullseye` on the
    maintainer's machine; the baseline is tied to a toolchain and host.
- `scripts/check-secrets.py` fails on a variable-time comparison in the C
  sources, on a struct holding key material that its free or close path
  does not wipe, and on a local key buffer that some exit path does not
  wipe.
- `scripts/check-hardening.py` inspects the built relay binaries, the
  core's object code, `libpigeon.a` and the Android `.so` files for stack
  protection, fortified libc calls, full RELRO, PIE and a non-executable
  stack where the platform has them (musl has no fortified calls, Mach-O
  no RELRO). The `hardening` job in `ci.yml` and `make check-hardening`
  run it; its own tests build files with each flag removed.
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
