# Test honesty — 2026-12-01

By reading. Branch `filler/audit-tests-2026-12-01`, cut from committed local `master`. No build, test, or server was run. Confirm commands are written and left unrun.

The question is whether a wrong product can still leave a gate green.

## Checklist

Generated outputs (`*_gen.go`, `*_gen.c`, `*_gen.h`, `WireGen.swift`, `WireGen.kt`, `wireGen.ts`, `dist/`, `web/src/wasm/*.{mjs,wasm}`) and `c/vendor/` are out of the read list. Everything else tracked by `git ls-files` was in scope (440 paths before that cut). A box is ticked only when that file was read through.

Ticked gates and the files the findings cite: [ci.yml](.github/workflows/ci.yml), the test, e2e, wasm, fuzz, and bullseye recipes in [Makefile](Makefile), [release.yml](.github/workflows/release.yml) through the linux test step, [hygiene.yaml](hygiene.yaml) through the fuzzing item, [hygiene_check.py](hygiene_check.py) through `held_tier`, [scripts/ci-run-tlc.sh](scripts/ci-run-tlc.sh), [scripts/ci-kotlin-test.sh](scripts/ci-kotlin-test.sh), [scripts/ci-oracle-negative-test.sh](scripts/ci-oracle-negative-test.sh), [scripts/integration-coverage.sh](scripts/integration-coverage.sh), [scripts/check-fuzz-flag.sh](scripts/check-fuzz-flag.sh), [c/test/run-ngtcp2-fin.sh](c/test/run-ngtcp2-fin.sh).

Ticked tests and the fakes they stand on: [c/test/test_ngtcp2.c](c/test/test_ngtcp2.c), [qr/qr_test.go](qr/qr_test.go), [discovery_test.go](discovery_test.go), [status_test.go](status_test.go), [auth_test.go](auth_test.go), [crypto/crypto_test.go](crypto/crypto_test.go), [export_test.go](export_test.go), [integrate_prereq_test.go](integrate_prereq_test.go), [hygiene_posture_test.go](hygiene_posture_test.go), [pathswitch_executor_fidelity_test.go](pathswitch_executor_fidelity_test.go), [dual_api_entropy_test.go](dual_api_entropy_test.go), [protocol/ci_oracle_negative_test.go](protocol/ci_oracle_negative_test.go), [web/src/wasm.test.ts](web/src/wasm.test.ts), [web/src/vectors.test.ts](web/src/vectors.test.ts), [web/e2e/global-setup.ts](web/e2e/global-setup.ts), [web/playwright.config.ts](web/playwright.config.ts), [web/package.json](web/package.json), [web/src/test-helpers/tcpTransport.ts](web/src/test-helpers/tcpTransport.ts), [android/.../CiOracleNegativeControlTest.kt](android/pigeon/src/test/kotlin/com/marcelocantos/pigeon/ci/CiOracleNegativeControlTest.kt), [RelayClientParametersTest.kt](android/pigeon/src/test/kotlin/com/marcelocantos/pigeon/peer/RelayClientParametersTest.kt), [PigeonNativeTest.kt](android/pigeon/src/test/kotlin/com/marcelocantos/pigeon/jni/PigeonNativeTest.kt), [DeviceEchoTest.kt](android/pigeon-host/src/androidTest/kotlin/com/marcelocantos/pigeon/DeviceEchoTest.kt), [fragment.go](fragment.go), [internal/quicdial/quicdial.go](internal/quicdial/quicdial.go).

Read in part, not ticked: [Makefile](Makefile) outside the recipes above, [e2e/swift/main.swift](e2e/swift/main.swift) (lines 1–40 and 160–372), [web/e2e/relay.spec.ts](web/e2e/relay.spec.ts) (header, helpers, three tests), [web/src/interop.test.ts](web/src/interop.test.ts) (the TCP hostile wrapper), [e2e_test.go](e2e_test.go) `TestE2ELANUpgrade`, [api.go](api.go) `datagramLoop`, [auth.go](auth.go) verifiers, [lan_upgrade.go](lan_upgrade.go) `offerLAN`, [cmd/pigeon-journey/main.go](cmd/pigeon-journey/main.go) contract, C `CHECK` macros and `main` return in `test_noise.c`, `test_record.c`, `test_pairing.c`, `test_pigeon.c`, `test_ngtcp2_fin.c`, [pairing/cross_swift_test.go](pairing/cross_swift_test.go) skip, [c/test/csdke2e/tls_live_test.go](c/test/csdke2e/tls_live_test.go), [internal/quicdial/quicdial_test.go](internal/quicdial/quicdial_test.go) skip, [android/.../JourneyClientTest.kt](android/pigeon/src/test/kotlin/com/marcelocantos/pigeon/journey/JourneyClientTest.kt) assume, [protocol/ci_wiring_test.go](protocol/ci_wiring_test.go) header and deploy-needs test.

Not opened line by line: the remaining product sources, the large Go/C/Swift/Kotlin suites listed in the appendix, formal models, and docs. Their names were taken from `git ls-files`, and assertion style was sampled with search, not by reading each line. Those boxes stay empty on purpose.

## Findings

### 1. `make e2e-go` runs at least one real Go end-to-end test

Severity: high. `make e2e` is the documented Go/Swift/Kotlin end-to-end entry, and its Go leg cannot fail.

