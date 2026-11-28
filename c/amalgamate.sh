#!/bin/sh
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
#
# Amalgamate the pigeon C library into a single pigeon.h / pigeon.c pair.
# Usage: ./c/amalgamate.sh [outdir]

set -e

OUTDIR="${1:-dist}"
SRCDIR="$(cd "$(dirname "$0")" && pwd)"

mkdir -p "$OUTDIR"

# --- pigeon.h ---
# Inline the generated header into pigeon.h, replacing the #include directive.
# Extract generated header content (strip guards, duplicate system includes,
# copyright, and blank lines at boundaries).
cat "$SRCDIR/include/pigeon/pairingceremony_gen.h" \
    | sed '/#ifndef PIGEON_PAIRINGCEREMONY_GEN_H/d' \
    | sed '/#define PIGEON_PAIRINGCEREMONY_GEN_H/d' \
    | sed '/#endif.*PIGEON_PAIRINGCEREMONY_GEN_H/d' \
    | sed '/#include <stdbool.h>/d' \
    | sed '/#include <stdint.h>/d' \
    | sed '/^\/\/ Copyright/d' \
    | sed '/^\/\/ SPDX/d' \
    | sed '/^\/\/ Code generated/d' \
    | awk 'NF{p=1} p' \
    > "$OUTDIR/.gen_fragment.h"

# Replace the #include directive with the fragment content, then clean up
# the stale comment above it.
sed '/#include "pairingceremony_gen.h"/r '"$OUTDIR/.gen_fragment.h" \
    "$SRCDIR/include/pigeon/pigeon.h" \
    | sed '/#include "pairingceremony_gen.h"/d' \
    | sed '/^\/\/ Include the generated protocol header\.$/d' \
    > "$OUTDIR/pigeon.h"

# Inline the protogen-generated wire_gen.h declarations (one-shot byte
# formats: stream_header, datagram_plaintext, relay_greeting). The
# extern "C" guard pair is dropped; the surrounding pigeon.h is
# already inside its own.
cat "$SRCDIR/include/pigeon/wire_gen.h" \
    | sed '/#ifndef PIGEON_WIRE_GEN_H/d' \
    | sed '/#define PIGEON_WIRE_GEN_H/d' \
    | sed '/#endif.*PIGEON_WIRE_GEN_H/d' \
    | sed '/#include <stdbool.h>/d' \
    | sed '/#include <stddef.h>/d' \
    | sed '/#include <stdint.h>/d' \
    | awk '/^#ifdef __cplusplus$/{skip=1} skip{if (/^#endif$/) skip=0; next} 1' \
    | sed '/^\/\/ Copyright/d' \
    | sed '/^\/\/ SPDX/d' \
    | sed '/^\/\/ Code generated/d' \
    | awk 'NF{p=1} p' \
    > "$OUTDIR/.wire_fragment.h"
# Splice into pigeon.h: replace the `#include "wire_gen.h"` line.
TMP_H="$OUTDIR/.pigeon_h.tmp"
sed '/#include "wire_gen.h"/r '"$OUTDIR/.wire_fragment.h" \
    "$OUTDIR/pigeon.h" \
    | sed '/#include "wire_gen.h"/d' \
    | sed '/^\/\/ Include the protogen-generated wire-format helpers .*/,/^\/\/ protocol\/wireformats\.yaml\./d' \
    > "$TMP_H"
mv "$TMP_H" "$OUTDIR/pigeon.h"
rm -f "$OUTDIR/.wire_fragment.h"

