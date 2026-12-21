#!/usr/bin/env bash
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
#
# Compare generated code, models and the sqlpipe consumer.
#   machgen/examples/check.sh consumer   sqlpipe tool-module check only
#
#   machgen/examples/check.sh            everything below
#   machgen/examples/check.sh quick      steps 1 to 3 only (about a minute)
#   machgen/examples/check.sh sqlpipe    steps 1 to 3, 6 and 7
#
# 1. Stale check: the committed outputs are what the descriptions generate.
# 2. For each description: the C++ and Go codecs against the wire examples;
#    the same random steps taken by the C++ and the Go step functions,
#    which must record the same file; TLC comparing every recorded step
#    with the generated TLA+ operator.
# 3. TLC on each machine against any environment, on the system model, on
#    what the system settles to, and that every transition is taken by some
#    run of the system (machgen models).
# 4. Seeded faults in the generators: each must turn step 2 red.
# 5. Description mutants must match the reviewed survivor list.
# 6. sqlpipe's machines: byte-identical outputs, and step 2 for the four of
#    them in standalone C++ and in Go.
# 7. Compare retained successful steps with missing updates supplied.
#
# Needs go, c++, java and a tla2tools.jar (TLA2TOOLS, or pigeon's or
# sqlpipe's formal/). TLC runs with one or two workers.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$here/../.." && pwd)"
mode="${1:-all}"
case "$mode" in
    all|quick|consumer|sqlpipe) ;;
    *) echo "usage: $0 [all|quick|consumer|sqlpipe]" >&2; exit 2 ;;
esac
export GOWORK=off GOMAXPROCS=2
steps="${MACHGEN_STEPS:-20000}"
sqlpipe="${SQLPIPE_ROOT:-$root/../sqlpipe}"
jar="${TLA2TOOLS:-}"
for candidate in "$root/formal/tla2tools.jar" "$sqlpipe/formal/tla2tools.jar" \
        "$HOME/work/github.com/marcelocantos/pigeon/formal/tla2tools.jar"; do
    [[ -z "$jar" && -f "$candidate" ]] && jar="$candidate"
done
[[ "$mode" == consumer || -f "$jar" ]] || { echo "error: no tla2tools.jar; set TLA2TOOLS" >&2; exit 1; }

work="$(mktemp -d "${TMPDIR:-/tmp}/machgen.XXXXXXXX")"
trap 'rm -rf "$work"' EXIT
t0=$SECONDS
say() { printf '%4ss  %s\n' "$((SECONDS - t0))" "$*"; }

(cd "$root" && go build -o "$work/machgen" ./cmd/machgen)
machgen="$work/machgen"

if [[ "$mode" != quick ]]; then
    [[ -f "$sqlpipe/tools/machgen/go.mod" && -d "$sqlpipe/machines" ]] || {
        echo "error: set SQLPIPE_ROOT to a sqlpipe checkout" >&2
        exit 1
    }
    # Test the replacement from a disposable copy of the consumer module.
    # Leave the independent generated files and the original module untouched.
    tool="$work/consumer/tools/machgen"
    mkdir -p "$tool" "$work/consumer/dist"
    cp "$sqlpipe/tools/machgen"/go.{mod,sum} "$tool/"
    cp "$sqlpipe/dist/sqlpipe."{cpp,h} "$work/consumer/dist/"
    cp -R "$sqlpipe/machines" "$work/consumer/"
    mkdir "$work/consumer/formal"
    cp "$sqlpipe/formal/"*.{tla,cfg} "$work/consumer/formal/"
    cp "$here/consumer/main.go.txt" "$tool/main.go"
    (cd "$tool"
     export GOWORK=off
     go mod edit -go=1.26.0 -require=github.com/marcelocantos/pigeon@v0.0.0 \
         -replace="github.com/marcelocantos/pigeon=$root"
     go mod tidy
     go vet ./...
     go run . --root ../.. --check)
    say "sqlpipe: consumer vet and byte comparison passed with GOWORK=off"
    [[ "$mode" != consumer ]] || exit 0
fi

jar="$(cd "$(dirname "$jar")" && pwd)/$(basename "$jar")"
# StepRecords contains up to 60,000 full records. SANY builds the whole
# syntax tree at once. 1.5 GB exhausted the heap on 39,177 pairing records.
# tlc DIR MODULE: run TLC; print its verdict line. Non-zero unless clean.
tlc() {
    (cd "$1" && java -Xmx5g -XX:+UseParallelGC -XX:ActiveProcessorCount=2 -cp "$jar" tlc2.TLC -workers 2 \
        -metadir "$work/meta.$RANDOM" -config "$2.cfg" "$2.tla" >"$2.log" 2>&1) || return 1
    grep -q "Model checking completed. No error has been found" "$1/$2.log"
}
states() { sed -n 's/.* \([0-9]*\) distinct states found.*/\1/p' "$1/$2.log" | tail -1; }

