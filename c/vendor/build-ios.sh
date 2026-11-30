#!/usr/bin/env bash
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
#
# Cross-compile vendored libsodium, quictls and ngtcp2 for iOS (🎯T76),
# and package them as XCFrameworks that Package.swift links on iOS.
#
# Usage:
#   ./c/vendor/build-ios.sh [iphoneos|iphonesimulator|all]
#
# Output layout:
#   c/vendor/build-ios/<sdk>/lib/{libsodium,libssl,libcrypto,libngtcp2,
#                                 libngtcp2_crypto_quictls}.a
#   c/vendor/build-ios/<sdk>/include/   (per-SDK headers)
#   c/vendor/build-ios/include/         (headers CPigeon compiles against
#                                        on iOS; identical across SDKs,
#                                        checked below)
#   c/vendor/build-ios/xcframeworks/<lib>.xcframework  (with `all`)
#
# <sdk> is iphoneos (device, arm64) or iphonesimulator (Apple-silicon
# simulator, arm64). The XCFrameworks carry one slice per SDK, so Xcode
# links the device or simulator archive as the destination requires.
#
# Requirements: Xcode (xcrun, xcodebuild), cmake, make, perl, and the
# autotools that build.sh needs.
#
# Sources are exported from the submodules' HEAD with `git archive`
# rather than configured in place: build.sh configures libsodium and
# quictls in their source trees for the host, and an out-of-tree build
# from a configured tree would pick up the host's generated headers.

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
VENDOR="$SCRIPT_DIR"
OUT_ROOT="$VENDOR/build-ios"
LIBSODIUM_SRC="$VENDOR/github.com/jedisct1/libsodium"
OPENSSL_SRC="$VENDOR/github.com/quictls/openssl"
NGTCP2_SRC="$VENDOR/github.com/ngtcp2/ngtcp2"

# Package.swift's iOS floor.
IOS_MIN="${IOS_DEPLOYMENT_TARGET:-16.0}"
LIBS="libsodium libssl libcrypto libngtcp2 libngtcp2_crypto_quictls"

JOBS="$(sysctl -n hw.logicalcpu 2>/dev/null || echo 4)"

if [ "$(uname)" != "Darwin" ]; then
    echo "error: iOS builds need macOS and Xcode" >&2
    exit 1
fi

if [ ! -f "$LIBSODIUM_SRC/autogen.sh" ] || [ ! -f "$OPENSSL_SRC/Configure" ] || [ ! -f "$NGTCP2_SRC/CMakeLists.txt" ]; then
    git -C "$VENDOR/../.." submodule update --init \
        c/vendor/github.com/jedisct1/libsodium \
        c/vendor/github.com/quictls/openssl \
        c/vendor/github.com/ngtcp2/ngtcp2
fi
if [ ! -f "$LIBSODIUM_SRC/autogen.sh" ] || [ ! -f "$OPENSSL_SRC/Configure" ] || [ ! -f "$NGTCP2_SRC/CMakeLists.txt" ]; then
    echo "error: vendored libsodium, quictls or ngtcp2 submodule unavailable" >&2
    exit 1
fi

# export_source <git dir> <dest>: a pristine copy of the submodule's HEAD.
export_source() {
    rm -rf "$2"
    mkdir -p "$2"
    git -C "$1" archive --format=tar HEAD | tar -x -C "$2"
}

