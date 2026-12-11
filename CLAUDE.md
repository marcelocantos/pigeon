# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Project

Pigeon is a WebTransport relay library and server (Go + C + Swift + Kotlin +
TypeScript) that enables
connections between devices where the backend is on a private network
with no ingress. It establishes a virtual WebTransport session over QUIC
such that the relay itself cannot inspect the traffic. <!-- claim: e2e-confidentiality -->

Applications import pigeon's packages rather than implementing
relay/pairing/crypto logic themselves.

## Build, Test & Run

```bash
make bullseye                     # one-button validation: every SDK + TLC + ProVerif + journey
make journey                      # v2 journey: every SDK through the relay binary
make tamper                       # misbehaving relay: every tamper class, every SDK, lossy datagrams (🎯T97.4)
make flood                        # connect-admission flood: in process and against the built relay binary (🎯T97.16)
make tamper-mutations             # plant one defect per tamper class in the C core; the harness must go red
go build -o pigeon ./cmd/pigeon   # build relay server
go test ./...                     # all Go tests (relay, crypto, protocol, E2E)
go test -run TestE2E              # E2E integration test only
swift test                        # Swift: C core via CPigeon, relay E2E
JAVA_HOME=<jdk21> android/gradlew -p android test  # Kotlin tests
make generate && make amalgamate  # regenerate from YAML specs, then dist/ and the cgo stamps
make demo                         # in-process relay + N clients + web UI
```

After any change under `c/src` or `c/include`, run `make amalgamate` before
`go test`: it rebuilds `dist/` and rewrites `pigeon_cgo_stamp.h` in `cwire/`
and `c/test/csdke2e/` (`internal/cgostamp`). Go's build cache keys a cgo
package by its own directory, so without the new stamp it runs the old C
core; `go test ./internal/cgostamp` fails on a stale stamp.

`make bullseye` is the durable green signal: gofmt, go vet, go build, go test
(all packages), swift test, kotlin :pigeon:test, web (npm test), the C
suites, TLC (PairingCeremony, SessionMachine, PathSwitch), ProVerif, the C
SDK E2E (csdke2e), the journey, the tamper harness (Go and C peers, then the
TypeScript, Swift and Kotlin clients, about 6 minutes), the admission flood
against the relay binary and the test-wiring check
(`scripts/check-test-targets.py`: every Makefile target that runs tests is
called by a gate or CI, or listed with a reason in
`scripts/test-target-exclusions.txt`). Each run writes its logs under
`.build/bullseye` of the checkout it runs in, so gates in separate worktrees
can run at once. The last step, `security-claims`
(`scripts/check-security-claims.py`), reads those logs against
`docs/security-claims.yaml`: every security claim in README.md, SECURITY.md,
this file and `docs/protocol-v2.md` sections 17 and 18 carries an HTML
comment tag naming its claim id, and the entry names the checks that decide
it; the step
fails when a named check is missing, was skipped or did not run. Claims with
no check and checks with no recorded red run are printed every run and
ratcheted in `docs/security-claims-baseline.txt`; `docs/threat-model.md` is
generated from the same file. If anything goes red across SDKs, this is the first thing to
run.

## Package Structure

### Relay Server (`cmd/pigeon/main.go`)

WebTransport relay server over QUIC/HTTP3. Backends register and get an
instance ID; clients connect by ID and traffic is bridged opaquely
(both streams and datagrams). Generates a self-signed TLS certificate
at startup for development; use --cert/--key for production certificates.

**Endpoints (HTTP/3 + HTTPS):** `GET /health`, `GET /status`, `GET /pigeon`

### Root Package (`api.go`, `pigeon.go`, `transport.go`, `webtransport.go`, `quicserver.go`)

