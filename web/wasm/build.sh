#!/usr/bin/env bash
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
#
# Builds the web SDK's WebAssembly core (🎯T73.9): dist/pigeon.c plus the
# vendored libsodium, compiled with a pinned emscripten.
#
#   web/wasm/build.sh <out-dir>
#
# Writes <out-dir>/pigeon_core.{mjs,wasm} (shipped) and
# <out-dir>/pigeon_vectors.{mjs,wasm} (test only: PIGEON_NOISE_TEST_HOOKS).
# `make wasm` passes web/src/wasm; `make wasm-check` passes a temp dir
# and diffs. Environment (set by the Makefile):
#
#   EMSCRIPTEN_VERSION  pinned emscripten release, e.g. 7.0.1
#   EMSDK_DIR           emsdk checkout (outside the repo)
#   WASM_BUILD_DIR      scratch build directory (outside the repo)
set -euo pipefail

out="${1:?usage: build.sh <out-dir>}"
: "${EMSCRIPTEN_VERSION:?}"
: "${EMSDK_DIR:?}"
: "${WASM_BUILD_DIR:?}"

repo="$(cd "$(dirname "$0")/../.." && pwd)"
sodium_src="$repo/c/vendor/github.com/jedisct1/libsodium"

# --- emscripten, pinned ---------------------------------------------------
if [[ ! -x "$EMSDK_DIR/emsdk" ]]; then
    git clone --quiet https://github.com/emscripten-core/emsdk.git "$EMSDK_DIR"
fi
if [[ ! -x "$EMSDK_DIR/upstream/emscripten/emcc" ]] ||
   ! grep -q "\"$EMSCRIPTEN_VERSION\"" "$EMSDK_DIR/upstream/emscripten/emscripten-version.txt" 2>/dev/null; then
    git -C "$EMSDK_DIR" fetch --quiet --tags
    git -C "$EMSDK_DIR" checkout --quiet "$EMSCRIPTEN_VERSION"
    "$EMSDK_DIR/emsdk" install "$EMSCRIPTEN_VERSION"
    "$EMSDK_DIR/emsdk" activate "$EMSCRIPTEN_VERSION"
fi
# shellcheck disable=SC1091
source "$EMSDK_DIR/emsdk_env.sh" >/dev/null 2>&1
emcc_version="$(emcc --version | head -n 1)"
if [[ "$emcc_version" != *" $EMSCRIPTEN_VERSION ("* ]]; then
    echo "build.sh: emcc is '$emcc_version', want $EMSCRIPTEN_VERSION" >&2
    exit 1
fi

# --- libsodium, from the vendored submodule's committed tree --------------
# git archive gives the pinned commit's files byte for byte, independent
# of any in-tree native build of the submodule.
sodium_commit="$(git -C "$sodium_src" rev-parse HEAD)"
sodium_dir="$WASM_BUILD_DIR/libsodium-$sodium_commit-emcc-$EMSCRIPTEN_VERSION"
if [[ ! -f "$sodium_dir/install/lib/libsodium.a" ]]; then
    rm -rf "$sodium_dir"
    mkdir -p "$sodium_dir/src" "$sodium_dir/obj"
    git -C "$sodium_src" archive --format=tar "$sodium_commit" | tar -x -C "$sodium_dir/src"
    (
        cd "$sodium_dir/obj"
        emconfigure ../src/configure --disable-shared --enable-static \
            --prefix="$sodium_dir/install" --without-pthreads \
            --disable-ssp --disable-asm --disable-pie \
            CFLAGS="-Oz -DNDEBUG -ffile-prefix-map=$sodium_dir/src=libsodium" \
            > ../configure.log 2>&1
        emmake make -j8 install > ../make.log 2>&1
    ) || { echo "build.sh: libsodium build failed; see $sodium_dir/*.log" >&2; exit 1; }
fi

# --- the core ---------------------------------------------------------------
# Core functions TypeScript calls directly; the pw_* / pv_* shims are
# EMSCRIPTEN_KEEPALIVE.
core_exports="_malloc,_free"
for f in \
    pigeon_pairing_token_relay_url pigeon_pairing_token_relay_instance_id pigeon_pairing_token_free \
    pigeon_pairing_write_message1 pigeon_pairing_read_message2 pigeon_pairing_send_verdict \
    pigeon_pairing_read_verdict pigeon_pairing_close pigeon_pairing_await_close pigeon_pairing_free \
    pigeon_session_close pigeon_session_await_close pigeon_session_aborted pigeon_session_free \
    pigeon_session_peer_instance_id pigeon_session_set_max_datagram_payload \
    pigeon_stream_name pigeon_stream_send pigeon_stream_close_write pigeon_stream_reset \
    pigeon_stream_free; do
    core_exports="$core_exports,_$f"
done

link_flags=(
    -Oz -DNDEBUG -DPIGEON_CRYPTO_LIBSODIUM
    "-ffile-prefix-map=$repo=."
    -I"$repo/dist" -I"$sodium_dir/install/include"
    -sMODULARIZE=1 -sEXPORT_ES6=1
    -sENVIRONMENT=web,worker,node
    -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=262144
    -sFILESYSTEM=0 -sDYNAMIC_EXECUTION=0 -sASSERTIONS=0
    -sNODEJS_CATCH_EXIT=0 -sNODEJS_CATCH_REJECTION=0
    -sEXPORTED_RUNTIME_METHODS=HEAPU8,HEAPU32,UTF8ToString,stringToUTF8,lengthBytesUTF8
    --no-entry
)

mkdir -p "$out"
emcc "${link_flags[@]}" -sEXPORT_NAME=createPigeonCore \
    -sEXPORTED_FUNCTIONS="$core_exports" \
    "$repo/web/wasm/pigeon_wasm.c" "$sodium_dir/install/lib/libsodium.a" \
    -o "$out/pigeon_core.mjs"
emcc "${link_flags[@]}" -sEXPORT_NAME=createPigeonVectors \
    -sEXPORTED_FUNCTIONS=_malloc,_free \
    "$repo/web/wasm/pigeon_vectors.c" "$sodium_dir/install/lib/libsodium.a" \
    -o "$out/pigeon_vectors.mjs"

node "$repo/web/wasm/manifest.mjs" write "$out" "$EMSCRIPTEN_VERSION" "$sodium_commit"
