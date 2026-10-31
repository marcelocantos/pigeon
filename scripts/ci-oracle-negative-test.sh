#!/usr/bin/env bash
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
# Fail-closed self-test: CI job commands must reject broken Pairing TLC and failing Kotlin tests.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
cd "$root"

bash scripts/formal-fetch-tla2tools.sh

cd "$root/formal"
if ./tlc -config testdata/PairingCeremonyBroken.cfg PairingCeremony 2>&1 \
    | grep -q "Model checking completed. No error has been found"; then
    echo "error: PairingCeremony broken-invariant oracle did not fail TLC" >&2
    exit 1
fi

log="$(mktemp)"
: >"$log"
for mod in PairingCeremony SessionMachine PathSwitch; do ./tlc "$mod" >>"$log" 2>&1; done
completed="$(grep -c "Model checking completed. No error has been found" "$log" || true)"
rm -f "$log"
if [ "$completed" != "3" ]; then
    echo "error: ci-run-tlc positive path broken (got $completed completions)" >&2
    exit 1
fi
: >"$log"
./tlc -config testdata/PairingCeremonyBroken.cfg PairingCeremony >>"$log" 2>&1 || true
./tlc SessionMachine >>"$log" 2>&1 || true
./tlc PathSwitch >>"$log" 2>&1 || true
completed="$(grep -c "Model checking completed. No error has been found" "$log" || true)"
rm -f "$log"
if [ "$completed" = "3" ]; then
    echo "error: ci-run-tlc-style run did not fail on broken PairingCeremony cfg" >&2
    exit 1
fi

if [ -z "${JAVA_HOME:-}" ]; then
    if command -v /usr/libexec/java_home >/dev/null 2>&1; then
        JAVA_HOME="$(/usr/libexec/java_home -v 21 2>/dev/null || true)"
    fi
fi
if [ -z "${JAVA_HOME:-}" ]; then
    echo "error: JDK 21 required for Kotlin oracle negative control" >&2
    exit 1
fi
export JAVA_HOME
export ANDROID_HOME="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-$HOME/Library/Android/sdk}}"
if [ ! -d "$ANDROID_HOME" ]; then
    echo "error: Android SDK not found at ANDROID_HOME=$ANDROID_HOME (Kotlin oracle negative control)" >&2
    exit 1
fi

kotlin_log="$(mktemp)"
trap 'rm -f "$kotlin_log"' EXIT
set +e
PIGEON_CI_ORACLE_NEGATIVE=1 "$root/android/gradlew" -p "$root/android" :pigeon:testDebugUnitTest \
    --no-daemon --console=plain \
    --tests "com.marcelocantos.pigeon.ci.CiOracleNegativeControlTest" >"$kotlin_log" 2>&1
kotlin_exit=$?
set -e
if [ "$kotlin_exit" -eq 0 ]; then
    echo "error: Kotlin oracleNegativeControl should fail (deliberate test failure)" >&2
    exit 1
fi
if ! grep -qE "CiOracleNegativeControlTest|deliberateFailureForOracleSelfTest" "$kotlin_log"; then
    echo "error: Gradle failed but not on deliberate oracle test" >&2
    tail -40 "$kotlin_log" >&2
    exit 1
fi

echo "ci-oracle-negative-test: pairing TLC, ci-run-tlc wrapper, and Kotlin job paths fail-closed"
