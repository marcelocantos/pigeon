#!/usr/bin/env bash
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
#
# CI entry point for the tamper harness (🎯T97.4): prepares the Android SDK
# the Kotlin client's gradle run needs, exactly as the journey does, then
# runs `make tamper`. The harness fails if any tamper class fails, and
# reports (never silently drops) a client it could not run.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
cd "$root"
bash scripts/jitpack-prepare-android.sh
export ANDROID_HOME="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-$HOME/android-sdk}}"
export ANDROID_NDK_HOME="$ANDROID_HOME/ndk/29.0.14206865"
if [ -z "${JAVA_HOME:-}" ]; then echo "error: JDK 21 required (JAVA_HOME)" >&2; exit 1; fi
make tamper JDK21="$JAVA_HOME"
