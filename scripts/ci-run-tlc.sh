#!/usr/bin/env bash
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
bash "$root/scripts/formal-fetch-tla2tools.sh"
cd "$root/formal"
log="$(mktemp)"
: >"$log"
for mod in PairingCeremony SessionMachine PathSwitch; do ./tlc "$mod" >>"$log" 2>&1; done
completed="$(grep -c "Model checking completed. No error has been found" "$log" || true)"
rm -f "$log"
if [ "$completed" != "3" ]; then echo "error: expected 3 TLC completions, got $completed" >&2; exit 1; fi