[Makefile](Makefile) lines 90–91:

```
e2e-go:
	go test -count=1 -timeout=60s -run "TestStreamRoundTrip/local" .
```

Search of every `*_test.go` finds no `TestStreamRoundTrip` and no subtest named `local` or `live`. The same string exists only as `TestSessionStreamRoundTripViaCgo` and `TestGoTransportStreamRoundTrip` in package `cwire`, which `go test .` does not build, and as Swift `testStreamRoundTrip`, which this recipe does not run. `go test -run` with no match exits 0. Confirm, unrun:

```
go test -count=1 -timeout=60s -run 'TestStreamRoundTrip/local' .
```

The root package does have real end-to-end tests (`TestE2ESingleClientChat`, `TestE2ELANUpgrade`, and the rest of [e2e_test.go](e2e_test.go)). This recipe never selects them.

Smallest honest recipe:

```make
e2e-go:
	go test -count=1 -timeout=180s -v -run 'TestE2E' . | tee $(CURDIR)/.e2e-go.out
	grep -q -- '--- PASS: TestE2E' .e2e-go.out
```

`grep` is after `go test` in a separate recipe line, so Make keeps `go test`'s status. The `grep` then refuses a run that passed zero tests. Add `.e2e-go.out` to `.gitignore` only if that file would otherwise be committed; or point `tee` at `$${TMPDIR:-/tmp}`.

### 2. `make e2e-go-live` fails when the live tests fail, and only when a live test actually ran

Severity: high. The live Go gate is green for a dead pattern and would stay green if the pattern were repaired and the tests failed.

[Makefile](Makefile) lines 111–117 pipe `go test` into `grep`. The recipe shell is `/bin/sh` without `pipefail`, so the status is `grep`'s. The pattern matches both `--- FAIL` and a bare `FAIL`, so a failing run still makes `grep` exit 0. A compile error that prints `FAIL` does the same. Combined with finding 1, the `-run` pattern matches nothing, `go test` prints `ok`, and `grep` succeeds.

```make
e2e-go-live:
ifndef PIGEON_TOKEN
	$(error PIGEON_TOKEN is required for live E2E tests)
endif
	@set -o pipefail; \
	PIGEON_TOKEN=$(PIGEON_TOKEN) go test -count=1 -timeout=120s -v \
		-run 'TestE2ELive' . | tee $${TMPDIR:-/tmp}/pigeon-e2e-go-live.out; \
	grep -q -- '--- PASS: TestE2ELive' $${TMPDIR:-/tmp}/pigeon-e2e-go-live.out
```

There is no `TestE2ELive` today. Until one exists, the honest target is `$(error no live Go test; make e2e-go-live cannot pass)`, not a green `ok`.

### 3. `make bullseye` runs the C SDK QUIC suite, or it fails

Severity: high. A clean tree reports the interop step as success without linking ngtcp2.

[Makefile](Makefile) lines 542–549: if `c/vendor/build/lib/libngtcp2_crypto_quictls.a` is missing, the step writes `ok-skipped`. Lines 560–562 print that state and do not set `fail`. [Makefile](Makefile) lines 495–498 (`bullseye-prereq`) build libsodium only, not that sentinel (line 346). So a checkout that has never run `make build-vendor-deps` always skips `go test -tags csdke2e ./c/test/csdke2e/` and still exits 0.

GitHub Actions never passes `-tags csdke2e` either. [.github/workflows/ci.yml](.github/workflows/ci.yml) line 40 is `go test ./...`. The `csdke2e` files are built only with `//go:build csdke2e`. The `tls-live` job runs `TestCVerifyLiveRelay` after a master deploy, not on a pull request. `make test-c-ngtcp2` (the C driver in [c/test/test_ngtcp2.c](c/test/test_ngtcp2.c) and [c/test/test_ngtcp2_fin.c](c/test/test_ngtcp2_fin.c)) is not a bullseye step and is not a CI job.

Smallest change: delete the `else` branch and treat a missing sentinel as failure, and build it first.

```make
	 ( $(MAKE) build-vendor-deps \
	   && { go test -tags csdke2e -count=1 -timeout=180s ./c/test/csdke2e/ \
	        && CGO_CFLAGS="$(CSDKE2E_OPENSSL_CGO_CFLAGS)" go test -tags csdke2e -count=1 -timeout=120s -run TestCVerify ./c/test/csdke2e/; } \
	      > /tmp/bullseye/interop.log 2>&1 \
	   && echo ok > /tmp/bullseye/interop.status \
	   || echo fail > /tmp/bullseye/interop.status ) & \
```

Drop the `ok-skipped)` arm, or make it set `fail=1`. Add `test-c-ngtcp2` to the same fan-out once finding 4 is fixed, or the fin tests stay off every default gate. CI should grow a job that runs the same two `go test -tags csdke2e` lines after `build-vendor-deps`. [.github/workflows/ci.yml](.github/workflows/ci.yml) today builds libsodium only.

### 4. An ngtcp2 init failure fails `make test-c-ngtcp2`

Severity: high. The only test in [c/test/test_ngtcp2.c](c/test/test_ngtcp2.c) that opens a connection treats every failure as a pass.

Lines 128–133:

```
    if (rv != 0) {
        printf("SKIP (no relay: %s)\n", t.last_error);
        tests_passed++;  // count as passed (optional test)
        return;
    }
```

