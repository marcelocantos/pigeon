#!/usr/bin/env bash
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
#
# TLC for every model, through the vacuity gate (cmd/tlcgate, 🎯T97.1),
# each paired with mutants that must fail (🎯T72.7): a run that cannot go
# red proves nothing, and neither does a run whose invariants talk about
# states that never happen. For each model the gate requires TLC to pass
# and every witness to be reached: every state of every honest actor and
# the premise of every checked implication. The gate is itself checked
# against the March 2026 pairing model, which TLC passes although its
# server never leaves Idle: the gate must reject it. The mutants are made
# from the current specs on each run, so they cannot drift from them.
#
# Used by `make bullseye` (tlc step) and the CI tlc job.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
bash "$root/scripts/formal-fetch-tla2tools.sh"
cd "$root"
export GOWORK=off

gate="$(mktemp -d)"
log="$(mktemp)"
mutant_log="$(mktemp)"
mutants=()
cleanup() {
    rm -rf "$gate"
    rm -f "$log" "$mutant_log"
    for m in ${mutants[@]+"${mutants[@]}"}; do rm -f "$root/formal/$m.tla" "$root/formal/$m.cfg"; done
}
trap cleanup EXIT
go build -o "$gate/tlcgate" ./cmd/tlcgate

models=(PairingCeremony SessionMachine PathSwitch)
model_files=()
for mod in "${models[@]}"; do model_files+=("formal/$mod.tla"); done
"$gate/tlcgate" -jar formal/tla2tools.jar "${model_files[@]}"

# The gate must reject the model that passed TLC vacuously in March 2026.
"$gate/tlcgate" -jar formal/tla2tools.jar -expect-vacuous formal/testdata/march2026/PairingCeremony.tla

cd "$root/formal"

# check_mutant MODULE INVARIANT FROM TO: copy MODULE with every line
# containing the fixed string FROM rewritten to contain TO, and require
# TLC to report INVARIANT violated on the copy.
check_mutant() {
    local mod="$1" invariant="$2" from="$3" to="$4"
    local mutant="${mod}Mutant"
    mutants+=("$mutant")
    if ! grep -qF -- "$from" "$mod.tla"; then
        echo "error: $mod mutant site not found: $from" >&2
        exit 1
    fi
    FROM="$from" TO="$to" MOD="$mod" MUTANT="$mutant" awk '
        index($0, "---- MODULE " ENVIRON["MOD"] " ----") == 1 { print "---- MODULE " ENVIRON["MUTANT"] " ----"; next }
        {
            rest = $0; out = ""
            while ((i = index(rest, ENVIRON["FROM"])) > 0) {
                out = out substr(rest, 1, i - 1) ENVIRON["TO"]
                rest = substr(rest, i + length(ENVIRON["FROM"]))
            }
            print out rest
        }' "$mod.tla" >"$mutant.tla"
    cp "$mod.cfg" "$mutant.cfg"
    : >"$mutant_log"
    ./tlc "$mutant" >"$mutant_log" 2>&1 || true
    if ! grep -qF "Error: Invariant $invariant is violated." "$mutant_log"; then
        cat "$mutant_log" >&2
        echo "error: the $mod mutant did not violate $invariant: the run cannot go red" >&2
        exit 1
    fi
    echo "tlc: $mod mutant violates $invariant, as it must"
}

# The responder's code comes from a different handshake hash than the
# initiator's.
check_mutant PairingCeremony HonestPairingMatchesCodes \
    "responder_code' = DeriveCode(HandshakeHash(" \
    "responder_code' = DeriveCode(<<\"oracle_broken\">> \\o HandshakeHash("
# A successful path change leaves the backoff level raised.
check_mutant SessionMachine BackoffResetsOnSuccess "backoff_level' = 0" "backoff_level' = 1"
check_mutant PathSwitch BackoffResetsOnSuccess "backoff_level' = 0" "backoff_level' = 1"

echo "tlc: ${#models[@]} models passed the vacuity gate; the March 2026 model was rejected; ${#mutants[@]} mutants failed as they must"
