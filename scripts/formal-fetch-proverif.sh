#!/usr/bin/env bash
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
# Build the pinned ProVerif into formal/.tools/ and print the binary's path.
# Needs an OCaml native compiler (macOS: brew install ocaml; Ubuntu:
# apt-get install ocaml-nox). No other OCaml packages are required.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
version="2.05"
url="https://bblanche.gitlabpages.inria.fr/proverif/proverif${version}.tar.gz"
want_sha="4871f53c32ab4a04669a060c4886ba5d9080496963fb980a9a62d2c429ceabc4"
dest="$root/formal/.tools/proverif-$version"
bin="$dest/proverif"

if [[ -x "$bin" ]]; then
    banner="$("$bin" -help 2>&1 || true)"
    if [[ "${banner%%$'\n'*}" == "Proverif $version."* ]]; then
        echo "$bin"
        exit 0
    fi
fi
if ! command -v ocamlopt >/dev/null 2>&1; then
    echo "error: ocamlopt not found; install OCaml (brew install ocaml, or apt-get install ocaml-nox)" >&2
    exit 1
fi

sha256_of() {
    if command -v sha256sum >/dev/null 2>&1; then sha256sum "$1" | awk '{print $1}'
    else shasum -a 256 "$1" | awk '{print $1}'; fi
}

work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
curl --fail --location --silent --show-error --proto '=https' --max-time 300 \
    -o "$work/proverif.tar.gz" "$url"
got="$(sha256_of "$work/proverif.tar.gz")"
if [[ "$got" != "$want_sha" ]]; then
    echo "error: proverif${version}.tar.gz sha256 mismatch (got $got)" >&2
    exit 1
fi
tar -xzf "$work/proverif.tar.gz" -C "$work"
(cd "$work/proverif$version" && sh ./build -nointeract >"$work/build.log" 2>&1) || {
    tail -30 "$work/build.log" >&2
    echo "error: ProVerif build failed" >&2
    exit 1
}
mkdir -p "$dest"
mv "$work/proverif$version/proverif" "$bin.tmp"
mv "$bin.tmp" "$bin"
echo "$bin"