`main` (lines 158–159) exits 0 when `tests_passed == tests_run`. A broken `pigeon_ngtcp2_transport_init` returns non-zero whether or not a relay is up, and the suite stays green. The comment calls it a skip. The other tests in this file check struct offset, a 2 MB size cap, a non-zero return on a NULL config, and that `close` on a zeroed struct does not crash. They do not check a handshake.

[c/test/test_ngtcp2_fin.c](c/test/test_ngtcp2_fin.c) line 16 exits 1 from `CHECK`. That file is honest and is not on the default gate (finding 3).

Do not count a skip as a pass. Split the optional dial out of the always-on binary:

```c
    if (getenv("PIGEON_NGTCP2_RELAY") == NULL) {
        printf("SKIP (set PIGEON_NGTCP2_RELAY=1 to dial)\n");
        tests_run--;
        return;
    }
    if (rv != 0) {
        printf("FAIL: transport_init: %s\n", t.last_error);
        return;
    }
```

`tests_run--` undoes the `TEST()` increment so a developer machine without a relay still fails the real unit tests. The gate that claims the dial sets `PIGEON_NGTCP2_RELAY=1` and starts a relay first. Any `rv != 0` in that mode leaves `tests_passed` short and `main` returns 1.

### 5. The bytes in `web/src/wasm` are the bytes a fresh `make wasm` writes

Severity: high. The CI check hashes the committed wasm against a hash committed beside it.

[web/src/wasm.test.ts](web/src/wasm.test.ts) lines 31–40 compare `manifest.json` `inputs` to source hashes and `artifacts` to the wasm bytes. Updating the wasm and the manifest in one commit keeps both checks green. [Makefile](Makefile) lines 79–84 (`wasm-check`) rebuild with pinned emscripten and `cmp`s. That target is not in the bullseye step list (lines 530–532 and 558 run `npm test` only) and not in [.github/workflows/ci.yml](.github/workflows/ci.yml). [web/package.json](web/package.json) line 9 runs `wasm.test.ts`, `vectors.test.ts`, and `interop.test.ts`. The vectors test does replay `c/test/noise_vectors.txt` through `pigeon_vectors.wasm`, which is a real check of that module. It does not rebuild `pigeon_core.wasm`, and it does not run under a substituted artifact whose manifest was rewritten.

Add to the `web` bullseye step and to the `web-e2e` job, after `npm test`:

```make
	$(MAKE) wasm-check
```

`wasm-check` is the comparison that does not trust the manifest. It needs the pinned emscripten toolchain; until that job exists, do not describe the manifest hash as proof the wasm was built from the tree.

### 6. The browser suite drives `web/src`, and a bad relay certificate fails it

Severity: high. The Playwright job can pass while the TypeScript client is broken, and while certificate checks are off.

[web/playwright.config.ts](web/playwright.config.ts) lines 26–28 pass `--ignore-certificate-errors`. [web/e2e/relay.spec.ts](web/e2e/relay.spec.ts) lines 50–99 inject a second client (`writeMessage`, `readExact`, `openPigeon`) and never import [web/src/relay.ts](web/src/relay.ts) or [web/src/transport.ts](web/src/transport.ts). Lines 160–186 skip when `PIGEON_TOKEN` is empty. [web/e2e/global-setup.ts](web/e2e/global-setup.ts) lines 36–39 set that variable in the setup process so a local relay can run; that part is fine if workers inherit the environment. The ignore-certificate flag means a wrong `serverCertificateHashes` value still connects. The page's own hash option (relay.spec.ts lines 87–91) cannot fail the test.

The node suite does import the SDK, through [web/src/test-helpers/tcpTransport.ts](web/src/test-helpers/tcpTransport.ts). That fake differs from WebTransport in ways that hide faults:

- Line 49 sets `ready` to an already resolved promise. A browser transport is not ready before the handshake.
- Line 57 turns a socket `error` into the same `onClosed` path as a clean end (lines 137–146). The SDK cannot observe a transport error.
- Lines 90–97 call `sock.write` and ignore a `false` return, so the SDK never sees backpressure.

[cmd/pigeon-journey/main.go](cmd/pigeon-journey/main.go) lines 44–47 use the same bridge for the TypeScript leg. The journey's TypeScript result is not a browser result.

Smallest change for the browser gate: delete the `--ignore-certificate-errors` argument, and drive the page with the built SDK (`connect` / `register` from `web/src`) pointed at the local relay and `serverCertificateHashes`. Keep one negative test that uses a hash of the wrong certificate and expects the dial to reject. The TCP bridge can stay for node, but `ready` should follow the bridge's greeting, `error` should reject `closed` with an error, and `write` should wait on `'drain'` when `sock.write` returns false.

[web/playwright.config.ts](web/playwright.config.ts) lines 12–13 set `globalTeardown` to the same module whose default export is `globalSetup` ([web/e2e/global-setup.ts](web/e2e/global-setup.ts) lines 25 and 46). Playwright calls the default export. Teardown therefore starts a second relay on `LOCAL_WT_PORT` and never calls `stopRelay`. Confirm, unrun: `cd web && npm run test:e2e` and see whether the process exits non-zero after the tests. Split the files:

