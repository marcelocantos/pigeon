#!/usr/bin/env bash
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
#
# CI entry point for the tamper harness (🎯T97.4): prepares the Android SDK
# the Kotlin client's gradle run needs, exactly as the journey does, then
# runs the tamper targets (what `make tamper` runs). The harness fails if any tamper class fails, and
# reports (never silently drops) a client it could not run.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
cd "$root"
bash scripts/jitpack-prepare-android.sh
export ANDROID_HOME="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-$HOME/android-sdk}}"
export ANDROID_NDK_HOME="$ANDROID_HOME/ndk/29.0.14206865"
if [ -z "${JAVA_HOME:-}" ]; then echo "error: JDK 21 required (JAVA_HOME)" >&2; exit 1; fi

# `make tamper` is `amalgamate`, then `tamper-only` and `tamper-clients`; they
# run apart here so each has its own log and status, which the security-claims
# gate reads (🎯T97.9), as `make bullseye` does.
logs=".build/bullseye"
mkdir -p "$logs"
make amalgamate
rc=0
for step in tamper-only tamper-clients; do
    name="${step/-only/}"
    step_rc=0
    make "$step" JDK21="$JAVA_HOME" > "$logs/$name.log" 2>&1 || step_rc=$?
    if [ "$step_rc" -eq 0 ]; then echo ok > "$logs/$name.status"; else echo fail > "$logs/$name.status"; rc=$step_rc; fi
    cat "$logs/$name.log"
done
if [ "$rc" -ne 0 ]; then exit "$rc"; fi
python3 -I scripts/check-security-claims.py --no-git --steps tamper,tamper-clients
