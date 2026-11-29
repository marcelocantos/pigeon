#!/usr/bin/env bash
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
#
# TLC for the three lifecycle models, each paired with a mutant that must
# fail (🎯T72.7): a run that cannot go red proves nothing. Every model
# must complete with no error, and a copy of it with one seeded fault must
# violate the named invariant. The mutants are made from the current
# generated specs on each run, so they cannot drift from them.
#
# Used by `make bullseye` (tlc step) and the CI tlc job.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
bash "$root/scripts/formal-fetch-tla2tools.sh"
cd "$root/formal"

log="$(mktemp)"
mutant_log="$(mktemp)"
mutants=()
cleanup() {
    rm -f "$log" "$mutant_log"
    for m in ${mutants[@]+"${mutants[@]}"}; do rm -f "$m.tla" "$m.cfg"; done
}
trap cleanup EXIT

for mod in PairingCeremony SessionMachine PathSwitch; do
    : >"$log"
    if ! ./tlc "$mod" >"$log" 2>&1 || ! grep -q "Model checking completed. No error has been found" "$log"; then
        cat "$log" >&2
        echo "error: TLC did not pass $mod" >&2
        exit 1
    fi
    echo "tlc: $mod passed"
done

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

echo "tlc: 3 models passed; 3 mutants failed as they must"