Client-side connectivity and server library. Backends call
`pigeon.Register(ctx, &pigeon.RegisterArgs{...})` and receive a
`*Listener` plus instance ID; clients call
`pigeon.Connect(ctx, &pigeon.ConnectArgs{...})` and receive a
`*Session` with named `Stream` and `Datagram` channels, every record
sealed by the C core's v2 record layer (no unencrypted mode).
`Session.Done` / `Session.Err` report how a session ended (the peer's
close record, lost, aborted, or closed locally). Bearer token, relay
URL, and TLS live on the struct args (`Token`, `Relay`, `TLS`), not
functional options. <!-- claim: no-unencrypted-mode -->

Pairing runs on a `PairingPipe` (the bridged primary stream of a pairing
connection) driven by package `pairing` (`Register` / `Accept` on the
responder, `Initiate` on the initiator).

`WebTransportServer` and `QUICServer` are the relay server libraries
used by `cmd/pigeon` (WebTransport for browsers, raw QUIC for native
clients).

### Keys and records (`crypto/`), and the C core (`c/`, `dist/`, `cwire/`)

`crypto/` holds long-term key handling only: the `Identity` interface
(an endpoint's X25519 static key), instance IDs derived from it, the v2
stored `PairingRecord`, and the relay-auth KDF. It has no handshake and
no AEAD. <!-- claim: one-implementation -->

End-to-end encryption is protocol v2 (`docs/protocol-v2.md`), implemented
once in the C core and reached from Go through `cwire/` (cgo), from Swift
through `CPigeon`, from Kotlin through JNI and from TypeScript as
WebAssembly:
- **Handshake:** `Noise_IKpsk2_25519_ChaChaPoly_SHA256` for both pairing
  (psk and responder static key from the QR token) and reconnect (psk =
  the stored pairing secret); key confirmation before a session exists. <!-- claim: handshake-noise-ikpsk2 -->
- **Record layer:** ChaCha20-Poly1305 with per-stream keys, sealed stream
  names, authenticated close records, and datagrams under their own key
  with a 64-entry replay window. <!-- claim: record-layer-construction -->
- **Confirmation code:** 6 digits from the final handshake hash. <!-- claim: confirmation-code -->
- **Relay TLS (🎯T72.2):** every SDK verifies the relay's certificate
  chain and host by default, before the greeting (bearer token) is sent
  (`docs/protocol-v2.md` section 4.1). C: `pigeon_tls_config` (zero =
  verify; platform roots in `c/src/tls_trust_{apple,android,openssl}.c`);
  Go: a nil `TLS` means system roots; Swift/Kotlin: `RelayTLS()`. Tests
  trust the relay's certificate explicitly (`pigeon --cert-out`) rather
  than opting out. <!-- claim: relay-tls-verified-by-default -->

### Protocol Framework (`protocol/`)

Declarative state machine framework. Protocols are defined in YAML
(`protocol/pairing.yaml`, `session.yaml`, `pathswitch.yaml`) and serve as
the single source of truth for:
- Go runtime executor (`machine.go`)
- Go, Swift, Kotlin and C code generators (`gogen.go`, `swift.go`,
  `kotlin.go`, `cgen.go`)
- TLA+ spec generator (`tla.go`)
- PlantUML diagram generator (`plantuml.go`)

`protocol/wireformats.yaml` (the relay greeting) generates wire helpers
for Go, C, Swift, Kotlin and TypeScript.

### Code Generator (`cmd/protogen/`)

Reads YAML, validates, and generates Go/Swift/Kotlin/C/TLA+/PlantUML
outputs (`make generate`, then `make amalgamate` for `dist/`).

### QR Helper (`qr/`)

Terminal QR code rendering and LAN IP detection for device pairing flows.

### Misbehaving relay (`tamper_relay.go`, `c/test/csdke2e/tamper_*_test.go`)

A relay built with `-tags pigeon_tamper` (`go build -tags pigeon_tamper ./cmd/pigeon`)
taps every bridge and, steered by a seeded JSON plan posted to its
`-tamper-control` endpoint, drops, duplicates, reorders, delays, truncates,
flips, injects, splices, replays (in a session and from a recorded one),
ends and resets frames on the primary stream, every other stream and
datagrams, and runs seeded datagram loss, duplication and reordering. The
shipped relay has no such code (`cmd/pigeon/seams_test.go` proves it). The
harness runs one workload through it between every pair of Go and C peers
(`make tamper-only`, a step of `make bullseye`) and against the TypeScript,
Swift and Kotlin clients (`make tamper-clients`), and compares what each side
sent with what its SDK delivered, per stream and datagram channel, and how
each end ended against `docs/protocol-v2.md` section 14. A failure prints the
seed and the command that reruns it. `make tamper-mutations` plants one defect
per tamper class in the C core and requires the harness to go red. <!-- claim: shipped-relay-has-no-tamper-code, misbehaving-relay-handled, tamper-mutations-red -->

### Formal Model (`formal/`)

Security of protocol v2 is checked symbolically by ProVerif in
`formal/proverif/` (`bash scripts/formal-proverif.sh`), every lemma also
falsified on a mutant, within the abstractions listed at the top of
`pigeon-v2.pvl`. One model per concern:
- `session.pv`, `pairing.pv`: handshake key and pairing-secret secrecy,
  forward secrecy, injective agreement (replay resistance), route
  secrecy, pairing only with the token's psk (also when the token was
  copied in transit). <!-- claim: handshake-keys-secret, forward-secrecy, token-copy-keeps-pairing-secret -->
