#!/usr/bin/env bash
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
cd "$root"
bash scripts/jitpack-prepare-android.sh
export ANDROID_HOME="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-$HOME/android-sdk}}"
export ANDROID_NDK_HOME="$ANDROID_HOME/ndk/29.0.14206865"
if [ -z "${JAVA_HOME:-}" ]; then
  if command -v /usr/libexec/java_home >/dev/null 2>&1; then
    JAVA_HOME="$(/usr/libexec/java_home -v 21 2>/dev/null || true)"
  fi
fi
if [ -z "${JAVA_HOME:-}" ]; then echo "error: JDK 21 required" >&2; exit 1; fi
export JAVA_HOME
android/gradlew -p "$root/android" :pigeon:test --no-daemon --console=plain
