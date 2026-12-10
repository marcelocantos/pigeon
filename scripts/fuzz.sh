#!/usr/bin/env bash
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
#
# Build every libFuzzer harness under c/fuzz/ with ASan + UBSan and run
# each for a fixed budget (🎯T73.12). `make fuzz` calls this.
#
#   scripts/fuzz.sh [harness ...]       default: every harness
#   scripts/fuzz.sh --list              the harness names, one per line
#
# Environment:
#   FUZZ_CC     clang with libFuzzer (Apple clang has none; the Makefile
#               picks Homebrew LLVM on macOS)
#   FUZZ_TIME   seconds per harness (default 60)
#   FUZZ_JOBS   harnesses run concurrently (default 1)
#   FUZZ_WORK   scratch directory for generated inputs, logs and crash
#               artifacts (default c/fuzz/work, git-ignored)
#   FUZZ_CORPUS directory whose <harness> subdirectories hold the working
#               corpus the run grows (default $FUZZ_WORK/corpus). The
#               scheduled workflow restores it from a cache.
#   FUZZ_REPLAY 1 = do not fuzz: run each harness once over the checked-in
#               corpus (and nothing else), under the same sanitizers.
#               Seconds, not minutes: the pull-request check.
#   FUZZ_MINIMISE 1 = after a clean run, merge the working corpus and the
#               checked-in one into the smallest set with the same
#               coverage and make that the working corpus.
#   FUZZ_BUILD_ONLY 1 = build the harnesses into $FUZZ_WORK/bin and stop
#               (scripts/fuzz-coverage.sh uses the same flags elsewhere).
#
# The checked-in seeds (c/fuzz/corpus/<harness>) are read, never written:
# libFuzzer adds new inputs to the first corpus directory, the work one.
# Exits non-zero if any harness fails to build or reports a finding; a
# finding leaves its reproducer in $FUZZ_WORK/artifacts/<harness>.
set -euo pipefail

repo="$(cd "$(dirname "$0")/.." && pwd)"
cd "$repo"

FUZZ_CC="${FUZZ_CC:-clang}"
FUZZ_TIME="${FUZZ_TIME:-60}"
FUZZ_JOBS="${FUZZ_JOBS:-1}"
FUZZ_WORK="${FUZZ_WORK:-$repo/c/fuzz/work}"
FUZZ_CORPUS="${FUZZ_CORPUS:-$FUZZ_WORK/corpus}"
FUZZ_REPLAY="${FUZZ_REPLAY:-0}"
FUZZ_MINIMISE="${FUZZ_MINIMISE:-0}"
FUZZ_BUILD_ONLY="${FUZZ_BUILD_ONLY:-0}"
vendor="$repo/c/vendor/build"

# The harness table: "name kind" lines in c/fuzz/harnesses.txt.
all_harnesses=()
harness_kinds=()
while read -r name kind _; do
    case "$name" in ''|'#'*) continue ;; esac
    all_harnesses+=("$name")
    harness_kinds+=("$kind")
done < c/fuzz/harnesses.txt
kind_of() {
    local i
    for i in "${!all_harnesses[@]}"; do
        if [[ "${all_harnesses[$i]}" == "$1" ]]; then echo "${harness_kinds[$i]}"; return; fi
    done
    echo unknown
}
if [[ "${1:-}" == --list ]]; then
    printf '%s\n' "${all_harnesses[@]}"
    exit 0
