// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// The committed WebAssembly core (web/src/wasm, built by `make wasm`)
// and its binding.

import { describe, it } from "node:test";
import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { readFileSync } from "node:fs";
import path from "node:path";

import { CoreConn, CoreToken, Identity, loadCore, PigeonError, Status } from "./core.js";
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

// 🎯T97.11 L3, section 7: the transport's discard_datagrams hook drops the
// datagrams queued before key confirmation and nothing that arrives after
// it. The web SDK only initiates, so the core never calls the hook on this
// transport; it is implemented (and driven here through the vtable) so a
// responder driver on it is correct.
describe("datagrams before key confirmation", () => {
  it("are dropped by the transport's discard hook, later ones are kept", async () => {
    const m = await loadCore();
    const conn = new CoreConn(m);
    try {
      for (let i = 0; i < 5; i++) assert.ok(conn.pushDatagram(Uint8Array.of(i)));
      assert.equal(conn.datagramsQueued, 5);
      conn.discardDatagrams();
      assert.equal(conn.datagramsQueued, 0, "the early datagrams are dropped");
      assert.ok(conn.pushDatagram(Uint8Array.of(9)));
      assert.equal(conn.datagramsQueued, 1, "one that arrives afterwards is kept");
    } finally {
      conn.free();
    }
  });
});

// A failed _malloc returns 0, which is a live address in WASM memory.
// Nothing may be written there: a secret copied to address 0 stays at
// the start of the shared module, because pw_wipe_free ignores 0.
// (Grok SDK review 2026-12, M3.)
describe("allocation failure", () => {
  it("writes no secret into WASM memory and fails with an error", async () => {
    const m = await loadCore();
    const id = await Identity.generate();
    const blob = id.export();
    const text = "pigeon-token-text-that-must-not-land-at-address-zero";
    const window = Math.max(blob.length, text.length + 1);
    const before = m.HEAPU8.slice(0, window);
    const malloc = m._malloc;
    const failures: string[] = [];
    m._malloc = () => 0;
    try {
      for (const [what, call] of [
        ["Identity.load", () => Identity.load(blob)],
        ["CoreToken.decode", async () => CoreToken.decode(m, text)],
        ["Identity.export", async () => id.export()],
      ] as const) {
        try {
          await call();
          failures.push(`${what} succeeded with no memory`);
        } catch (e) {
          if (!(e instanceof PigeonError)) failures.push(`${what} threw ${String(e)}, want a PigeonError`);
        }
      }
    } finally {
      m._malloc = malloc;
    }
    const after = m.HEAPU8.slice(0, window);
    m.HEAPU8.set(before, 0);
    assert.deepEqual(failures, []);
    assert.deepEqual(after, before, "the start of WASM memory changed during failed allocations");
    // The module still works afterwards.
    const again = await Identity.load(blob);
    assert.deepEqual(again.export(), blob);
  });
});
