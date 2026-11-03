#!/usr/bin/env bash
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
# Fail if protogen/amalgamate outputs differ from committed tree (ENT-001 ratchet).
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
cd "$root"
make amalgamate
if ! git diff --exit-code; then
  echo "error: generated files are out of date. Run 'make amalgamate' and commit the result." >&2
  git diff --stat >&2
  exit 1
fi