fi
if [[ $# -gt 0 ]]; then
    harnesses=("$@")
else
    harnesses=("${all_harnesses[@]}")
fi

if ! "$FUZZ_CC" --version >/dev/null 2>&1; then
    echo "fuzz: FUZZ_CC=$FUZZ_CC is not a working compiler" >&2
    exit 1
fi
echo "fuzz: compiler: $("$FUZZ_CC" --version | head -n 1)"
if [[ "$FUZZ_REPLAY" == 1 ]]; then
    echo "fuzz: replaying the checked-in corpus once per harness"
else
    echo "fuzz: budget ${FUZZ_TIME}s per harness"
fi

common_flags=(
    -g -O1 -fno-omit-frame-pointer
    -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all
    -DFUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION
    -DPIGEON_FUZZ_UNSAFE_ACCEPT_ANY_TAG
    -DPIGEON_NOISE_TEST_HOOKS
    -DPIGEON_CRYPTO_LIBSODIUM
    -Idist -Ic/src -Ic/include -Ic/fuzz -I"$vendor/include"
)
# UBSan's function-type check trips on libsodium's callbacks on Apple
# silicon (as in the test-c-* targets).
if [[ "$(uname -s)" == Darwin ]]; then
    common_flags+=(-fno-sanitize=function)
fi
# The stateful harness runs the cipher that ships: the same flags without
# the identity cipher and the fuzzing build mode.
real_flags=()
for f in "${common_flags[@]}"; do
    case "$f" in
    -DFUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION|-DPIGEON_FUZZ_UNSAFE_ACCEPT_ANY_TAG) ;;
    *) real_flags+=("$f") ;;
    esac
done
real_flags+=(-DPIGEON_FUZZ_REAL_CIPHER)
sodium_lib=("$vendor/lib/libsodium.a")
ngtcp2_libs=(
    "$vendor/lib/libngtcp2_crypto_quictls.a" "$vendor/lib/libngtcp2.a"
    "$vendor/lib/libssl.a" "$vendor/lib/libcrypto.a"
)
# The transport's Apple trust path (🎯T72.2) needs the Security framework.
if [[ "$(uname -s)" == Darwin ]]; then
    ngtcp2_libs+=(-framework Security -framework CoreFoundation)
fi

bin="$FUZZ_WORK/bin"
mkdir -p "$bin"

build() {
    local h="$1"
    local src="c/fuzz/fuzz_$h.c"
    case "$(kind_of "$h")" in
    core)
        "$FUZZ_CC" "${common_flags[@]}" "$src" dist/pigeon.c \
            "${sodium_lib[@]}" -lpthread -o "$bin/fuzz_$h"
        ;;
    transport)
        # The harness #includes c/src/ngtcp2_transport.c (its test seam);
        # the core comes from the amalgamation.
        "$FUZZ_CC" "${common_flags[@]}" "$src" dist/pigeon.c \
            "${ngtcp2_libs[@]}" "${sodium_lib[@]}" -lpthread -ldl -o "$bin/fuzz_$h"
        ;;
    lan)
        # #includes c/src/listener_ngtcp2.c for its static parsers; the
        # transport it calls is linked as its own unit.
        "$FUZZ_CC" "${common_flags[@]}" "$src" c/src/ngtcp2_transport.c dist/pigeon.c \
            "${ngtcp2_libs[@]}" "${sodium_lib[@]}" -lpthread -ldl -o "$bin/fuzz_$h"
        ;;
    real)
        # The cipher that ships: no identity cipher, no fuzzing build mode.
        "$FUZZ_CC" "${real_flags[@]}" "$src" dist/pigeon.c \
            "${sodium_lib[@]}" -lpthread -o "$bin/fuzz_$h"
        ;;
    *)
        echo "fuzz: c/fuzz/harnesses.txt: no kind for $h" >&2
        return 1
        ;;
    esac
}

# Leak checks need LeakSanitizer, which macOS does not support.
leaks=1
if [[ "$(uname -s)" == Darwin ]]; then leaks=0; fi

