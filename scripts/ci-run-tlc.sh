#!/usr/bin/env bash
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
cd "$root/formal"
log="$(mktemp)"
: >"$log"
for mod in PairingCeremony SessionEnrollment SessionMachine PathSwitch; do ./tlc "$mod" >>"$log" 2>&1; done
completed="$(grep -c "Model checking completed. No error has been found" "$log" || true)"
rm -f "$log"
if [ "$completed" != "4" ]; then echo "error: expected 4 TLC completions, got $completed" >&2; exit 1; fi
