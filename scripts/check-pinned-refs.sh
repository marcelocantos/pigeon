#!/usr/bin/env bash
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
#
# 🎯T97.6: fail if CI, release or the relay image fetch anything by a
# mutable reference. hygiene.yaml (security.immutable-refs) runs this, so
# the sdlc job fails when it does. What it checks:
#   - every workflow `uses:` names a 40-hex commit (a docker:// action
#     needs an @sha256 digest);
#   - no `@latest`, no `*-latest` runner label;
#   - toolchain versions given to setup-* actions are exact (x.y.z), not
#     a major or a range, and setup-uv and setup-flyctl name a version;
#   - every Dockerfile FROM carries an @sha256 digest.
# What it cannot see is recorded in hygiene.yaml's reason for that item.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
cd "$root"

found="$(mktemp)"
trap 'rm -f "$found"' EXIT

# Each grep collects offending lines; no match (exit 1) is the good case.
grep -nE '^[[:space:]]*(-[[:space:]]+)?uses:[[:space:]]' .github/workflows/*.yml \
    | grep -vE 'uses:[[:space:]]*[^[:space:]@]+@[0-9a-f]{40}([[:space:]]|$)' \
    | grep -vE 'uses:[[:space:]]*docker://[^[:space:]]+@sha256:[0-9a-f]{64}' >> "$found" || true

grep -nE '@latest|runs-on:[[:space:]]*[a-z0-9]+-latest|[[:space:][](macos|ubuntu|windows)-latest' \
    .github/workflows/*.yml >> "$found" || true

grep -nE '(go|node|java|python)-version:[[:space:]]*' .github/workflows/*.yml \
    | grep -vE '(go|node|java|python)-version:[[:space:]]*"?[0-9]+\.[0-9]+\.[0-9]+"?[[:space:]]*$' >> "$found" || true

# setup-uv and setup-flyctl install their tool's latest release unless
# given a version: the step's `with:` must carry an exact one.
for action in astral-sh/setup-uv superfly/flyctl-actions/setup-flyctl; do
    grep -nE "uses:[[:space:]]*$action@" .github/workflows/*.yml | while IFS=: read -r file lineno _; do
        if ! sed -n "$((lineno + 1)),$((lineno + 3))p" "$file" \
            | grep -qE '^[[:space:]]+version:[[:space:]]*"?[0-9]+\.[0-9]+\.[0-9]+"?[[:space:]]*$'; then
            echo "$file:$lineno: $action without an exact version" >> "$found"
        fi
    done || true
done

grep -nE '^FROM[[:space:]]' Dockerfile | grep -vE '@sha256:[0-9a-f]{64}' | sed 's/^/Dockerfile:/' >> "$found" || true

if [ -s "$found" ]; then
    sed 's/^/mutable reference: /' "$found" >&2
    exit 1
fi
echo "pinned references: ok"