run() {
    local h="$1"
    local work="$FUZZ_CORPUS/$h"
    local artifacts="$FUZZ_WORK/artifacts/$h"
    mkdir -p "$work" "$artifacts"
    local rc=0
    if [[ "$FUZZ_REPLAY" == 1 ]]; then
        ASAN_OPTIONS="detect_leaks=$leaks:abort_on_error=1:halt_on_error=1" \
        UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1" \
            "$bin/fuzz_$h" -runs=0 -print_final_stats=1 \
                -artifact_prefix="$artifacts/" -timeout=10 -rss_limit_mb=4096 \
                "c/fuzz/corpus/$h" > "$FUZZ_WORK/$h.log" 2>&1 || rc=$?
        return "$rc"
    fi
    ASAN_OPTIONS="detect_leaks=$leaks:abort_on_error=1:halt_on_error=1" \
    UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1" \
        "$bin/fuzz_$h" -max_total_time="$FUZZ_TIME" -print_final_stats=1 \
            -artifact_prefix="$artifacts/" -timeout=10 -rss_limit_mb=4096 \
            "$work" "c/fuzz/corpus/$h" > "$FUZZ_WORK/$h.log" 2>&1 || rc=$?
    if [[ "$rc" == 0 && "$FUZZ_MINIMISE" == 1 ]]; then
        local min="$FUZZ_WORK/min/$h"
        rm -rf "$min"
        mkdir -p "$min"
        ASAN_OPTIONS="detect_leaks=$leaks:abort_on_error=1:halt_on_error=1" \
        UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1" \
            "$bin/fuzz_$h" -merge=1 -timeout=10 -rss_limit_mb=4096 \
                "$min" "$work" "c/fuzz/corpus/$h" >> "$FUZZ_WORK/$h.log" 2>&1 || rc=$?
        if [[ "$rc" == 0 ]]; then
            rm -rf "$work"
            mv "$min" "$work"
        fi
    fi
    return "$rc"
}

failed=()
for h in "${harnesses[@]}"; do
    if [[ ! -f "c/fuzz/fuzz_$h.c" ]]; then
        echo "fuzz: no harness c/fuzz/fuzz_$h.c" >&2
        exit 1
    fi
    if ! build "$h"; then
        echo "fuzz: $h failed to build" >&2
        failed+=("$h(build)")
    fi
done
if [[ ${#failed[@]} -gt 0 ]]; then
    echo "fuzz: build failures: ${failed[*]}" >&2
    exit 1
fi

if [[ "$FUZZ_BUILD_ONLY" == 1 ]]; then
    echo "fuzz: built ${harnesses[*]} in $bin"
    exit 0
fi

# Run the harnesses in batches of FUZZ_JOBS (bash 3.2 has no `wait -n`);
# each records its own exit status, so no status is lost to `wait`.
status_dir="$FUZZ_WORK/status"
rm -rf "$status_dir"
mkdir -p "$status_dir"
running=0
for h in "${harnesses[@]}"; do
    ( rc=0; run "$h" || rc=$?; echo "$rc" > "$status_dir/$h" ) &
    running=$((running + 1))
    if [[ $running -ge $FUZZ_JOBS ]]; then
        wait
        running=0
    fi
done
wait

printf '\n%-20s %-6s %12s %8s %8s\n' harness result runs cov corpus
for h in "${harnesses[@]}"; do
    rc="$(cat "$status_dir/$h" 2>/dev/null || echo missing)"
    log="$FUZZ_WORK/$h.log"
    runs="$(sed -n 's/^stat::number_of_executed_units: *//p' "$log" | tail -n 1)"
    cov="$(sed -n 's/^#[0-9]*.*cov: \([0-9]*\).*/\1/p' "$log" | tail -n 1)"
    corp="$(sed -n 's/^#[0-9]*.*corp: \([0-9]*\).*/\1/p' "$log" | tail -n 1)"
    if [[ "$rc" == 0 ]]; then
        result=ok
    else
        result=FAIL
        failed+=("$h")
    fi
    printf '%-20s %-6s %12s %8s %8s\n' "$h" "$result" "${runs:-?}" "${cov:-?}" "${corp:-?}"
done

if [[ ${#failed[@]} -gt 0 ]]; then
    for h in "${failed[@]}"; do
        echo
        echo "=== $h: last 60 lines of $FUZZ_WORK/$h.log ==="
        tail -n 60 "$FUZZ_WORK/$h.log" || true
        ls -1 "$FUZZ_WORK/artifacts/$h" 2>/dev/null | sed 's/^/    artifact: /' || true
    done
    echo "fuzz: findings in: ${failed[*]}" >&2
    exit 1
fi
if [[ "$FUZZ_REPLAY" == 1 ]]; then
    echo "fuzz: the checked-in corpus replays clean on every harness"
else
    echo "fuzz: every harness ran its budget with no finding"
fi
