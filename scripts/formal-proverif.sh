#!/usr/bin/env bash
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
#
# Check the symbolic models of the v2 handshake (formal/proverif/) and show
# that every lemma can fail. Exits non-zero unless:
#   - every lemma of each base model gets exactly its expected verdict
#     (security lemmas "true"; reachability and characterisation queries
#     "false", meaning ProVerif found the trace), and the base runs print
#     no result the table below does not name; and
#   - every mutant gets "false" on each of its target lemmas.
# A run that times out or errors produces no verdict and fails the check;
# it is never counted as a proof.
#
# Mutants are built from the base files by sed: a line ending in
# "(* not:Mn *)" is deleted and a line written "(*only:Mn ... *)" is
# uncommented. See formal/proverif/pigeon-v2.pvl.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
models="$root/formal/proverif"
timeout_s="${PROVERIF_TIMEOUT:-900}"
pv="$(bash "$root/scripts/formal-fetch-proverif.sh")"

# name model expected-base-verdict query (as ProVerif prints it, with the
# _N suffixes it adds to variable names removed).
lemma_table() {
    cat <<'EOF'
L1a session true not (event(InitDone(session,psk,exp(g,skA[]),exp(g,skB[]),r,p2,k1,k2)) && attacker(k1))
L1b session true not (event(InitDone(session,psk,exp(g,skA[]),exp(g,skB[]),r,p2,k1,k2)) && attacker(k2))
L1c session true not (event(RespAccept(session,psk,exp(g,skA[]),exp(g,skB[]),r,p2,k1,k2)) && attacker(k2))
L2 session true inj-event(RespAccept(session,psk,exp(g,skA[]),exp(g,skB[]),r,p2,k1,k2)) ==> inj-event(InitDone(session,psk,exp(g,skA[]),exp(g,skB[]),r,p2,k1,k2))
L3 session true inj-event(InitDone(session,psk,exp(g,skA[]),exp(g,skB[]),r,p2,k1,k2)) ==> inj-event(RespSent(session,psk,exp(g,skA[]),exp(g,skB[]),r,p2,k1,k2))
L4 session true not (event(InitStart(session,psk,exp(g,skA[]),exp(g,skB[]),r)) && attacker(r))
L5a session true not (event(InitDone(session,psk,exp(g,skA[]),exp(g,skB[]),r,p2,k1,k2)) && attacker_p1(k1))
L5b session true not (event(InitDone(session,psk,exp(g,skA[]),exp(g,skB[]),r,p2,k1,k2)) && attacker_p1(k2))
C1 session false not (event(InitStart(session,psk,exp(g,skA[]),exp(g,skB[]),r)) && attacker_p1(r))
S1 session false not event(InitDone(session,psk,exp(g,skA[]),exp(g,skB[]),r,p2,k1,k2))
S2 session false not event(RespAccept(session,psk,exp(g,skA[]),exp(g,skB[]),r,p2,k1,k2))
L1p pairing true not (event(InitDone(pair,q,exp(g,skA[]),exp(g,skB[]),empty,p2,k1,k2)) && attacker(k1))
L1q pairing true not (event(InitDone(pair,q,exp(g,skA[]),exp(g,skB[]),empty,ps,k1,k2)) && attacker(ps))
L1r pairing true not (event(RespAccept(pair,q,exp(g,skA[]),exp(g,skB[]),empty,ps,k1,k2)) && attacker(ps))
L2p pairing true inj-event(RespAccept(pair,q,exp(g,skA[]),exp(g,skB[]),empty,p2,k1,k2)) ==> inj-event(InitDone(pair,q,exp(g,skA[]),exp(g,skB[]),empty,p2,k1,k2))
L5p pairing true not (event(InitDone(pair,q,exp(g,skA[]),exp(g,skB[]),empty,ps,k1,k2)) && attacker_p1(ps))
L6 pairing true event(RespAccept(pair,q,ri,exp(g,skB[]),empty,p2,k1,k2)) ==> event(InitDone(pair,q,ri,exp(g,skB[]),empty,p2,k1,k2)) || event(QRLeaked(q))
S3 pairing false not event(RespAccept(pair,q,exp(g,skA[]),exp(g,skB[]),empty,p2,k1,k2))
EOF
}

# mutant model target-lemmas(comma-separated) description
mutant_table() {
    cat <<'EOF'
M1 session L1a,L1b,L1c MixKey and MixKeyAndHash ignore their input key material
M1 pairing L1p,L1q,L1r MixKey and MixKeyAndHash ignore their input key material
M2 session L2 the responder accepts before the confirm record
M2 pairing L2p the responder accepts before the confirm record
M3 session L3 the initiator does not verify the empty message-2 payload
M4 session L4 the route is also sent in clear
M5 session L5a,L5b no ee DH in message 2
M5 pairing L5p no ee DH in message 2
M6 pairing L6 the psk is not mixed into the key schedule
EOF
}

work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT

# make_variant <variant> <model> <targets>: write the library and model
# into $work/<variant>-<model>/. A base variant is copied unchanged. A
# mutant is the sed transform above, keeping only the queries named in
# <targets> (comma-separated; each query's first line ends "(* @Name *)").
make_variant() {
    local variant="$1" model="$2" targets="$3" dir="$work/$1-$2"
    mkdir -p "$dir"
    if [[ "$variant" == base ]]; then
        cp "$models/pigeon-v2.pvl" "$models/$model.pv" "$dir/"
        return
    fi
    mutate "$variant" <"$models/pigeon-v2.pvl" >"$dir/pigeon-v2.pvl"
    mutate "$variant" <"$models/$model.pv" >"$dir/full.pv"
    if cmp -s "$dir/pigeon-v2.pvl" "$models/pigeon-v2.pvl" &&
        cmp -s "$dir/full.pv" "$models/$model.pv"; then
        echo "error: mutant $variant changes nothing in $model" >&2
        exit 1
    fi
    awk -v keep=",$targets," '
        /^query / {
            inq = 1; name = $0
            sub(/.*\(\* @/, "", name); sub(/ \*\).*/, "", name)
            show = index(keep, "," name ",") > 0
        }
        inq { if (show) print; if ($0 ~ /\.[ \t]*$/) inq = 0; next }
        { print }' "$dir/full.pv" >"$dir/$model.pv"
}

mutate() {
    sed -e "/not:$1[^0-9]/d" -e "s/^\( *\)(\*only:$1 \(.*\) \*)\$/\1\2/"
}

run_variant() {
    local dir="$work/$1-$2" rc=0 start="$SECONDS"
    perl -e 'alarm shift; exec @ARGV' "$timeout_s" \
        "$pv" -lib "$dir/pigeon-v2.pvl" "$dir/$2.pv" >"$dir/log" 2>&1 || rc=$?
    echo "$rc" >"$dir/rc"
    echo "$((SECONDS - start))" >"$dir/secs"
    # verdict<TAB>query, one line per RESULT.
    grep '^RESULT' "$dir/log" |
        sed -E 's/_[0-9]+//g; s/^RESULT //; s/^(.*) is (true|false|cannot be proved)\.$/\2	\1/' \
            >"$dir/results" || true
}

# verdict_of <variant> <model> <query>
verdict_of() {
    awk -F'\t' -v q="$3" '$2 == q { print $1; exit }' "$work/$1-$2/results"
}

# Each run is variant:model:targets (targets empty for a base run).
runs="base:session: base:pairing:"
while read -r mutant model targets _desc; do
    runs="$runs $mutant:$model:$targets"
done <<EOF
$(mutant_table)
EOF

pids=()
for run in $runs; do
    IFS=: read -r variant model targets <<<"$run"
    make_variant "$variant" "$model" "$targets"
    run_variant "$variant" "$model" &
    pids+=("$!")
done
for pid in "${pids[@]}"; do wait "$pid"; done

fail=0
for run in $runs; do
    IFS=: read -r variant model _targets <<<"$run"
    dir="$work/$variant-$model"
    rc="$(cat "$dir/rc")"
    echo "ran $variant $model in $(cat "$dir/secs")s"
    if [[ "$rc" != 0 ]]; then
        echo "FAIL $variant $model: proverif exited $rc (142 = timed out after ${timeout_s}s); no verdict"
        tail -5 "$dir/log" | sed 's/^/    /'
        fail=1
    fi
done

echo "Base models (ProVerif $(basename "$(dirname "$pv")")):"
for model in session pairing; do
    named=0
    while read -r name m want query; do
        [[ "$m" == "$model" ]] || continue
        named=$((named + 1))
        got="$(verdict_of base "$model" "$query")"
        if [[ "$got" == "$want" ]]; then
            echo "  ok   $name ($model): $got"
        else
            echo "  FAIL $name ($model): got '${got:-no result}', want $want"
            fail=1
        fi
    done <<EOF
$(lemma_table)
EOF
    printed="$(wc -l <"$work/base-$model/results" | tr -d ' ')"
    if [[ "$printed" != "$named" ]]; then
        echo "  FAIL $model printed $printed results but the table names $named"
        fail=1
    fi
done

echo "Mutants (each target lemma must be false):"
while read -r mutant model targets desc; do
    for name in $(echo "$targets" | tr ',' ' '); do
        query="$(lemma_table | awk -v n="$name" '$1 == n { sub(/^[^ ]+ [^ ]+ [^ ]+ /, ""); print; exit }')"
        got="$(verdict_of "$mutant" "$model" "$query")"
        if [[ "$got" == false ]]; then
            echo "  ok   $mutant ($desc): $name ($model) false"
        else
            echo "  FAIL $mutant ($desc): $name ($model) got '${got:-no result}', want false"
            fail=1
        fi
    done
done <<EOF
$(mutant_table)
EOF

if [[ "$fail" != 0 ]]; then
    echo "formal-proverif: FAILED" >&2
    exit 1
fi
echo "formal-proverif: all lemmas proved; every mutant falsifies its target"