- `kci-a.pv`, `kci-b.pv`: one party's static key and pairing secrets
  leaked before any run. No key-compromise impersonation of the other
  party, keys secret and forward-secret, route exposed only by the
  responder's static key; the uncompromised party plays both roles. <!-- claim: no-kci -->
- `confirm.pv`: confirmation code and verdicts (8.5, 8.6). Verdicts are
  authentic; a holder of a copied token gets its key stored only if the
  users do not compare codes (up to the 10^-6 code collision ProVerif
  cannot see). <!-- claim: pairing-verdicts-authentic -->
- `records.pv`: stream keys, close records and datagrams. A record is
  accepted only for the stream, direction, channel and type its sender
  sealed it for; truncation never reads as a clean close. <!-- claim: record-only-as-sealed -->
- `relayauth.pv`: relay authentication (section 5). Injective agreement
  with the key holder on role, ID and challenge (RA1); the proof covers
  the TLS exporter of its connection, so a relay accepts only a proof
  made on a connection to it (RC1, 🎯T97.15). <!-- claim: relay-auth-key-holder, relay-auth-bound-to-connection -->
- `admission.pv`: connect admission (section 5.5). The backend admits a
  session message 1 only from a holder of a paired key, for that relay
  challenge R (AD1), and a pairing message 1 carrying A's key only if A
  made it for that R (AD2). Accepted concession, expected false: a relay
  the client connects through can spend another relay's R (AX1), one
  admitted connect per genuine connect (AX2). Message 1 carries R in
  every model.