build_sdk() {
    local sdk="$1"
    # openssl_flag pins quictls's deployment target: the target's own
    # -m*-version-min=7.0.0 comes first, and the later flag wins.
    # iossimulator-arm64-xcrun is defined in quictls-ios.conf.
    local target openssl_target openssl_flag
    case "$sdk" in
        iphoneos)
            target="arm64-apple-ios$IOS_MIN"
            openssl_target=ios64-xcrun
            openssl_flag="-mios-version-min=$IOS_MIN"
            ;;
        iphonesimulator)
            target="arm64-apple-ios$IOS_MIN-simulator"
            openssl_target=iossimulator-arm64-xcrun
            openssl_flag="-mios-simulator-version-min=$IOS_MIN"
            ;;
        *)
            echo "error: unknown SDK $sdk" >&2
            exit 1
            ;;
    esac
    local sysroot cc
    sysroot="$(xcrun --sdk "$sdk" --show-sdk-path)"
    cc="$(xcrun --sdk "$sdk" --find clang)"
    local out="$OUT_ROOT/$sdk"
    local work="$OUT_ROOT/work-$sdk"
    rm -rf "$out" "$work"
    mkdir -p "$out/lib" "$out/include" "$work"
    local cflags="-target $target -isysroot $sysroot -Os -fPIC -fno-common"

    echo
    echo "==> Building libsodium for $sdk ($target)..."
    export_source "$LIBSODIUM_SRC" "$work/libsodium"
    (
        cd "$work/libsodium"
        [ -x ./configure ] || ./autogen.sh -s
        CC="$cc" CFLAGS="$cflags" LDFLAGS="-target $target -isysroot $sysroot" \
            ./configure --host=aarch64-apple-darwin --prefix="$out" \
            --disable-shared --enable-static --disable-debug-checks \
            --with-pic
        make -j"$JOBS"
        make install
    )

    echo
    echo "==> Building quictls for $sdk ($openssl_target)..."
    export_source "$OPENSSL_SRC" "$work/quictls"
    (
        cd "$work/quictls"
        # The xcrun targets set CC to `xcrun -sdk <sdk> cc`.
        ./Configure --config="$VENDOR/quictls-ios.conf" "$openssl_target" \
            --prefix="$out" --openssldir="$out/etc/ssl" \
            no-shared no-tests enable-quic \
            "$openssl_flag" -fPIC
        make -j"$JOBS" build_libs
        make install_dev
    )

    echo
    echo "==> Building ngtcp2 for $sdk..."
    cmake -S "$NGTCP2_SRC" -B "$work/ngtcp2" \
        -DCMAKE_SYSTEM_NAME=iOS \
        -DCMAKE_OSX_SYSROOT="$sdk" \
        -DCMAKE_OSX_ARCHITECTURES=arm64 \
        -DCMAKE_OSX_DEPLOYMENT_TARGET="$IOS_MIN" \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$out" \
        -DENABLE_SHARED_LIB=OFF -DENABLE_STATIC_LIB=ON \
        -DENABLE_OPENSSL=ON -DOPENSSL_ROOT_DIR="$out" \
        -DOPENSSL_INCLUDE_DIR="$out/include" \
        -DOPENSSL_SSL_LIBRARY="$out/lib/libssl.a" \
        -DOPENSSL_CRYPTO_LIBRARY="$out/lib/libcrypto.a" \
        -DENABLE_LIB_ONLY=ON -DENABLE_GNUTLS=OFF \
        -DENABLE_BORINGSSL=OFF -DENABLE_WOLFSSL=OFF \
        -DENABLE_PICOTLS=OFF -DBUILD_TESTING=OFF
    cmake --build "$work/ngtcp2" --parallel "$JOBS"
    cmake --install "$work/ngtcp2"

    # Every archive must exist and every member must be built for this
    # SDK's platform (vtool names it: IOS or IOSSIMULATOR).
    local want_platform
    case "$sdk" in
        iphoneos) want_platform=IOS ;;
        iphonesimulator) want_platform=IOSSIMULATOR ;;
    esac
    local lib
    for lib in $LIBS; do
        local a="$out/lib/$lib.a"
        if [ ! -s "$a" ]; then
            echo "error: missing $sdk archive: $a" >&2
            exit 1
        fi
        local probe="$work/probe-$lib"
        rm -rf "$probe"
        mkdir -p "$probe"
        (cd "$probe" && ar -x "$a")
        local platforms
        platforms="$(find "$probe" -name '*.o' -exec vtool -show-build {} \; 2>/dev/null \
            | awk '$1 == "platform" { print $2 }' | sort -u | tr '\n' ' ')"
        if [ "$platforms" != "$want_platform " ]; then
            echo "error: $a members are built for [$platforms], want $want_platform" >&2
            exit 1
        fi
        rm -rf "$probe"
    done
    rm -rf "$work"
    echo "==> iOS $sdk archives ready at $out/lib"
}

package() {
    # One header tree serves both SDKs; refuse to pick one if they differ.
    if ! diff -r "$OUT_ROOT/iphoneos/include" "$OUT_ROOT/iphonesimulator/include" >/dev/null; then
        diff -r "$OUT_ROOT/iphoneos/include" "$OUT_ROOT/iphonesimulator/include" >&2 || true
        echo "error: iphoneos and iphonesimulator headers differ" >&2
        exit 1
    fi
    rm -rf "$OUT_ROOT/include" "$OUT_ROOT/xcframeworks"
    cp -R "$OUT_ROOT/iphoneos/include" "$OUT_ROOT/include"
    mkdir -p "$OUT_ROOT/xcframeworks"
    local lib
    for lib in $LIBS; do
        xcodebuild -create-xcframework \
            -library "$OUT_ROOT/iphoneos/lib/$lib.a" \
            -library "$OUT_ROOT/iphonesimulator/lib/$lib.a" \
            -output "$OUT_ROOT/xcframeworks/$lib.xcframework"
    done
    echo
    echo "==> iOS XCFrameworks ready under $OUT_ROOT/xcframeworks/"
    ls -1 "$OUT_ROOT/xcframeworks"
}

TARGETS="${1:-all}"
case "$TARGETS" in
    iphoneos|iphonesimulator)
        build_sdk "$TARGETS"
        ;;
    all)
        build_sdk iphoneos
        build_sdk iphonesimulator
        package
        ;;
    *)
        echo "Unknown target: $TARGETS" >&2
        echo "Usage: $0 [all|iphoneos|iphonesimulator]" >&2
        exit 1
        ;;
esac
