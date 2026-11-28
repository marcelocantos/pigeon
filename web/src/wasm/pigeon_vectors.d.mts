// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Type of the emscripten module factory in pigeon_vectors.mjs (TEST
// ONLY; built by web/wasm/build.sh). The exports are typed in
// vectors.test.ts.
declare function createPigeonVectors(moduleArg?: Record<string, unknown>): Promise<unknown>;
export default createPigeonVectors;
