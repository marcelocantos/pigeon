#!/usr/bin/env bash
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
#
# Build vendored C dependencies: libsodium, OpenSSL 3.5 (LTS), and ngtcp2
# (with its ossl crypto backend). Every source is checked against its pin
# in c/vendor/pins.txt first (c/vendor/pins.sh).
# Outputs static libraries under c/vendor/build/.
#
# Usage:
#   ./c/vendor/build.sh           # build all
#   ./c/vendor/build.sh libsodium # build only libsodium
#   ./c/vendor/build.sh openssl   # build only openssl
#   ./c/vendor/build.sh ngtcp2    # build only ngtcp2 (requires openssl done)
#
# Artifacts:
#   c/vendor/build/lib/libsodium.a
#   c/vendor/build/lib/libssl.a
#   c/vendor/build/lib/libcrypto.a
#   c/vendor/build/lib/libngtcp2.a
#   c/vendor/build/lib/libngtcp2_crypto_ossl.a
#   c/vendor/build/include/  (merged headers)
#
# Requirements: cmake, make, perl (for openssl Configure), autoconf +
# automake + libtool (for libsodium ./autogen.sh).

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
# shellcheck source=c/vendor/pins.sh
source "$SCRIPT_DIR/pins.sh"

VENDOR="$SCRIPT_DIR"
BUILD="$VENDOR/build"

JOBS="$(sysctl -n hw.logicalcpu 2>/dev/null || nproc 2>/dev/null || echo 4)"

mkdir -p "$BUILD/lib" "$BUILD/include"

build_libsodium() {
    echo "==> Building libsodium..."
    local src
    src="$(pinned_source libsodium)"
    cd "$src"
    if [ ! -x ./configure ]; then
        ./autogen.sh -s
    fi
    # MACOSX_DEPLOYMENT_TARGET keeps the static lib link-compatible with
    # consumers that target older macOS (Package.swift declares macOS 13);
    # without it libsodium inherits the host SDK version (currently 26.0)
    # and clang emits noisy "built for newer macOS version" warnings.
    local extra_env=()
    if [ "$(uname)" = "Darwin" ]; then
        extra_env+=(MACOSX_DEPLOYMENT_TARGET=13.0)
    fi
    env "${extra_env[@]}" ./configure \
        --prefix="$BUILD" \
        --disable-shared \
        --enable-static \
        --disable-debug-checks \
        --with-pic
    env "${extra_env[@]}" make -j"$JOBS"
    make install
    echo "==> libsodium built."
}

build_openssl() {
    echo "==> Building OpenSSL..."
    local src
    src="$(pinned_source openssl)"
    cd "$src"
    # Configure for the current host, static libs only.
    ./Configure \
        --prefix="$BUILD" \
        --openssldir="$BUILD/etc/ssl" \
        --libdir=lib \
        no-shared \
        no-tests \
        -fPIC
    make -j"$JOBS" build_libs
    make install_dev   # installs headers + static libs to $BUILD
    echo "==> OpenSSL built."
}

build_ngtcp2() {
    echo "==> Building ngtcp2..."
    local src
    src="$(pinned_source ngtcp2)"
    local bdir="$BUILD/ngtcp2-build"
    # Always configure from nothing. A CMake cache left by a build against
    # another TLS library keeps that library's feature checks, and ngtcp2
    # then compiles the old backend against the new headers (seen moving
    # from quictls to OpenSSL 3.5). The old backend's library goes too, so
    # nothing can link it by accident.
    rm -rf "$bdir"
    rm -f "$BUILD/lib/libngtcp2_crypto_quictls.a" "$BUILD/lib/pkgconfig/libngtcp2_crypto_quictls.pc"
    mkdir -p "$bdir"
    cd "$bdir"
    cmake "$src" \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_INSTALL_PREFIX="$BUILD" \
        -DENABLE_SHARED_LIB=OFF \
        -DENABLE_STATIC_LIB=ON \
        -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
        -DENABLE_OPENSSL=ON \
        -DOPENSSL_ROOT_DIR="$BUILD" \
        -DOPENSSL_INCLUDE_DIR="$BUILD/include" \
        -DOPENSSL_CRYPTO_LIBRARY="$BUILD/lib/libcrypto.a" \
        -DOPENSSL_SSL_LIBRARY="$BUILD/lib/libssl.a" \
        -DENABLE_LIB_ONLY=ON \
        -DENABLE_GNUTLS=OFF \
        -DENABLE_BORINGSSL=OFF \
        -DENABLE_WOLFSSL=OFF \
        -DENABLE_PICOTLS=OFF \
        -DBUILD_TESTING=OFF
    make
    make install
    echo "==> ngtcp2 built."
}

TARGET="${1:-all}"

case "$TARGET" in
    libsodium)
        build_libsodium
        ;;
    openssl)
        build_openssl
        ;;
    ngtcp2)
        build_ngtcp2
        ;;
    all)
        build_libsodium
        build_openssl
        build_ngtcp2
        ;;
    *)
        echo "Unknown target: $TARGET" >&2
        echo "Usage: $0 [all|libsodium|openssl|ngtcp2]" >&2
        exit 1
        ;;
esac

echo ""
echo "==> Vendored libraries ready in $BUILD"
echo "    Libs:    $(ls "$BUILD/lib/"*.a 2>/dev/null | tr '\n' ' ')"