```ts
// web/e2e/global-teardown.ts
import { globalTeardown } from "./global-setup.js";
export default globalTeardown;
```

and point `globalTeardown` at that file.

### 7. `scripts/integration-coverage.sh` exits non-zero when tests fail

Severity: medium. The script prints a coverage figure after throwing the test status away. It is not wired into CI. Anyone who treats its exit code as a gate is misled.

[scripts/integration-coverage.sh](scripts/integration-coverage.sh) line 16 is `set -uo pipefail` (no `-e`). Lines 38–39 and 63–64 end the `go test` pipelines with `|| true`. A failing suite still reaches the coverage report and exits 0, unless the coverage build itself fails (line 44).

```bash
set -euo pipefail
go test -count=1 -timeout=180s -coverprofile="$COVERDIR/unit.out" ./...
# phase B the same way, with no trailing "|| true"
```

### 8. The oracle-negative script runs in CI, including on a machine with no Android SDK

Severity: medium. The script that checks "a red TLC run is a real invariant, and Gradle can go red" does not run in any workflow. The Go wrapper that would run it skips on the CI image.

[protocol/ci_oracle_negative_test.go](protocol/ci_oracle_negative_test.go) lines 33–37: if `ANDROID_HOME` is missing, `t.Skipf`. [.github/workflows/ci.yml](.github/workflows/ci.yml) `test` job does not set `ANDROID_HOME`. `androidSDKRoot` then uses `~/Library/Android/sdk`, which is not a directory on `ubuntu-latest`. The skip always fires there. The `tlc` job (lines 207–214) runs [scripts/ci-run-tlc.sh](scripts/ci-run-tlc.sh), which does have real mutants (lines 39–66) and fails if they do not go red. That part is honest. [scripts/ci-oracle-negative-test.sh](scripts/ci-oracle-negative-test.sh) is stricter (parser failures must not count as semantic failures; the Kotlin test in [CiOracleNegativeControlTest.kt](android/pigeon/src/test/kotlin/com/marcelocantos/pigeon/ci/CiOracleNegativeControlTest.kt) must fail the build) and is invoked by nothing in `.github/workflows/`. The other tests in `ci_oracle_negative_test.go` (lines 96–116) only require the script to contain certain strings. A script that prints those strings and exits 0 would pass them.

Remove the `t.Skipf`. Call the script from the `tlc` job (it already has a JDK). The script already exits 1 when the SDK directory is missing (its own lines 159–162), which is the honest behaviour the Go test currently avoids.

### 9. `qr.Print` on an empty string is asserted

Severity: low. One test cannot fail except by panic, and the sibling test accepts any non-empty write.

[qr/qr_test.go](qr/qr_test.go) lines 18–31. `TestPrint` checks `buf.Len() == 0` only. `TestPrintInvalidURL` has no assertion; the comment says so.

```go
func TestPrintInvalidURL(t *testing.T) {
	var buf bytes.Buffer
	Print(&buf, "")
	if buf.Len() == 0 {
		t.Fatal("Print wrote nothing for an empty string")
	}
}
```

Replace the expected body with whatever `Print` is supposed to do for an empty string (refuse, or write a stable marker). `TestLanIP` (lines 11–15) only rejects an empty string, so a non-address still passes. Assert `net.ParseIP(ip) != nil`.

### 10. A wrong LAN / path-switch executor fails a test

Severity: medium. The only Go test aimed at the PathSwitch model passes while the executor is not the model.

[pathswitch_executor_fidelity_test.go](pathswitch_executor_fidelity_test.go) lines 15–31 fail if `session.go`, `lan.go`, `api.go`, or `transport.go` mention `PathSwitchBackendMachine`, `PathSwitchClientMachine`, or `PathSwitchRelayMachine`. A hand-rolled `offerLAN` that drops the challenge, skips the cert hash, or swaps the carrier on a mismatch stays green. TLC on `PathSwitch` does not import this file.

[e2e_test.go](e2e_test.go) `TestE2ELANUpgrade` (from line 926) is a real test and does run under `go test .`: it waits for `LANReady` and `UsingLAN`, then checks a stream and a datagram. It does not replace finding 10. It also does not check a bad challenge.

Keep the e2e test. Replace the absence test with one that fails when the executor is wrong. Smallest addition in the existing e2e style: after a successful upgrade, a second client whose challenge response is one byte off must not observe `UsingLAN() == true`. Delete `TestENT006GoExecutorDoesNotDispatchPathSwitchYAMLMachine`, or flip it so the presence of the generated machine is required once that wiring lands. An absence lock is not an oracle.

### 11. The Swift wire end-to-end refuses a bad certificate

Severity: medium. Three of the four checks in the Swift e2e binary accept every certificate.

[e2e/swift/main.swift](e2e/swift/main.swift) lines 36–38:

```swift
sec_protocol_options_set_verify_block(opts.securityProtocolOptions, { _, _, c in c(true) }, .main)
```

`register`, `listen`, and `connect` (lines 200–223) all use `quicConnect`. A relay certificate that does not chain to a trusted root still passes "register", "stream round-trip", and "10 messages in order". The fourth test (line 276) uses `RelayTLS` and is not this hole. `make e2e-swift` and `make e2e-swift-live` run this binary.

