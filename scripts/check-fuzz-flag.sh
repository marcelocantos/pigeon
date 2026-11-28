#!/usr/bin/env bash
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
#
# The fuzzing-only identity cipher (PIGEON_FUZZ_UNSAFE_ACCEPT_ANY_TAG,
# c/src/record.c) disables authentication. Fail if any shipped build
# configuration names it or the libFuzzer build-mode macro, or if the
# amalgamation lost the guard that refuses to compile it outside a
# fuzzing build. The runtime half of the check is the default-build test
# "record: tags are verified" in c/test/test_record.c.
set -euo pipefail

repo="$(cd "$(dirname "$0")/.." && pwd)"
cd "$repo"

shipped=(
    Package.swift
    Dockerfile
    c/CMakeLists.txt
    android/pigeon/src/main/cpp/CMakeLists.txt
    android/pigeon/build.gradle.kts
    web/wasm/build.sh
)
# Every file that compiles the core for an SDK.
while IFS= read -r f; do shipped+=("$f"); done < <(git ls-files 'cwire/*.go' 'cwire/*.c' 'Sources/CPigeon/*' 'web/wasm/*.c' 'c/jni/*.c')

bad=0
for f in "${shipped[@]}"; do
    [[ -f "$f" ]] || continue
    if grep -n -E 'PIGEON_FUZZ_UNSAFE_ACCEPT_ANY_TAG|FUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION' "$f"; then
        echo "check-fuzz-flag: $f enables the fuzzing-only AEAD bypass" >&2
        bad=1
    fi
done

guard='#error "PIGEON_FUZZ_UNSAFE_ACCEPT_ANY_TAG disables authentication; fuzzing builds only"'
if ! grep -qF "$guard" dist/pigeon.c; then
    echo "check-fuzz-flag: dist/pigeon.c lost the guard on the fuzzing-only flag" >&2
    bad=1
fi
if [[ $bad -ne 0 ]]; then exit 1; fi
echo "check-fuzz-flag: no shipped build enables the fuzzing-only AEAD bypass"