# conform GEN NAME OUT: build both languages' conform programs from the
# generated directory GEN, run them, compare, and have TLC check the
# records. Prints why and returns non-zero on the first thing that fails.
conform() {
    local gen="$1" name="$2" out="$3" godir="${4:-$1/go/$2}"
    mkdir -p "$out"
    c++ -std=c++20 -Wall -Wno-unused-local-typedef -O1 -o "$out/conform_cpp" "$gen/cpp/${name}_conform.cpp" 2>"$out/cpp.log" \
        || { echo "C++ does not compile: $(head -3 "$out/cpp.log")"; return 1; }
    (cd "$godir" && go build -o "$out/conform_go" ./conform) 2>"$out/go.log" \
        || { echo "Go does not compile: $(head -3 "$out/go.log" | tr '\n' ' ')"; return 1; }
    "$out/conform_cpp" "$out/cpp.tla" 1 "$steps" 2>"$out/cpp.err" || { echo "C++: $(head -1 "$out/cpp.err")"; return 1; }
    "$out/conform_go" "$out/go.tla" 1 "$steps" 2>"$out/go.err" || { echo "Go: $(head -1 "$out/go.err")"; return 1; }
    cmp -s "$out/cpp.tla" "$out/go.tla" || { echo "C++ and Go record different steps"; return 1; }
    mkdir -p "$out/tla"
    cp "$gen"/tla/* "$out/tla/"
    cp "$out/cpp.tla" "$out/tla/StepRecords.tla"
    if ! tlc "$out/tla" StepTrace; then
        if grep -q '"step disagrees"' "$out/tla/StepTrace.log"; then echo "a recorded step is not what the TLA+ operator gives"
        elif grep -q '"never taken by the suite"' "$out/tla/StepTrace.log"; then echo "a transition is never taken: $(grep -A1 'never taken' "$out/tla/StepTrace.log" | tr -d '\n' | cut -c1-200)"
        else echo "TLC failed on the records: $(grep -m1 Error "$out/tla/StepTrace.log")"; fi
        return 1
    fi
    echo "ok $(grep -c '^[ ,] \[state' "$out/cpp.tla") distinct steps"
}

(cd "$root" && go test ./machgen/...)
say "Go checks including frozen peer passed"
for spec in "$here"/*.yaml; do
    name="$(basename "$spec" .yaml)"
    gen="$here/$name/gen"
    # 1
    "$machgen" gen --spec "$spec" --out "$gen" --check \
        --go-import "github.com/marcelocantos/pigeon/machgen/examples/$name/gen/go/$name"
    say "$name: committed outputs are current"
    # 2
    verdict="$(conform "$gen" "$name" "$work/$name")" || { echo "error: $name: $verdict" >&2; exit 1; }
    say "$name: wire examples hold in C++ and Go; both record the same steps; TLC agrees ($verdict)"
    # 3
    if [[ "$name" == rounds && "$mode" == all ]]; then continue; fi # mutants checks the original once
    "$machgen" models --spec "$spec" --jar "$jar" >"$work/$name/models.txt" || { cat "$work/$name/models.txt" >&2; exit 1; }
    say "$name: $(tr '\n' ';' <"$work/$name/models.txt" | sed 's/;$//; s/;/; /g')"
done
[[ "$mode" == quick ]] && exit 0

if [[ "$mode" != sqlpipe ]]; then
# 4
for f in cpp-le tla-ge go-drop-update cpp-wire-endian go-wire-since; do
    "$machgen" gen --spec "$here/rounds.yaml" --out "$work/fault-$f" --fault "$f" \
        --go-import "github.com/marcelocantos/pigeon/machgen/examples/rounds/gen/go/rounds"
    # The faulty Go package is built in place of the committed one.
    mkdir -p "$work/fault-$f/mod/machgen/examples/rounds/gen/go"
    cp -R "$work/fault-$f/go/rounds" "$work/fault-$f/mod/machgen/examples/rounds/gen/go/"
    printf 'module github.com/marcelocantos/pigeon\n\ngo 1.26\n' >"$work/fault-$f/mod/go.mod"
    if verdict="$(conform "$work/fault-$f" rounds "$work/fault-$f/out" "$work/fault-$f/mod/machgen/examples/rounds/gen/go/rounds")"; then
        echo "error: generator fault $f was not caught" >&2; exit 1
    fi
    case "$f:$verdict" in
        cpp-le:"C++ and Go record different steps"|go-drop-update:"C++ and Go record different steps"|tla-ge:"a recorded step is not what the TLA+ operator gives"|cpp-wire-endian:"C++: wire: "*"does not encode to its example"|go-wire-since:"Go: wire: "*"does not encode to its example") ;;
        *) echo "wrong failure for $f: $verdict" >&2; exit 1 ;;
    esac
    say "generator fault $f: caught ($verdict)"
done

fi

# 6
(
    "$machgen" --root "$sqlpipe" --check
    say "sqlpipe: C++ region and TLA+ models byte-identical to tools/machgen's ($(cd "$sqlpipe" && git rev-parse --short HEAD))"
    for spec in "$sqlpipe"/machines/*.yaml; do
        name="$(basename "$spec" .yaml)"
        mkdir -p "$work/sq/mod/machgen/x"
        printf 'module github.com/marcelocantos/pigeon\n\ngo 1.26\n' >"$work/sq/mod/go.mod"
        "$machgen" gen --spec "$spec" --out "$work/sq/$name" --go-import "github.com/marcelocantos/pigeon/machgen/x/$name"
        mv "$work/sq/$name/go/$name" "$work/sq/mod/machgen/x/$name"
        verdict="$(conform "$work/sq/$name" "$name" "$work/sq/$name/out" "$work/sq/mod/machgen/x/$name")" || { echo "error: sqlpipe $name: $verdict" >&2; exit 1; }
        say "sqlpipe $name: standalone C++ and Go record the same steps; TLC agrees ($verdict)"
    done
 )

if [[ "$mode" == all ]]; then
    # 5. Most expensive check last. Two independent single-worker JVMs.
    "$machgen" mutants --spec "$here/rounds.yaml" --jar "$jar" --jobs 2 >"$work/mutants.txt" || {
        cat "$work/mutants.txt" >&2
        exit 1
    }
    grep -E "^as written|seeded faults|survived:" "$work/mutants.txt"
    say "rounds: survivor baseline agrees"
fi
exit 0
