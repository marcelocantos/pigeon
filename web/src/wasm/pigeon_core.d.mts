// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Type of the emscripten module factory in pigeon_core.mjs (built by
// web/wasm/build.sh). The exports are typed in core.ts.
declare function createPigeonCore(moduleArg?: Record<string, unknown>): Promise<unknown>;
export default createPigeonCore;