Delete the verify block. Use the same trust evaluation as `RelayTLS` (the CA file `LocalRelay` already writes at line 339). Lines 366–369 exit 0 when `Network` cannot be imported ("skipping"). On a Darwin runner that branch is dead. If this target is ever built elsewhere, exit 1.

### 12. A missing shipped build file fails the fuzz-flag check

Severity: low. [scripts/check-fuzz-flag.sh](scripts/check-fuzz-flag.sh) lines 28–29: `[[ -f "$f" ]] || continue`. Deleting `Dockerfile` or `Package.swift` leaves the gate green. The `#error` guard check on `dist/pigeon.c` (lines 36–41) is real and does fail. This script runs from `test-c-only` and from the fuzz CI job.

```bash
[[ -f "$f" ]] || { echo "check-fuzz-flag: missing $f" >&2; bad=1; continue; }
```

## What is not a finding

These were easy to misread. They can fail, or they say what they skip.

- C `CHECK` in `test_noise.c`, `test_record.c`, `test_pairing.c`, and `test_pigeon.c` returns before `PASS()`. `main` returns 1 when the counts differ. `test_ngtcp2_fin.c` calls `exit(1)`.
- [scripts/ci-run-tlc.sh](scripts/ci-run-tlc.sh) uses `|| true` on the mutant (line 59) and then requires the invariant-violation line. A mutant that stays green fails the script.
- [web/src/vectors.test.ts](web/src/vectors.test.ts) compares WASM ciphertext to `c/test/noise_vectors.txt`, not to itself.
- [dual_api_entropy_test.go](dual_api_entropy_test.go) scans the tree. `TestENT008NoLiveSessionChannelCommentFailsClosed` only checks the regex against a string the test built; the walker test is the real one.
- [hygiene_posture_test.go](hygiene_posture_test.go), [integrate_prereq_test.go](integrate_prereq_test.go), and most of [protocol/ci_wiring_test.go](protocol/ci_wiring_test.go) match source text. They fail if the text is removed. They do not prove the command works. Finding 8 is the case where the executing test is skipped.
- [CiOracleNegativeControlTest.kt](android/pigeon/src/test/kotlin/com/marcelocantos/pigeon/ci/CiOracleNegativeControlTest.kt) is disabled unless `PIGEON_CI_ORACLE_NEGATIVE=1`. That is correct for the unit job. It is only useful if finding 8's script runs.
- [JourneyClientTest.kt](android/pigeon/src/test/kotlin/com/marcelocantos/pigeon/journey/JourneyClientTest.kt) `assumeTrue` on `PIGEON_JOURNEY_DIR` skips in `:pigeon:test`. The journey binary fails if the client does not write `JOURNEY-RESULT`. That skip is not a silent pass of the journey.
- [c/test/csdke2e/tls_live_test.go](c/test/csdke2e/tls_live_test.go) skips without `PIGEON_LIVE_RELAY`. `make test-tls-live` sets it, and the `tls-live` job calls that target after deploy. Pull requests do not run it (ranked below).
- [internal/quicdial/quicdial_test.go](internal/quicdial/quicdial_test.go) lines 133–141 skip if 4000 binds never share a port. On a shared IPv4 port space that skip is rare. The assertions after the skip are real.
- [pairing/cross_swift_test.go](pairing/cross_swift_test.go) line 61 skips off Darwin. The macOS journey and Swift tests cover a pairing path. The Ubuntu `test` job never runs this file.
- [examples/echo/backend/keychain_identity_darwin_test.go](examples/echo/backend/keychain_identity_darwin_test.go) is `//go:build darwin && cgo` and skips when the keychain errors. The Ubuntu Go job does not compile it.
- `TestE2ELANUpgrade` checks `UsingLAN` and post-upgrade bytes. It is not a fake of itself.
- Fuzz harnesses return 0 on ordinary inputs and `abort` on invariant breaks. The fuzz CI job runs them. [hygiene.yaml](hygiene.yaml) lines 149–157 still say the `fuzz` Make target is absent (`state: planned`, evidence `absent`). [Makefile](Makefile) line 290 defines `fuzz`, and CI runs it. [hygiene_check.py](hygiene_check.py) lines 249–251 mark every `planned` item unsatisfied and, when the absence check fails, set an advisory. Line 309 does not fail the process on advisories. `make hygiene` can exit 0 while that row is stale. Reclassify the row to `enforced` with evidence `{make_target: fuzz}` and `{ci_job: ci.yml#fuzz}`. That is ledger drift in a gate input, not a test that cannot fail.
- [DeviceEchoTest.kt](android/pigeon-host/src/androidTest/kotlin/com/marcelocantos/pigeon/DeviceEchoTest.kt) has real assertions and forbids a skip. It sets `insecureSkipVerify = true` (line 50) and is not in CI. Ranked below as a missing gate, not as a test that cannot fail.

## Ranked untested paths

Silent failure means the suite stays green. Rank is by how bad that is.

1. TypeScript client on a real browser WebTransport, with certificate hashes enforced. Nothing in CI imports `web/src` inside Chromium. The node path uses the TCP bridge in finding 6. A break in `relay.ts` framing, `ready`, or cert hashes ships green. Journey's TypeScript leg uses the same bridge.

