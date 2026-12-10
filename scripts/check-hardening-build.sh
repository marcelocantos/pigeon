#!/usr/bin/env bash
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
#
# Build the artifacts that ship and inspect each with
# scripts/check-hardening.py (🎯T97.5): stack protection, fortified libc
# calls, full RELRO, PIE and a non-executable stack, where the platform
# has them. Fails when any property is missing from any artifact.
#
#   the relay           built with the flags .github/workflows/release.yml
#                       and the Dockerfile use (keep the three in step)
#   libpigeon.a         the C library as c/CMakeLists.txt builds it
#   libpigeon-jni.so    the Android library, per ABI whose vendored deps
#                       exist under c/vendor/build-android/<abi> (build
#                       them with c/vendor/build-android.sh), built with
#                       the NDK and the CMake file Gradle drives
#   the relay image     the Dockerfile's build stage, extracted, when
#                       HARDENING_DOCKER=1 (needs a running Docker)
#
# Environment:
#   HARDENING_OUT      where artifacts go (default: a fresh temp directory)
#   ANDROID_NDK_HOME   the NDK (default: the newest under the SDK)
#   ANDROID_ABIS       ABIs to build (default: arm64-v8a x86_64)
#   HARDENING_REQUIRE_ANDROID=1   an ABI without deps is a failure, not a skip
set -euo pipefail

repo="$(cd "$(dirname "$0")/.." && pwd)"
cd "$repo"
out="${HARDENING_OUT:-$(mktemp -d)}"
mkdir -p "$out"
export GOWORK=off

failed=0
inspect() {
    local label="$1"
    shift
    python3 -I scripts/check-hardening.py --label "$label" "$@" || failed=1
}

# --- The relay ---
extld=""
if [[ "$(uname -s)" == Linux ]]; then
    extld="-Wl,-z,relro -Wl,-z,now -Wl,-z,noexecstack"
fi
echo "== the relay"
PKG_CONFIG_PATH="$repo/c/vendor/build/lib/pkgconfig" CGO_ENABLED=1 \
    go build -buildmode=pie -ldflags "-extldflags '$extld'" -o "$out/pigeon" ./cmd/pigeon
inspect "relay $(go env GOOS)-$(go env GOARCH)" "$out/pigeon"

# A relay binary can pass on the C that other libraries (libsodium, libc)
# brought with them, so also inspect the core's own object: dist/pigeon.c
# compiled with exactly the flags cwire's cgo directives give it.
echo "== the core as cgo compiles it"
cgo_cflags="$(go list -f '{{join .CgoCFLAGS " "}}' ./cwire)"
# shellcheck disable=SC2086
${CC:-cc} $(go env CGO_CFLAGS) $cgo_cflags \
    $(PKG_CONFIG_PATH="$repo/c/vendor/build/lib/pkgconfig" pkg-config --cflags libsodium) \
    -c dist/pigeon.c -o "$out/cwire-core.o"
inspect "core object (dist/pigeon.c, cwire flags)" "$out/cwire-core.o"

# --- The C library ---
echo "== libpigeon.a"
cmake -S c -B "$out/cmake" -DCMAKE_BUILD_TYPE=Release >/dev/null
cmake --build "$out/cmake" >/dev/null
inspect "libpigeon.a" "$out/cmake/libpigeon.a"

# --- The Android library, per ABI ---
sdk="${ANDROID_SDK_ROOT:-${ANDROID_HOME:-$HOME/Library/Android/sdk}}"
ndk="${ANDROID_NDK_HOME:-}"
if [[ -z "$ndk" && -d "$sdk/ndk" ]]; then
    ndk="$sdk/ndk/$(ls -1 "$sdk/ndk" | sort -V | tail -n 1)"
fi
for abi in ${ANDROID_ABIS:-arm64-v8a x86_64}; do
    echo "== libpigeon-jni.so ($abi)"
    if [[ ! -f "c/vendor/build-android/$abi/lib/libngtcp2.a" ]]; then
        if [[ "${HARDENING_REQUIRE_ANDROID:-0}" == 1 ]]; then
            echo "check-hardening: no vendored deps for $abi (bash c/vendor/build-android.sh $abi)" >&2
            failed=1
        else
            echo "skipped: no vendored deps for $abi (bash c/vendor/build-android.sh $abi)"
        fi
        continue
    fi
    if [[ -z "$ndk" || ! -d "$ndk" ]]; then
        echo "check-hardening: Android NDK not found (set ANDROID_NDK_HOME)" >&2
        failed=1
        continue
    fi
    cmake -S android/pigeon/src/main/cpp -B "$out/android-$abi" -G Ninja \
        -DCMAKE_TOOLCHAIN_FILE="$ndk/build/cmake/android.toolchain.cmake" \
        -DANDROID_ABI="$abi" -DANDROID_PLATFORM=android-33 -DANDROID_STL=none \
        -DPIGEON_REPO_ROOT="$repo" -DCMAKE_BUILD_TYPE=Release >/dev/null
    cmake --build "$out/android-$abi" >/dev/null
    inspect "libpigeon-jni.so $abi" "$out/android-$abi/libpigeon-jni.so"
    # The .so also holds libsodium, OpenSSL and ngtcp2, whose objects bring
    # stack-check and fortified imports of their own, so inspect the core's
    # object too: it is built with the flags this repository sets.
    core_obj="$(find "$out/android-$abi" -name pigeon.c.o | head -n 1)"
    if [[ -z "$core_obj" ]]; then
        echo "check-hardening: no pigeon.c.o in the $abi build" >&2
        failed=1
    else
        inspect "core object $abi (dist/pigeon.c as the NDK build compiles it)" "$core_obj"
    fi
done

# --- The relay image's binary ---
if [[ "${HARDENING_DOCKER:-0}" == 1 ]]; then
    echo "== the Dockerfile's relay"
    docker build --target build -t pigeon-hardening-check . >/dev/null
    cid="$(docker create pigeon-hardening-check)"
    docker cp "$cid:/pigeon" "$out/pigeon-image"
    docker rm "$cid" >/dev/null
    inspect "relay image (Dockerfile)" "$out/pigeon-image"
fi

if [[ $failed -ne 0 ]]; then
    echo "check-hardening: a shipped artifact is missing a hardening property" >&2
    exit 1
fi
echo "check-hardening: every inspected artifact has the properties its platform offers (artifacts in $out)"