# Append session_gen.h (post-T39 SessionMachine declarations) and the
# activation driver header. Both protogen-generated headers can coexist
# in one TU now that PIGEON_<protocol>_<KIND>_<NAME> per-protocol
# prefixes resolve the namespace collision (T32.1).
#
# These are appended OUTSIDE pigeon.h's PIGEON_H header guard, so wrap
# them in their own guard to keep re-inclusion (e.g. from loopback.h
# re-including pigeon.h) idempotent.
{
    echo ""
    echo "#ifndef PIGEON_H_AMALGAMATED_EXTRAS"
    echo "#define PIGEON_H_AMALGAMATED_EXTRAS"
    echo ""
    echo "// --- SessionMachine declarations (from session_gen.h) ---"
    echo ""
    sed -e '/#ifndef PIGEON_SESSION_GEN_H/d' \
        -e '/#define PIGEON_SESSION_GEN_H/d' \
        -e '/#endif.*PIGEON_SESSION_GEN_H/d' \
        -e '/#include <stdbool.h>/d' \
        -e '/#include <stdint.h>/d' \
        -e '/^\/\/ Copyright/d' \
        -e '/^\/\/ SPDX/d' \
        -e '/^\/\/ Code generated/d' \
        "$SRCDIR/include/pigeon/session_gen.h"
    echo ""
    echo "// --- Activation handshake driver (from activation.h) ---"
    echo ""
    sed -e '/#ifndef PIGEON_ACTIVATION_H/d' \
        -e '/#define PIGEON_ACTIVATION_H/d' \
        -e '/#endif.*PIGEON_ACTIVATION_H/d' \
        -e '/#include <stdbool.h>/d' \
        -e '/#include <stddef.h>/d' \
        -e '/#include <stdint.h>/d' \
        -e '/#include "pigeon.h"/d' \
        -e '/#include "session_gen.h"/d' \
        -e '/^\/\/ Copyright/d' \
        -e '/^\/\/ SPDX/d' \
        "$SRCDIR/include/pigeon/activation.h"
    echo ""
    echo "// --- Noise_IKpsk2 handshake (from noise.h) ---"
    echo ""
    sed -e '/^\/\/ Copyright/d' \
        -e '/^\/\/ SPDX/d' \
        "$SRCDIR/include/pigeon/noise.h"
    echo ""
    echo "// --- Protocol v2 pairing (from pairing.h) ---"
    echo ""
    sed -e '/^\/\/ Copyright/d' \
        -e '/^\/\/ SPDX/d' \
        -e '/#include "pigeon.h"/d' \
        -e '/#include "noise.h"/d' \
        "$SRCDIR/include/pigeon/pairing.h"
    echo ""
    echo "#endif // PIGEON_H_AMALGAMATED_EXTRAS"
} >> "$OUTDIR/pigeon.h"

# Also emit dist/loopback.h alongside dist/pigeon.h so language wrappers
# (cwire, SwiftPM CPigeon, JNI shim) can pull in the in-process test
# harness via a single extra include.
sed -e '/^\/\/ Copyright/d' \
    -e '/^\/\/ SPDX/d' \
    -e 's:#include "pigeon.h":#include "pigeon.h":' \
    "$SRCDIR/include/pigeon/loopback.h" \
    > "$OUTDIR/loopback.h"

cp "$SRCDIR/include/pigeon/pairing_driver_fsm.h" "$OUTDIR/pairing_driver_fsm.h"

rm -f "$OUTDIR/.gen_fragment.h"

