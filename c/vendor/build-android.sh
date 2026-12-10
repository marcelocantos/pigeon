#!/usr/bin/env bash
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
#
# Cross-compile vendored libsodium, OpenSSL and ngtcp2 for Android ABIs.
#
# Usage:
#   ./c/vendor/build-android.sh [arm64-v8a|x86_64|all]
#
# Output layout (one per ABI):
#   c/vendor/build-android/arm64-v8a/lib/libsodium.a
#   c/vendor/build-android/arm64-v8a/include/sodium.h
#   c/vendor/build-android/x86_64/lib/libsodium.a
#   c/vendor/build-android/x86_64/include/sodium.h
#
# Requirements:
#   ANDROID_NDK_HOME (or ANDROID_NDK_ROOT) pointing at an NDK r25+ install,
#   plus autoconf, automake, glibtoolize (gnu libtool).
#
# We intentionally do NOT call libsodium's dist-build/android-*.sh
# scripts. macOS host's ar/ranlib choke on ELF object files produced
# by the NDK toolchain, silently turning libsodium.a into a 96-byte
# stub. We invoke ./configure directly with the NDK's llvm-ar /
# llvm-ranlib in $AR/$RANLIB and --disable-shared --enable-static so
# only the static archive is produced.
#
# NDK minimum API: 33 (matches the Kotlin SDK floor in android/pigeon
# build.gradle.kts and the project's JDK 17+ / Android API 33+ note).

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
# shellcheck source=c/vendor/pins.sh
source "$SCRIPT_DIR/pins.sh"
VENDOR="$SCRIPT_DIR"
OUT_ROOT="$VENDOR/build-android"

# --- NDK resolution -------------------------------------------------------
NDK="${ANDROID_NDK_HOME:-${ANDROID_NDK_ROOT:-}}"
if [ -z "$NDK" ]; then
    sdk_root="${ANDROID_SDK_ROOT:-${ANDROID_HOME:-$HOME/Library/Android/sdk}}"
    if [ -d "$sdk_root/ndk" ]; then
        latest="$(ls -1 "$sdk_root/ndk" | sort -V | tail -1)"
        NDK="$sdk_root/ndk/$latest"
    fi
fi
if [ -z "$NDK" ] || [ ! -d "$NDK" ]; then
    echo "error: Android NDK not found." >&2
    echo "  Set ANDROID_NDK_HOME or install via sdkmanager 'ndk;<version>'." >&2
    exit 1
fi
export ANDROID_NDK_HOME="$NDK"
echo "==> Using NDK: $ANDROID_NDK_HOME"

NDK_API="${ANDROID_NDK_API:-33}"

# Every source at its pinned commit (c/vendor/pins.txt), fetched if a
# fresh checkout (bin/gate -clean, JitPack) holds only gitlinks.
LIBSODIUM_PIN="$(pinned_source libsodium)"
OPENSSL_PIN="$(pinned_source openssl)"
NGTCP2_SRC="$(pinned_source ngtcp2)"

# Build from pristine exports of the verified commits: build.sh configures
# libsodium and OpenSSL inside their submodules for the host, and both
# refuse an out-of-tree build from a configured source tree.
export_source() {
    rm -rf "$2"
    mkdir -p "$2"
    git -C "$1" archive --format=tar HEAD | tar -x -C "$2"
}
LIBSODIUM_SRC="$OUT_ROOT/src/libsodium"
OPENSSL_SRC="$OUT_ROOT/src/openssl"
export_source "$LIBSODIUM_PIN" "$LIBSODIUM_SRC"
export_source "$OPENSSL_PIN" "$OPENSSL_SRC"

host_tag="$(uname | tr '[:upper:]' '[:lower:]')-x86_64"
toolchain_bin="$NDK/toolchains/llvm/prebuilt/${host_tag}/bin"
toolchain_sysroot="$NDK/toolchains/llvm/prebuilt/${host_tag}/sysroot"
if [ ! -d "$toolchain_bin" ] || [ ! -d "$toolchain_sysroot" ]; then
    echo "error: NDK toolchain not found under $NDK/toolchains/llvm/prebuilt/$host_tag" >&2
    exit 1
fi

# Run autogen once (it caches ./configure). All ABIs share that.
if [ ! -x "$LIBSODIUM_SRC/configure" ]; then
    echo "==> Running libsodium autogen.sh..."
    (cd "$LIBSODIUM_SRC" && ./autogen.sh -s)
fi

