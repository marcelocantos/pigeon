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

# Every model in formal/ is listed here; protocol/ci_wiring_test.go keeps
# this list complete.
models=(PairingCeremony SessionMachine PathSwitch RecordLayer LANPath)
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
    # The mutant is checked against the named invariant alone. With the
    # model's whole list TLC stops at whichever violated invariant a worker
    # reaches first, and a mutant that breaks two can report the other one:
    # on 2026-12-11 the RecordLayer mutant with an unauthenticated type byte
    # reported NoCrossChannel instead of CleanCloseOnlyAfterClose, once,
    # on a loaded machine.
    if ! INV="$invariant" awk '
        /^INVARIANTS?[[:space:]]*$/ { print; listing = 1; next }
        listing && /^[[:space:]]+[A-Za-z_]/ { if ($1 == ENVIRON["INV"]) { print; kept = 1 }; next }
        { listing = 0; print }
        END { if (!kept) exit 3 }' "$mod.cfg" >"$mutant.cfg"; then
        echo "error: $mod.cfg does not list the invariant $invariant" >&2
        exit 1
    fi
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

# RecordLayer (🎯T97.2): each invariant against a receiver or key
# schedule with one check removed.
# The datagram replay window's check is skipped: a replay is delivered.
check_mutant RecordLayer DatagramAtMostOnce \
    "/\\ WCheck(dgWin, DatagramWindow, q, ReservedSeq)" "/\\ q /= ReservedSeq"
# Stream keys do not bind the stream number: one stream's records open
# on another.
check_mutant RecordLayer NoCrossStream \
    'StreamKey(sess, o, n) == <<"stream", sess, o, n>>' 'StreamKey(sess, o, n) == <<"stream", sess, o>>'
# The record counter check accepts a later record: records are skipped.
check_mutant RecordLayer StreamInOrder \
    "f.n = slot[i].ctr /\\ f.type = ty" "f.n >= slot[i].ctr /\\ f.type = ty"
# A FIN ends a stream cleanly without a verified close record.
check_mutant RecordLayer CleanCloseOnlyAfterClose \
    'ELSE IF slot[i].rclosed THEN "eof" ELSE "truncated"]' 'ELSE "eof"]'
# The type byte is not authenticated: a data record read as a close.
check_mutant RecordLayer CleanCloseOnlyAfterClose \
    "f.n = slot[i].ctr /\\ f.type = ty" "f.n = slot[i].ctr"
# The datagram key does not bind the direction: the peer's datagrams
# surface as this direction's.
check_mutant RecordLayer NoCrossChannel \
    'DatagramKey(sess) == <<"datagram", sess>>' 'DatagramKey(sess) == <<"datagram">>'
# The seen-stream-number rule is skipped: a replayed first frame opens
# the stream again.
check_mutant RecordLayer StreamOpenedOnce \
    "ELSE IF ~WCheck(seen, StreamWindow, num, ReservedNumber) THEN Abort" "ELSE IF FALSE THEN Abort"
# A datagram whose tag fails still moves the replay window.
check_mutant RecordLayer WindowFollowsAccepted \
    "/\\ dgWin' = dgWin \\* the tag failed" "/\\ dgWin' = WCommit(dgWin, DatagramWindow, q) \\* the tag failed"

# LANPath (🎯T97.2): each invariant against an upgrade with one check
# removed.
# B's LAN server accepts any challenge: the attacker's own dial becomes
# the session's path.
check_mutant LANPath NoAttackerPath \
    'ChallengeMatches(ch) == pending /= "none" /\ ch = pending' 'ChallengeMatches(ch) == pending /= "none"'
# C does not check the certificate against the offer's hash: it sends the
# challenge to the attacker's server.
check_mutant LANPath ChallengeSecret 'CertMatches(server) == server = "B"' 'CertMatches(server) == TRUE'
# A connection the session refuses is confirmed to the client and left
# open with no owner (the Go backend before 2026-12 did this to one handed
# over after offerLAN gave up).
check_mutant LANPath NoSilentPath \
    '![i].send = "closed"] \* late hand-off' '![i].send = "orphaned", ![i].ok = TRUE] \* late hand-off'
# 🎯T97.18. B closes its relay carrier a grace period after its own swap,
# with C still on the relay (the Go backend before 2026-12-11).
check_mutant LANPath NoSelfInflictedLoss \
    "/\\ faulted' = (faulted \\/ c_carrier = Relay) \\* B's bound" "/\\ UNCHANGED faulted \\* B's bound"
# "ok" is written when the challenge matches, before the session has
# swapped: C swaps and closes its relay carrier under a backend still on it.
check_mutant LANPath NoSelfInflictedLoss \
    '![i].send = "verified"]' '![i].send = "verified", ![i].ok = TRUE]'

echo "tlc: ${#models[@]} models passed the vacuity gate; the March 2026 model was rejected; ${#mutants[@]} mutants failed as they must"