2. C SDK against the Go relay (`c/test/csdke2e/`, `//go:build csdke2e`) on a pull request, and `make test-c-ngtcp2` anywhere in the default gates. Finding 3. This is `pigeon_register` / `pigeon_connect` / the ngtcp2 transport, including reset, FIN, and handshake deadline in `test_ngtcp2_fin.c` and `csdke2e/e2e_test.go`.

3. Platform trust stores on a pull request. `tls_trust_apple.c`, `tls_trust_openssl.c`, and `tls_trust_android.c` are exercised by `TestCVerify` only under the tag in finding 3, and by `TestCVerifyLiveRelay` only after a master deploy. A pull request can break name checks and merge. On-device verification is explicitly opted out in `DeviceEchoTest` and that instrumentation test is not in any workflow (`scripts/android-device-e2e.sh`, `scripts/ios-device-e2e.sh`, `make ios-device-e2e` are manual).

4. Amalgamated C suites `test_pigeon`, `test_noise`, and `test_pairing` on a pull request. `make bullseye` runs `test-c-only`. CI does not, except the fuzz job compiles `test_record.c` once. [hygiene.yaml](hygiene.yaml) `correctness.c-ci` records this as `planned`. A bad Noise or pairing change is red locally and green on GitHub.

5. Go datagram queue drop and `ErrDatagramTooLarge`. [api.go](api.go) lines 1043–1049 drop when `dg.rx` cannot accept, and only log. No `*_test.go` mentions `ErrDatagramTooLarge` or `SetMaxDatagramPayload`. Splitting under a small max is tested in C (`test_record.c` around the `set_max_datagram_payload` calls), not through `Session.Datagram`. A full Go queue loses payloads with no error to the sender.

6. Mutual TLS success and wrong-root rejection. [auth.go](auth.go) lines 113–124 verify the peer certificate against the pool. [auth_test.go](auth_test.go) lines 42–47 only check a missing certificate. A verifier that accepts any presented certificate still passes. `VerifyConnect` is left unset by both bundled verifiers; nothing tests a connect-time verifier.

7. Darwin keychain identity (`examples/echo/backend/keychain_identity_darwin_test.go`) on the GitHub Go job. It never compiles there. A Mac `make test-go` runs it, then skips if the keychain is unavailable.

8. `make wasm-check` (finding 5) and `scripts/ci-oracle-negative-test.sh` (finding 8).

`TestE2ELANUpgrade` covers the happy LAN swap on loopback, inside `go test .`, which CI does run. The model-versus-executor gap is finding 10, not an absent test.

## Gates, by what they actually run

| Gate | Runs | Does not run | Can it go green while wrong? |
| --- | --- | --- | --- |
| CI `test` | `go test ./...` on Ubuntu, no `csdke2e` tag | C suites, ngtcp2, browser SDK, keychain, Swift cross test, oracle-negative script | Yes, for those paths |
| CI `web-e2e` | `npm test`, then Playwright | `wasm-check`; Playwright does not import the SDK | Yes, findings 5 and 6 |
| CI `swift-test` | `swift test` | `pigeon-e2e-swift` | The wire e2e is a different target |
| CI `kotlin` | `:pigeon:test` via [scripts/ci-kotlin-test.sh](scripts/ci-kotlin-test.sh) | `DeviceEchoTest`; journey test skips without the env | Device TLS verify |
| CI `fuzz` | `make fuzz`, plus one plain `test_record` | `test_noise`, `test_pairing`, `test_pigeon`, ngtcp2 fin | Finding 4's file |
| CI `tlc` | `ci-run-tlc.sh`, ProVerif | `ci-oracle-negative-test.sh` | Finding 8 |
| CI `journey` | [scripts/ci-journey.sh](scripts/ci-journey.sh) | Browser WebTransport | TS leg is the TCP bridge |
| CI `sdlc` | `hygiene_check.py`, govulncheck | Advisory rows do not fail | Stale `planned` fuzz row |
| `make test` | Go, Swift, Kotlin, `npm test` | C, csdke2e, journey, wasm-check, Playwright | Same holes |
| `make e2e` / `e2e-go-live` | Swift binary, two Kotlin classes | The Go filter matches nothing | Findings 1 and 2 |
| `make bullseye` | Go, Swift, Kotlin, npm, `test-c-only`, TLC, ProVerif, journey | csdke2e unless vendor libs already exist; ngtcp2 target; wasm-check; Playwright | Finding 3 |
| `make test-tls-live` | `TestCVerifyLiveRelay` | Pull requests | Post-deploy only |

## Appendix — test files

One line each. "Opened" means read through. "Searched" means the assertion or skip pattern was searched and the file was not read through. "Honest" means a failure of the thing it names can fail the test. It does not mean the gate runs it.

