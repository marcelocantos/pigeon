#!/usr/bin/env bash
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
# Fail-closed self-test: CI job commands must reject broken Pairing TLC and failing Kotlin tests.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
cd "$root"

bash scripts/formal-fetch-tla2tools.sh

pairing_negative_module=PairingCeremonyOracleBroken
pairing_negative_cfg=testdata/PairingCeremonyBroken.cfg
pairing_negative_invariant=HonestPairingMatchesCodes

enrollment_negative_module=SessionEnrollmentOracleBroken
enrollment_negative_cfg=testdata/SessionEnrollmentBroken.cfg
enrollment_negative_invariant=NoNonceReuse

enrollment_guard_negative_module=SessionEnrollmentOracleBrokenGuard
enrollment_guard_negative_cfg=testdata/SessionEnrollmentBrokenGuard.cfg
enrollment_guard_negative_invariant=AuthCheckImpliesFreshNonce

tlc_log_semantic_invariant_violation() {
    grep -qE 'Error: Invariant .+ is violated\.' "$1"
}

tlc_log_parser_or_cli_failure() {
    grep -qE 'not defined in the specification|\.tla not found|Could not parse|Parse Error|Usage:' "$1"
}

tlc_log_model_check_success() {
    grep -q 'Model checking completed. No error has been found' "$1"
}

assert_pairing_negative_semantic_failure() {
    local log="$1"
    if tlc_log_model_check_success "$log"; then
        echo "error: PairingCeremony broken-invariant oracle did not fail TLC (model check succeeded)" >&2
        exit 1
    fi
    if tlc_log_parser_or_cli_failure "$log"; then
        echo "error: PairingCeremony negative oracle must be invariant violation, not parser/CLI failure" >&2
        cat "$log" >&2
        exit 1
    fi
    if ! tlc_log_semantic_invariant_violation "$log"; then
        echo "error: PairingCeremony negative oracle missing TLC invariant violation signature" >&2
        cat "$log" >&2
        exit 1
    fi
    if ! grep -q "Error: Invariant ${pairing_negative_invariant} is violated." "$log"; then
        echo "error: expected invariant ${pairing_negative_invariant} violation in negative oracle log" >&2
        exit 1
    fi
}

cd "$root/formal"

neg_log="$(mktemp)"
trap 'rm -f "$neg_log"' EXIT
: >"$neg_log"
./tlc "$pairing_negative_module" -config "$pairing_negative_cfg" >>"$neg_log" 2>&1 || true
assert_pairing_negative_semantic_failure "$neg_log"

enrollment_neg_log="$(mktemp)"
: >"$enrollment_neg_log"
./tlc "$enrollment_negative_module" -config "$enrollment_negative_cfg" >>"$enrollment_neg_log" 2>&1 || true
if tlc_log_model_check_success "$enrollment_neg_log"; then
    echo "error: SessionEnrollment broken-invariant oracle did not fail TLC (model check succeeded)" >&2
    exit 1
fi
if tlc_log_parser_or_cli_failure "$enrollment_neg_log"; then
    echo "error: SessionEnrollment negative oracle must be invariant violation, not parser/CLI failure" >&2
    cat "$enrollment_neg_log" >&2
    exit 1
fi
if ! tlc_log_semantic_invariant_violation "$enrollment_neg_log"; then
    echo "error: SessionEnrollment negative oracle missing TLC invariant violation signature" >&2
    cat "$enrollment_neg_log" >&2
    exit 1
fi
if ! grep -q "Error: Invariant ${enrollment_negative_invariant} is violated." "$enrollment_neg_log"; then
    echo "error: expected invariant ${enrollment_negative_invariant} violation in enrollment negative oracle log" >&2
    exit 1
fi