Not modelled: counters and replay windows (TLA+'s), a static key leaked
with the pairing secrets intact, both parties compromised at once,
token expiry, and composition of the models with each other. <!-- claim: connect-admission-binds-challenge -->

The generated TLA+ models cover lifecycle only, with no attacker:
honest-run invariants of the pairing flow (`PairingCeremony.tla`), the
session transport and path lifecycle (`SessionMachine.tla`) and path
switching (`PathSwitch.tla`). Two hand-written models have an attacker
(🎯T97.2), each listing its abstractions at the top:
`RecordLayer.tla` (sections 11 and 12 against a channel attacker) and
`LANPath.tla` (the LAN upgrade in lan_upgrade.go / lan.go against an
attacker on the relay and the LAN). Both run in the gate with a mutant
per invariant.
`bash scripts/ci-run-tlc.sh` runs every model through the vacuity gate
(`cmd/tlcgate`, 🎯T97.1): TLC must pass the model, and the same run must
reach every state of every honest actor (each `X_state` variable's
`X_S == "..."` constants), the premise of every checked `A => B` or
`A ~> B`, and every `Reach_*` / `Premise_*` the model declares. A
witness may be left unreached only by a `\* tlcgate: out-of-scope
<witness> <reason>` line in the cfg. The gate must reject the March 2026
pairing model (`formal/testdata/march2026`), which TLC passes although
its server never leaves Idle. Each model also has a mutant made from the
spec that must violate a named invariant (so a run that cannot go red
fails); one model alone: `cd formal && ./tlc PairingCeremony`, or
`GOWORK=off go run ./cmd/tlcgate formal/PathSwitch.tla` with the gate. <!-- claim: tlc-vacuity-gate, tlc-mutants-red -->

### Swift Package (`Package.swift`, `Sources/PigeonCore/`, `Sources/Pigeon/`)

SPM targets **`PigeonCore`** (pure Swift, no cryptography: opaque
pairing record and artifact types, credential stores, generated machines
and wire helpers, and the deprecated unencrypted `PigeonConn` relay pipe, backend
side only: `register` and `listen`, since `connect` can no longer produce a
message 1)
and **`Pigeon`** (full stack: PigeonCore + CPigeon + ngtcp2: identities,
`PigeonPairing` / `PigeonPairingResponder`, `PigeonSession` /
`PigeonListener`; every handshake and record runs in the C core). Pigeon
runs on macOS and iOS (device and simulator): macOS links the host
vendor `.a` files (`make build-vendor-deps`); iOS links per-SDK
XCFrameworks from `make build-vendor-deps-ios` (`c/vendor/build-ios.sh`),
which Package.swift declares only once they exist. The physical-iPhone
oracle is `scripts/ios-device-e2e.sh` (run it as a cv job in the `lab`
pool; it also checks and holds a spyder reservation;
`e2e/ios-device-oracle`, signed
with an existing wildcard development profile): LAN pairing + encrypted
echo with a verified relay certificate, and system-root checks against
the deployed relay.

### Android/Kotlin Library (`android/pigeon/`)

Android Library (AAR, AGP `com.android.library`) containing `Identity`,
`PairingRecord` / `PairingArtifact`, credential stores, `pair()` and
`connectPaired()`, `Session` / `Stream` / `Datagram` over the C core
through JNI (`PigeonNative`), and the generated machines. The packaged AAR includes
`libpigeon-jni.so` for `arm64-v8a` and `x86_64`, each statically linked
against a vendored libsodium built per-ABI by `c/vendor/build-android.sh`.
Consumed via JitPack (`com.github.marcelocantos:pigeon:<tag>`).
Requires JDK 17+ / Android API 33+ (for X25519 support) and an
Android NDK r27+ install on the build host (pinned to
`29.0.14206865` via `android.ndkVersion` in `android/pigeon/build.gradle.kts`).
Desktop JVM unit tests still run on the host platform via
`gradlew :pigeon:testDebugUnitTest`; the AAR is built via
`gradlew :pigeon:assembleRelease`.

## Deployment

Fly.io config in `fly.toml`. Multi-stage Dockerfile (`golang:1.27-alpine`
-> `alpine:3.21`). WebTransport over QUIC on UDP port 443. Shared-cpu-1x,
256MB.

## Homebrew

The formula in `marcelocantos/homebrew-tap` is published by
[tapper](https://github.com/marcelocantos/tapper) from the dev Mac, not by CI.
After a release's assets have uploaded (`.github/workflows/release.yml`), run
`make release-tap TAG=vX.Y.Z` (or `tapper push --version vX.Y.Z`). Config lives in `tapper.yaml`;
the tap token is read from the macOS keychain, so no Actions secret is needed.
Docker must be running.

## Delivery

Merged to master.
