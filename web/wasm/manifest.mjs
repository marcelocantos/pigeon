// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// The build manifest of the web SDK's WebAssembly core (🎯T73.9).
//
//   node web/wasm/manifest.mjs write <out-dir> <emscripten-version> <libsodium-commit>
//
// Records the sha256 of every input the build reads from this repo and
// of every artifact it wrote, so web/src/wasm.test.ts can tell, without
// emscripten, when the committed artifacts no longer match the C core.

import { createHash } from "node:crypto";
import { readFileSync, writeFileSync } from "node:fs";
import path from "node:path";

const repo = path.resolve(import.meta.dirname, "../..");

// Repo-relative inputs. dist/pigeon.c includes the three dist headers.
export const INPUTS = [
  "dist/pigeon.c",
  "dist/pigeon.h",
  "dist/loopback.h",
  "dist/pairing_driver_fsm.h",
  "web/wasm/pigeon_wasm.c",
  "web/wasm/pigeon_vectors.c",
  "web/wasm/build.sh",
];

export const ARTIFACTS = [
  "pigeon_core.mjs",
  "pigeon_core.wasm",
  "pigeon_vectors.mjs",
  "pigeon_vectors.wasm",
];

export function sha256(file) {
  return createHash("sha256").update(readFileSync(file)).digest("hex");
}

function write(outDir, emscripten, libsodium) {
  const manifest = {
    emscripten,
    libsodium,
    inputs: Object.fromEntries(INPUTS.map((f) => [f, sha256(path.join(repo, f))])),
    artifacts: Object.fromEntries(ARTIFACTS.map((f) => [f, sha256(path.join(outDir, f))])),
  };
  writeFileSync(path.join(outDir, "manifest.json"), JSON.stringify(manifest, null, 2) + "\n");
}

if (process.argv[1] === import.meta.filename) {
  const [cmd, outDir, emscripten, libsodium] = process.argv.slice(2);
  if (cmd !== "write" || !outDir || !emscripten || !libsodium) {
    console.error("usage: manifest.mjs write <out-dir> <emscripten-version> <libsodium-commit>");
    process.exit(2);
  }
  write(outDir, emscripten, libsodium);
}
