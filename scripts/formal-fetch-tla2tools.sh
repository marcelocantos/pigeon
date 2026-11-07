#!/usr/bin/env bash
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
jar="$root/formal/tla2tools.jar"
url="https://github.com/tlaplus/tlaplus/releases/download/v1.8.0/tla2tools.jar"
want_sha="e1f11b75c4b5bc4478ba0ac5cb6ae28e40a01b0016bc33e0aa97da22dfdbcd7f"
sha256_of() { if command -v sha256sum >/dev/null; then sha256sum "$1" | awk '{print $1}'; else shasum -a 256 "$1" | awk '{print $1}'; fi; }
if [ -f "$jar" ] && [ "$(sha256_of "$jar")" = "$want_sha" ]; then exit 0; fi
tmp="$(mktemp)"
curl --fail --location --silent --show-error --proto '=https' --max-time 300 -o "$tmp" "$url"
got="$(sha256_of "$tmp")"
if [ "$got" != "$want_sha" ]; then rm -f "$tmp"; echo "error: tla2tools.jar sha256 mismatch" >&2; exit 1; fi
mv "$tmp" "$jar"