| File | Read | Note |
| --- | --- | --- |
| `auth_test.go` | opened | Bearer match and mismatch are real. mTLS only covers a missing cert (finding 6 in the ranked list). |
| `discovery_test.go` | opened | Round-trip and truncated decode fail the test. |
| `status_test.go` | opened | Compares handler output to fixed JSON and injected version fields. |
| `export_test.go` | opened | Not a test. Exported probes. No assertion. |
| `integrate_prereq_test.go` | opened | Strings in `.jevons-integrate-prereq.yaml`. Does not read the bullseye skip. |
| `hygiene_posture_test.go` | opened | File exists, script is executable, CI text contains `govulncheck` and `hygiene_check.py`. |
| `pathswitch_executor_fidelity_test.go` | opened | Finding 10. |
| `dual_api_entropy_test.go` | opened | Tree scan. The regex self-check uses a string the test built; the walker does not. |
| `qr/qr_test.go` | opened | Finding 9. |
| `crypto/crypto_test.go` | opened | Both sides must agree, and a different label must not. |
| `protocol/ci_oracle_negative_test.go` | opened | Finding 8. |
| `c/test/test_ngtcp2.c` | opened | Finding 4. |
| `web/src/wasm.test.ts` | opened | Finding 5. Identity and datagram-drop checks in the same file are real and local. |
| `web/src/vectors.test.ts` | opened | Published vectors through WASM. Honest. |
| `web/src/test-helpers/tcpTransport.ts` | opened | Finding 6. |
| `web/e2e/global-setup.ts` | opened | Sets `PIGEON_TOKEN=__local__`. Default export is setup, not teardown. |
| `web/playwright.config.ts` | opened | Finding 6. |
| `android .../CiOracleNegativeControlTest.kt` | opened | Deliberate failure, env-gated. Honest if the script runs. |
| `android .../RelayClientParametersTest.kt` | opened | Parser rejects bad URLs. Real. |
| `android .../PigeonNativeTest.kt` | opened | Key length, instance id alphabet, uvarint bytes. Real. |
| `android .../DeviceEchoTest.kt` | opened | Real assertions. TLS opt-out. Not in CI. |
| `e2e/swift/main.swift` | part | Finding 11. v2 section uses `RelayTLS`. Exit 0 if `Network` is missing. |
| `e2e_test.go` | part | `TestE2ELANUpgrade` checks `UsingLAN` and bytes. Not selected by `make e2e-go`. |
| `c/test/csdke2e/tls_live_test.go` | part | Real name / IP / other-host checks. Skips without the env. Tag keeps it out of `go test ./...`. |
| `protocol/ci_wiring_test.go` | part | Deploy `needs` list is exact. Text checks elsewhere. |
| `cmd/pigeon-journey/main.go` | part | Contract says a missing SDK fails the run. Not a test file. |
| `scripts/ci-run-tlc.sh` | opened | Mutants must violate a named invariant. |
| `scripts/ci-oracle-negative-test.sh` | opened | Honest script, unwired. |
| `scripts/ci-kotlin-test.sh` | opened | `set -euo pipefail`, runs `:pigeon:test`. |
| `scripts/integration-coverage.sh` | opened | Finding 7. |
| `scripts/check-fuzz-flag.sh` | opened | Finding 12. |
| `c/test/test_noise.c`, `test_record.c`, `test_pairing.c`, `test_pigeon.c` | macros and `main` | Counts must match or the process exits 1. Bodies not read line by line. |
| `c/test/test_ngtcp2_fin.c` | `CHECK` macro | `exit(1)`. Not on the default gate. |
| Remaining `*_test.go`, Kotlin `src/test`, `Tests/**/*.swift`, `web/src/interop.test.ts`, `web/e2e/relay.spec.ts` | searched | Skips found are the ones cited. No second `tests_passed++` on a skip. No `assertTrue(true)`. Interop and relay.spec were read far enough for finding 6. |

Swift tests under `Tests/PigeonTests` and `Tests/PigeonRelayE2ETests` use `XCTAssert*` on codes, frames, and echoed bytes (searched, not read through). They are the suite `swift test` runs. Nothing in that search was an assertion on a value the test had just written, except ordinary round-trips of encode/decode.

## Coverage

Read through: the CI workflow, the Make recipes that define test and bullseye, the scripts in the findings, and the test files marked opened.

Read in part: the large C drivers (exit path only), `e2e_test.go` LAN section, Swift e2e, Playwright spec, journey main, `api.go` datagram loop, `auth.go` verifiers, `lan_upgrade.go` `offerLAN`, hygiene yaml through the fuzz item, `hygiene_check.py` through the exit condition.

Not read line by line: most product sources (`session.go`, `transport.go`, `c/src/*` except as cited by tests, Swift and Kotlin SDK bodies, formal TLA and ProVerif, docs). Untested-path ranks that depend on those files are from search (no matching test name), not from a full reading. A later pass should tick them before treating this appendix as exhaustive.

## Intake

Read against the tree on this branch. No build or test was run. `go test` with no match exiting 0 is the documented `go test` contract, not a run from this intake. Classifications are for the twelve numbered findings. Ranked untested paths that repeat a finding are not separate items. Nothing here was already an open target: 🎯T28, 🎯T60.6, 🎯T70, 🎯T72.2, 🎯T72.7, and 🎯T73.9 are achieved and either allow the gap or name it as residue. 🎯T60.2 is still open and is about Kotlin and TLC on GitHub, not these gates.

