// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Identity.load copies the caller's blob with copyIn before the core sees
// it. copyIn does not check _malloc. A 0 return is a WASM address, so the
// blob is written at the start of linear memory, pw_identity_load rejects
// the null pointer, and pw_wipe_free returns without wiping it.
//
//   cd web && npx tsx --test ../docs/audit/regression-2026-12/wasm-malloc0.test.ts
//
// Fails while that residue remains. Restores the bytes and _malloc so the
// shared module is usable again after the assertion.

import { describe, it } from "node:test";
import assert from "node:assert/strict";

import { Identity, loadCore, PigeonError } from "../../../web/src/core.js";

describe("copyIn malloc failure", () => {
  it("does not leave the identity blob at WASM address 0", async () => {
    const m = await loadCore();
    const blob = new Uint8Array(36);
    blob.set([0x50, 0x47, 0x49, 0x02]);
    for (let i = 4; i < blob.length; i++) blob[i] = 0xa5;
    const before = m.HEAPU8.slice(0, blob.length);
    const malloc = m._malloc;
    m._malloc = () => 0;
    let thrown: unknown;
    try {
      await Identity.load(blob);
    } catch (e) {
      thrown = e;
    } finally {
      m._malloc = malloc;
    }
    const after = m.HEAPU8.slice(0, blob.length);
    m.HEAPU8.set(before, 0);
    assert.ok(thrown instanceof PigeonError, `load should fail, got ${String(thrown)}`);
    assert.notDeepEqual(
      after,
      blob,
      `identity blob still at WASM address 0 after a failed load: ${Buffer.from(after).toString("hex")}`,
    );
  });
});
