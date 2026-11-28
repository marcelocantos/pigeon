// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// The committed WebAssembly core (web/src/wasm, built by `make wasm`)
// and its binding.

import { describe, it } from "node:test";
import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { readFileSync } from "node:fs";
import path from "node:path";

import { Identity, PigeonError, Status } from "./core.js";
import { Datagram, MAX_DATAGRAM_QUEUE, pair } from "./relay.js";

const REPO = path.resolve(import.meta.dirname, "../..");
const WASM_DIR = path.join(REPO, "web/src/wasm");
const sha256 = (f: string) => createHash("sha256").update(readFileSync(f)).digest("hex");

describe("committed WASM artifacts", () => {
  // Drift test without emscripten: the artifacts were built from exactly
  // the C core and shim now in the tree. `make wasm-check` rebuilds them
  // with the pinned emscripten and diffs byte for byte.
  const manifest = JSON.parse(readFileSync(path.join(WASM_DIR, "manifest.json"), "utf8")) as {
    emscripten: string;
    libsodium: string;
    inputs: Record<string, string>;
    artifacts: Record<string, string>;
  };

  it("were built from the current C core and shim (else run `make wasm`)", () => {
    for (const [file, want] of Object.entries(manifest.inputs)) {
      assert.equal(sha256(path.join(REPO, file)), want, `${file} changed since the WASM build`);
    }
  });

  it("are the files the build wrote", () => {
    for (const [file, want] of Object.entries(manifest.artifacts)) {
      assert.equal(sha256(path.join(WASM_DIR, file)), want, `${file} differs from its build`);
    }
  });

  it("record the pinned toolchain the Makefile names", () => {
    const makefile = readFileSync(path.join(REPO, "Makefile"), "utf8");
    const pinned = makefile.match(/^EMSCRIPTEN_VERSION\s*=\s*(\S+)/m)?.[1];
    assert.equal(manifest.emscripten, pinned);
    assert.match(manifest.libsodium, /^[0-9a-f]{40}$/);
  });
});

describe("Identity", () => {
  it("derives the instance ID from the public key (protocol-v2 section 3)", async () => {
    const id = await Identity.generate();
    const pub = id.publicKey;
    assert.equal(pub.length, 32);
    const want = createHash("sha256").update(pub).digest().subarray(0, 16).toString("base64url");
    assert.equal(id.instanceID, want);
    id.dispose();
  });

  it("round-trips through its opaque blob", async () => {
    const a = await Identity.generate();
    const blob = a.export();
    assert.equal(blob.length, 36);
    const b = await Identity.load(blob);
    assert.deepEqual(b.publicKey, a.publicKey);
    assert.equal(b.instanceID, a.instanceID);
    a.dispose();
    b.dispose();
  });

  it("refuses a malformed blob", async () => {
    const blob = (await Identity.generate()).export();
    blob[3] = 0x01;
    await assert.rejects(Identity.load(blob), (e: unknown) => e instanceof PigeonError && e.code === Status.MALFORMED);
    await assert.rejects(Identity.load(blob.subarray(0, 35)));
  });

  it("is unusable once disposed", async () => {
    const id = await Identity.generate();
    id.dispose();
    assert.throws(() => id.publicKey, (e: unknown) => e instanceof PigeonError && e.code === Status.STATE);
  });
});

describe("pair", () => {
  it("rejects a malformed token before any network I/O", async () => {
    const identity = await Identity.generate();
    const dial = () => Promise.reject(new Error("dialled"));
    await assert.rejects(pair({ token: "not-a-token!", identity, dial }),
      (e: unknown) => e instanceof PigeonError && e.code === Status.MALFORMED);
    identity.dispose();
  });
});

describe("Datagram queue", () => {
  it("is bounded: parts beyond MAX_DATAGRAM_QUEUE are dropped and counted", () => {
    const fakeSession = { isEnded: false } as never;
    const d = new Datagram(fakeSession, "dg", 7n);
    for (let i = 0; i < MAX_DATAGRAM_QUEUE + 10; i++) {
      d.deliver({ msgID: 0, index: 0, total: 1, payload: Uint8Array.of(i) });
    }
    assert.equal(d.dropped, 10);
  });
});