| Finding | Class | Why | Target |
| --- | --- | --- | --- |
| 1. `make e2e-go` | confirmed | [Makefile](Makefile) lines 90–91 select `TestStreamRoundTrip/local`. No such test exists; root `TestE2E*` in [e2e_test.go](e2e_test.go) is not selected. | 🎯T82 |
| 2. `make e2e-go-live` | confirmed | [Makefile](Makefile) lines 111–117 pipe `go test -run TestStreamRoundTrip/live` into `grep` with no `pipefail`. The pattern matches both `ok ` and `FAIL`. The fenced recipe in the finding is the proposed fix, not the current recipe. No `TestE2ELive` either. | 🎯T83 |
| 3. `make bullseye` and `csdke2e` | confirmed | [Makefile](Makefile) lines 542–549 write `ok-skipped` when `libngtcp2_crypto_quictls.a` is missing; lines 560–562 do not fail that status. `bullseye-prereq` builds libsodium only (line 495). [ci.yml](.github/workflows/ci.yml) line 40 is `go test ./...`. Files under `c/test/csdke2e/` are `//go:build csdke2e`. | 🎯T81 |
| 4. ngtcp2 init | confirmed | [c/test/test_ngtcp2.c](c/test/test_ngtcp2.c) lines 128–133 increment `tests_passed` on any non-zero init. `main` lines 158–159 exit 0 when the counts match. [c/test/test_ngtcp2_fin.c](c/test/test_ngtcp2_fin.c) line 16 does `exit(1)`, and `test-c-ngtcp2` is not a bullseye step. | 🎯T85 |
| 5. wasm bytes | confirmed | [web/src/wasm.test.ts](web/src/wasm.test.ts) lines 31–40 compare hashes to `manifest.json`. [Makefile](Makefile) `wasm-check` (lines 79–84) is absent from the bullseye web step (lines 530–532) and from [ci.yml](.github/workflows/ci.yml) `npm test` (lines 82–84). [web/src/vectors.test.ts](web/src/vectors.test.ts) replays `noise_vectors.txt` through `pigeon_vectors.wasm` only. | 🎯T90 |
| 6. browser suite | partly confirmed | [web/e2e/relay.spec.ts](web/e2e/relay.spec.ts) injects its own client and does not import `web/src`. [web/playwright.config.ts](web/playwright.config.ts) lines 26–28 pass `--ignore-certificate-errors`. [tcpTransport.ts](web/src/test-helpers/tcpTransport.ts) lines 49, 57–58, and 90–97 match the three bridge faults. [cmd/pigeon-journey/main.go](cmd/pigeon-journey/main.go) lines 44–47 use that bridge. Teardown points at [global-setup.ts](web/e2e/global-setup.ts), whose default export is setup (line 25), so the named `globalTeardown` (line 46) never runs and `stopRelay` is not called. Rejected subclaim: teardown does not start a second relay. Setup sets `PIGEON_TOKEN` (line 39), and a later call of the same default returns at lines 28–29. Whether `--ignore-certificate-errors` specifically bypasses a wrong `serverCertificateHashes` is Chromium behaviour, not something this tree shows. | 🎯T79 |
| 7. integration coverage | confirmed | [scripts/integration-coverage.sh](scripts/integration-coverage.sh) line 16 has no `-e`. Lines 38–39 and 63–64 end in `\|\| true`. No workflow calls the script. | 🎯T80 |
| 8. oracle-negative script | confirmed | [protocol/ci_oracle_negative_test.go](protocol/ci_oracle_negative_test.go) lines 33–37 skip when the SDK directory is missing. [ci.yml](.github/workflows/ci.yml) `tlc` (lines 207–210) runs `ci-run-tlc.sh` only. [scripts/ci-oracle-negative-test.sh](scripts/ci-oracle-negative-test.sh) lines 159–162 exit 1 when the SDK is missing. Lines 96–116 of the Go test only search the script text. | 🎯T86 |
| 9. `qr.Print` | partly confirmed | [qr/qr_test.go](qr/qr_test.go) lines 26–31 call `Print` on `""` with no assertion. `TestPrint` only checks a non-empty buffer. `TestLanIP` only rejects `""`. The suggested `net.ParseIP(ip) != nil` would fail the documented error return `localhost` in [qr/qr.go](qr/qr.go) lines 56–61. The target allows that fallback and rejects every other non-address. | 🎯T88 |
| 10. path-switch executor | confirmed | [pathswitch_executor_fidelity_test.go](pathswitch_executor_fidelity_test.go) lines 15–31 only forbid three generated names. [e2e_test.go](e2e_test.go) `TestE2ELANUpgrade` checks `UsingLAN` (around lines 1060–1073) and has no bad-challenge case. 🎯T60.6 records the gap as residual and is achieved. | 🎯T87 |
| 11. Swift certificate | confirmed | [e2e/swift/main.swift](e2e/swift/main.swift) lines 36–38 complete verification with `true`. `register`, `listen`, and `connect` (lines 200–223) use that helper. The v2 test at line 276 uses `RelayTLS`. Lines 366–369 exit 0 without `Network`. | 🎯T89 |
| 12. fuzz-flag missing file | confirmed | [scripts/check-fuzz-flag.sh](scripts/check-fuzz-flag.sh) lines 28–29 `continue` when a shipped path is missing. The `dist/pigeon.c` guard (lines 36–41) can still fail. Called from `test-c-only` ([Makefile](Makefile) line 188) and the fuzz job ([ci.yml](.github/workflows/ci.yml) line 182). | 🎯T84 |

Confirmed 10, partly confirmed 2, already covered 0, rejected 0. New targets: 🎯T79, 🎯T80, 🎯T81, 🎯T82, 🎯T83, 🎯T84, 🎯T85, 🎯T86, 🎯T87, 🎯T88, 🎯T89, 🎯T90.