enrollment_guard_neg_log="$(mktemp)"
: >"$enrollment_guard_neg_log"
./tlc "$enrollment_guard_negative_module" -config "$enrollment_guard_negative_cfg" >>"$enrollment_guard_neg_log" 2>&1 || true
if tlc_log_model_check_success "$enrollment_guard_neg_log"; then
    echo "error: SessionEnrollment guard-drop oracle did not fail TLC (model check succeeded)" >&2
    exit 1
fi
if tlc_log_parser_or_cli_failure "$enrollment_guard_neg_log"; then
    echo "error: SessionEnrollment guard-drop oracle must be invariant violation, not parser/CLI failure" >&2
    cat "$enrollment_guard_neg_log" >&2
    exit 1
fi
if ! tlc_log_semantic_invariant_violation "$enrollment_guard_neg_log"; then
    echo "error: SessionEnrollment guard-drop oracle missing TLC invariant violation signature" >&2
    cat "$enrollment_guard_neg_log" >&2
    exit 1
fi
if ! grep -q "Error: Invariant ${enrollment_guard_negative_invariant} is violated." "$enrollment_guard_neg_log"; then
    echo "error: expected invariant ${enrollment_guard_negative_invariant} violation in guard-drop oracle log" >&2
    exit 1
fi

cli_typo_log="$(mktemp)"
: >"$cli_typo_log"
# Wrong argv order used to look like a failing oracle while only missing -config.tla.
./tlc -config "$pairing_negative_cfg" PairingCeremony >>"$cli_typo_log" 2>&1 || true
if tlc_log_semantic_invariant_violation "$cli_typo_log"; then
    echo "error: TLC CLI typo must not count as semantic negative oracle" >&2
    exit 1
fi
if ! tlc_log_parser_or_cli_failure "$cli_typo_log"; then
    echo "error: expected parser/CLI failure for wrong ./tlc argument order" >&2
    cat "$cli_typo_log" >&2
    exit 1
fi

undefined_inv_log="$(mktemp)"
: >"$undefined_inv_log"
cat > /tmp/pigeon-oracle-broken-inv.cfg <<'EOF'
SPECIFICATION Spec
CHECK_DEADLOCK FALSE
CONSTANTS
  acceptor_identity_pub = "acceptor_id"
  acceptor_instance_id = "acceptor_instance"
  initiator_identity_pub = "initiator_id"
  initiator_instance_id = "initiator_instance"
  adversary_keys = {}
  adv_eph_pub = "adv_eph"
  adv_commit = "adv_commit"
  adv_saved_acceptor_eph = "none"
  adv_saved_initiator_eph = "none"
  adv_saved_initiator_commit = "none"
INVARIANTS
  CIOacleNegativeNever
EOF
./tlc PairingCeremony -config /tmp/pigeon-oracle-broken-inv.cfg >>"$undefined_inv_log" 2>&1 || true
rm -f /tmp/pigeon-oracle-broken-inv.cfg
if tlc_log_semantic_invariant_violation "$undefined_inv_log"; then
    echo "error: undefined invariant cfg must not count as semantic negative oracle" >&2
    exit 1
fi
if ! grep -q 'not defined in the specification' "$undefined_inv_log"; then
    echo "error: undefined invariant fixture should fail config parse" >&2
    exit 1
fi

log="$(mktemp)"
: >"$log"
for mod in PairingCeremony SessionEnrollment SessionMachine PathSwitch; do ./tlc "$mod" >>"$log" 2>&1; done
completed="$(grep -c "Model checking completed. No error has been found" "$log" || true)"
rm -f "$log"
if [ "$completed" != "4" ]; then
    echo "error: ci-run-tlc positive path broken (got $completed completions)" >&2
    exit 1
fi
: >"$log"
./tlc "$pairing_negative_module" -config "$pairing_negative_cfg" >>"$log" 2>&1 || true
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
trap 'rm -f "$neg_log" "$enrollment_neg_log" "$enrollment_guard_neg_log" "$kotlin_log"' EXIT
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

echo "ci-oracle-negative-test: pairing and enrollment TLC, ci-run-tlc wrapper, and Kotlin job paths fail-closed"