build_abi() {
    local abi="$1"            # AGP jniLibs name
    local host_triple="$2"    # autotools --host
    local clang_triple="$3"   # NDK clang prefix (e.g. aarch64-linux-android)
    local march="$4"          # -march flag value

    echo
    echo "==> Building libsodium for Android $abi (API $NDK_API)..."

    local out="$OUT_ROOT/$abi"
    local build_dir="$OUT_ROOT/build-libsodium-$abi"
    rm -rf "$build_dir" "$out"
    mkdir -p "$build_dir" "$out/lib" "$out/include"

    local nproc
    nproc="$(sysctl -n hw.logicalcpu 2>/dev/null || getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)"

    # Per-ABI env. CC points at the API-versioned NDK clang wrapper;
    # AR/RANLIB/STRIP at the NDK's llvm-* tools so static archives are
    # valid for the host running this script (macOS in our case).
    (
        cd "$build_dir"
        export CC="$toolchain_bin/${clang_triple}${NDK_API}-clang"
        export AR="$toolchain_bin/llvm-ar"
        export RANLIB="$toolchain_bin/llvm-ranlib"
        export STRIP="$toolchain_bin/llvm-strip"
        export CFLAGS="-Os -march=${march} -fPIC"
        # 16K page-size alignment future-proofs the archive for Android
        # 15+ devices; static-link consumers inherit this implicitly.
        export LDFLAGS="-Wl,-z,max-page-size=16384"

        if [ ! -x "$CC" ]; then
            echo "error: NDK clang wrapper not found: $CC" >&2
            echo "  Either bump --api or install an NDK that ships the wrapper." >&2
            exit 1
        fi

        "$LIBSODIUM_SRC/configure" \
            --host="$host_triple" \
            --prefix="$out" \
            --disable-shared \
            --enable-static \
            --disable-pie \
            --disable-soname-versions \
            --with-sysroot="$toolchain_sysroot"

        make -j"$nproc"
        make install
    )

    if [ ! -s "$out/lib/libsodium.a" ]; then
        echo "error: libsodium.a missing or empty at $out/lib/libsodium.a" >&2
        exit 1
    fi
    # Sanity: the archive must contain real object members. macOS ar
    # would silently produce a 96-byte SYMDEF-only stub if RANLIB were
    # the host's; check for size as a cheap guard.
    local sz
    sz="$(stat -f%z "$out/lib/libsodium.a" 2>/dev/null || stat -c%s "$out/lib/libsodium.a")"
    if [ "$sz" -lt 100000 ]; then
        echo "error: libsodium.a suspiciously small ($sz bytes) — likely a stub." >&2
        exit 1
    fi
    echo "==> libsodium ($abi) installed at $out  ($sz bytes)"

    # OpenSSL Configure requires the NDK compiler on PATH and the target API
    # exported. Out-of-tree builds avoid modifying the submodule or sharing
    # generated configuration between ABIs.
    local openssl_target
    case "$abi" in
        arm64-v8a) openssl_target=android-arm64 ;;
        x86_64) openssl_target=android-x86_64 ;;
    esac
    local openssl_build="$OUT_ROOT/build-openssl-$abi"
    rm -rf "$openssl_build"
    mkdir -p "$openssl_build"
    echo "==> Building OpenSSL for $abi..."
    (
        cd "$openssl_build"
        export PATH="$toolchain_bin:$PATH"
        export ANDROID_NDK_ROOT="$NDK" ANDROID_NDK_HOME="$NDK"
        export CROSS_COMPILE="$toolchain_bin/llvm-"
        "$OPENSSL_SRC/Configure" "$openssl_target" \
            -D__ANDROID_API__="$NDK_API" \
            --prefix="$out" --openssldir="$out/etc/ssl" \
            no-shared no-tests -fPIC
        make -j"$nproc" build_libs
        make install_dev
    )

    local ngtcp2_build="$OUT_ROOT/build-ngtcp2-$abi"
    rm -rf "$ngtcp2_build"
    echo "==> Building ngtcp2 for $abi..."
    cmake -S "$NGTCP2_SRC" -B "$ngtcp2_build" \
        -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" \
        -DANDROID_ABI="$abi" -DANDROID_PLATFORM="android-$NDK_API" \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$out" \
        -DENABLE_SHARED_LIB=OFF -DENABLE_STATIC_LIB=ON \
        -DENABLE_OPENSSL=ON -DOPENSSL_ROOT_DIR="$out" \
        -DOPENSSL_INCLUDE_DIR="$out/include" \
        -DOPENSSL_SSL_LIBRARY="$out/lib/libssl.a" \
        -DOPENSSL_CRYPTO_LIBRARY="$out/lib/libcrypto.a" \
        -DENABLE_LIB_ONLY=ON -DENABLE_GNUTLS=OFF \
        -DENABLE_BORINGSSL=OFF -DENABLE_WOLFSSL=OFF \
        -DENABLE_PICOTLS=OFF -DBUILD_TESTING=OFF
    cmake --build "$ngtcp2_build" --parallel "$nproc"
    cmake --install "$ngtcp2_build"
    for lib in libssl.a libcrypto.a libngtcp2.a libngtcp2_crypto_ossl.a; do
        if [ ! -s "$out/lib/$lib" ]; then
            echo "error: missing Android $abi archive: $out/lib/$lib" >&2
            exit 1
        fi
    done
    echo "==> Android $abi native archives ready at $out/lib"
}

TARGETS="${1:-all}"
case "$TARGETS" in
    arm64-v8a)
        build_abi arm64-v8a aarch64-linux-android aarch64-linux-android armv8-a+crypto
        ;;
    x86_64)
        build_abi x86_64 x86_64-linux-android x86_64-linux-android westmere
        ;;
    all)
        # Sequential — each build uses its own build-android-<abi>/
        # directory but shares the libsodium source tree; configure
        # writes a config.cache that we deliberately avoid by giving
        # each build its own out-of-tree dir.
        build_abi arm64-v8a aarch64-linux-android aarch64-linux-android armv8-a+crypto
        build_abi x86_64 x86_64-linux-android x86_64-linux-android westmere
        ;;
    *)
        echo "Unknown target: $TARGETS" >&2
        echo "Usage: $0 [all|arm64-v8a|x86_64]" >&2
        exit 1
        ;;
esac

echo
echo "==> Android native artefacts ready under $OUT_ROOT/"
ls -1 "$OUT_ROOT"