# --- pigeon.c ---
{
    cat <<'HEADER'
// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Pigeon C client library — amalgamated source.
// Compile with -DPIGEON_CRYPTO_LIBSODIUM and link -lsodium.

#include "pigeon.h"
#include <string.h>
HEADER

    # Generated state machine implementations (strip includes + copyright).
    echo ""
    echo "// --- Generated pairing-ceremony state machine ---"
    echo ""
    sed -e '/^#include/d' \
        -e '/^\/\/ Copyright/d' \
        -e '/^\/\/ SPDX/d' \
        -e '/^\/\/ Code generated/d' \
        "$SRCDIR/src/pairingceremony_gen.c"

    echo ""
    echo "// --- Generated session state machine ---"
    echo ""
    sed -e '/^#include/d' \
        -e '/^\/\/ Copyright/d' \
        -e '/^\/\/ SPDX/d' \
        -e '/^\/\/ Code generated/d' \
        "$SRCDIR/src/session_gen.c"

    echo ""
    echo "// --- Activation handshake driver ---"
    echo ""
    sed -e '/^#include/d' \
        -e '/^\/\/ Copyright/d' \
        -e '/^\/\/ SPDX/d' \
        "$SRCDIR/src/activation.c"

    # Protocol v1 internals (raw-key AEAD and the legacy context) that
    # the not-yet-migrated v1 code still uses. Internal: pigeon.c only,
    # never pigeon.h (🎯T73 decision 7).
    echo ""
    echo "// --- Protocol v1 internals (from v1_internal.h) ---"
    echo ""
    sed -e '/^\/\/ Copyright/d' \
        -e '/^\/\/ SPDX/d' \
        "$SRCDIR/src/v1_internal.h"

    # Crypto implementation (strip includes + copyright, keep #if guards).
    echo ""
    echo "// --- Crypto ---"
    echo ""
    sed -e '/^#include "pigeon\/pigeon.h"/d' \
        -e '/^#include "v1_internal.h"/d' \
        -e '/^#include <string.h>/d' \
        -e '/^\/\/ Copyright/d' \
        -e '/^\/\/ SPDX/d' \
        "$SRCDIR/src/crypto.c"

    # Noise_IKpsk2 handshake (🎯T73.2). Its internal header (record-layer
    # accessor and test hooks) goes into pigeon.c, not pigeon.h.
    echo ""
    echo "// --- Noise handshake internals (from noise_internal.h) ---"
    echo ""
    sed -e '/^\/\/ Copyright/d' \
        -e '/^\/\/ SPDX/d' \
        "$SRCDIR/src/noise_internal.h"
    echo ""
    echo "// --- Noise handshake ---"
    echo ""
    sed -e '/^#include "pigeon\/noise.h"/d' \
        -e '/^#include "noise_internal.h"/d' \
        -e '/^\/\/ Copyright/d' \
        -e '/^\/\/ SPDX/d' \
        "$SRCDIR/src/noise.c"

    # v2 record layer and session object (🎯T73.3). Their internal
    # headers go into pigeon.c, not pigeon.h.
    echo ""
    echo "// --- Record layer internals (from record_internal.h) ---"
    echo ""
    sed -e '/^\/\/ Copyright/d' \
        -e '/^\/\/ SPDX/d' \
        "$SRCDIR/src/record_internal.h"
    echo ""
    echo "// --- Record layer ---"
    echo ""
    sed -e '/^#include "/d' \
        -e '/^\/\/ Copyright/d' \
        -e '/^\/\/ SPDX/d' \
        "$SRCDIR/src/record.c"
    echo ""
    echo "// --- Session internals (from session_internal.h) ---"
    echo ""
    sed -e '/^\/\/ Copyright/d' \
        -e '/^\/\/ SPDX/d' \
        "$SRCDIR/src/session_internal.h"
    echo ""
    echo "// --- Session ---"
    echo ""
    sed -e '/^#include "/d' \
        -e '/^\/\/ Copyright/d' \
        -e '/^\/\/ SPDX/d' \
        "$SRCDIR/src/session.c"

    # Wire-format (one-shot) generated implementation. Must appear
    # before pigeon.c (which calls into pigeon_wire_*).
    echo ""
    echo "// --- Generated one-shot wire formats ---"
    echo ""
    sed -e '/^#include/d' \
        -e '/^\/\/ Copyright/d' \
        -e '/^\/\/ SPDX/d' \
        -e '/^\/\/ Code generated/d' \
        "$SRCDIR/src/wire_gen.c"

    # Protocol v1 legacy context and datagram framing.
    echo ""
    echo "// --- Protocol v1 legacy context ---"
    echo ""
    sed -e '/^#include/d' \
        -e '/^\/\/ Copyright/d' \
        -e '/^\/\/ SPDX/d' \
        "$SRCDIR/src/v1.c"

    # Conn/framing implementation (strip includes + copyright).
    echo ""
    echo "// --- Connection and framing ---"
    echo ""
    sed -e '/^#include/d' \
        -e '/^\/\/ Copyright/d' \
        -e '/^\/\/ SPDX/d' \
        "$SRCDIR/src/pigeon.c"

    # Pairing driver FSM stepping (🎯T60.4) before wire driver.
    echo ""
    echo "// --- Pairing driver FSM (generated-machine stepping) ---"
    echo ""
    sed -e '/^#include/d' \
        -e '/^\/\/ Copyright/d' \
        -e '/^\/\/ SPDX/d' \
        "$SRCDIR/src/pairing_driver_fsm.c"


    # Pairing ceremony wire driver (strip includes + copyright).
    echo ""
    echo "// --- Pairing ceremony driver ---"
    echo ""
    sed -e '/^#include/d' \
        -e '/^\/\/ Copyright/d' \
        -e '/^\/\/ SPDX/d' \
        "$SRCDIR/src/pairing.c"

    # Multi-client Listener (T32.2). Pull in after activation +
    # session_gen so the activation driver and the SessionMachine
    # state constants are visible at this point in the TU.
    echo ""
    echo "// --- Multi-client listener ---"
    echo ""
    sed -e '/^#include/d' \
        -e '/^\/\/ Copyright/d' \
        -e '/^\/\/ SPDX/d' \
        "$SRCDIR/src/listener.c"

    # Loopback transport (rewrite the header include from
    # "pigeon/loopback.h" to "loopback.h" so dist/loopback.h resolves
    # via the consumer's -I flag, strip system + copyright lines).
    echo ""
    echo "// --- In-process loopback transport ---"
    echo ""
    sed -e 's:#include "pigeon/loopback.h":#include "loopback.h":' \
        -e '/^#include "pigeon\/noise.h"/d' \
        -e '/^#include <stdlib.h>/d' \
        -e '/^#include <string.h>/d' \
        -e '/^\/\/ Copyright/d' \
        -e '/^\/\/ SPDX/d' \
        "$SRCDIR/src/loopback.c"

} > "$OUTDIR/pigeon.c"

echo "wrote $OUTDIR/pigeon.h"
echo "wrote $OUTDIR/pigeon.c"
