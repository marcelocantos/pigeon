#!/usr/bin/env bash
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
jar="$root/formal/tla2tools.jar"
# v1.7.4 is a final release whose asset has not changed since 2024-08-08.
# Do not pin a prerelease tag (v1.8.0, rolling): those assets are rebuilt
# in place and any sha256 pin on them breaks within days.
url="https://github.com/tlaplus/tlaplus/releases/download/v1.7.4/tla2tools.jar"
want_sha="936a262061c914694dfd669a543be24573c45d5aa0ff20a8b96b23d01e050e88"
sha256_of() { if command -v sha256sum >/dev/null; then sha256sum "$1" | awk '{print $1}'; else shasum -a 256 "$1" | awk '{print $1}'; fi; }
if [ -f "$jar" ] && [ "$(sha256_of "$jar")" = "$want_sha" ]; then exit 0; fi
tmp="$(mktemp)"
curl --fail --location --silent --show-error --proto '=https' --max-time 300 -o "$tmp" "$url"
got="$(sha256_of "$tmp")"
if [ "$got" != "$want_sha" ]; then rm -f "$tmp"; echo "error: tla2tools.jar sha256 mismatch" >&2; exit 1; fi
mv "$tmp" "$jar"
