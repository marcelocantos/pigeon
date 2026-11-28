// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// The C core's Noise_IKpsk2_25519_ChaChaPoly_SHA256, compiled to
// WebAssembly, reproduces the published vectors in
// c/test/noise_vectors.txt (the file c/test/test_noise.c replays
// natively). pigeon_vectors.wasm is the same dist/pigeon.c built with
// PIGEON_NOISE_TEST_HOOKS, which fixes the ephemeral keys; the shipped
// pigeon_core.wasm does not have that hook.

import { describe, it } from "node:test";
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import path from "node:path";

import createPigeonVectors from "./wasm/pigeon_vectors.mjs";

const VECTORS = path.resolve(import.meta.dirname, "../../c/test/noise_vectors.txt");
const PROTOCOL = "Noise_IKpsk2_25519_ChaChaPoly_SHA256";

/* eslint-disable @typescript-eslint/naming-convention */
interface VectorsModule {
  HEAPU8: Uint8Array;
  _malloc(n: number): number;
  _free(p: number): void;
  _pv_new(is: number, rs: number, ie: number, re: number, pro: number, proLen: number): number;
  _pv_resp_public(v: number): number;
  _pv_message1(v: number, p: number, n: number, out: number, cap: number): number;
  _pv_message2(v: number, psk: number, p: number, n: number, out: number, cap: number): number;
  _pv_finish(v: number, hash: number): number;
  _pv_transport(v: number, fromInit: number, p: number, n: number, out: number, cap: number): number;
  _pv_free(v: number): void;
}
/* eslint-enable @typescript-eslint/naming-convention */

type Vector = Map<string, string>;

function parseVectors(text: string): Vector[] {
  const out: Vector[] = [];
  let cur: Vector = new Map();
  for (const raw of text.split("\n")) {
    const line = raw.trim();
    if (line.startsWith("#")) continue;
    if (line === "") {
      if (cur.size) out.push(cur);
      cur = new Map();
      continue;
    }
    const eq = line.indexOf("=");
    cur.set(line.slice(0, eq), line.slice(eq + 1));
  }
  if (cur.size) out.push(cur);
  return out;
}

const hex = (s: string) => Uint8Array.from(s.match(/../g) ?? [], (b) => parseInt(b, 16));
const toHex = (b: Uint8Array) => Array.from(b, (x) => x.toString(16).padStart(2, "0")).join("");

const MSG_CAP = 65535;

describe("Noise vectors through the WASM core", async () => {
  const m = (await createPigeonVectors({
    getRandomValue: () => globalThis.crypto.getRandomValues(new Uint32Array(1))[0] >>> 0,
  })) as VectorsModule;
  const vectors = parseVectors(readFileSync(VECTORS, "utf8"));

  it("loads the published vectors", () => {
    assert.equal(vectors.length, 5, "cacophony + four flynn/noise vectors");
    for (const v of vectors) assert.equal(v.get("handshake"), PROTOCOL);
  });

  const put = (b: Uint8Array): number => {
    const p = m._malloc(Math.max(b.length, 1));
    m.HEAPU8.set(b, p);
    return p;
  };

  vectors.forEach((v, i) => {
    it(`vector ${i + 1} (${i === 0 ? "cacophony" : "flynn"}) replays byte for byte`, () => {
      const ptrs: number[] = [];
      const alloc = (b: Uint8Array) => { const p = put(b); ptrs.push(p); return p; };
      const prologue = hex(v.get("prologue") ?? "");
      const vec = m._pv_new(
        alloc(hex(v.get("init_static")!)), alloc(hex(v.get("resp_static")!)),
        alloc(hex(v.get("gen_init_ephemeral")!)), alloc(hex(v.get("gen_resp_ephemeral")!)),
        alloc(prologue), prologue.length);
      assert.ok(vec, "pv_new");
      const out = m._malloc(MSG_CAP);
      try {
        if (v.has("init_remote_static")) {
          assert.equal(toHex(m.HEAPU8.slice(m._pv_resp_public(vec), m._pv_resp_public(vec) + 32)),
            v.get("init_remote_static"));
        }
        let n = 0;
        for (let k = 0; v.has(`msg_${k}_payload`); k++) {
          const payload = hex(v.get(`msg_${k}_payload`)!);
          const pp = alloc(payload);
          if (k === 0) n = m._pv_message1(vec, pp, payload.length, out, MSG_CAP);
          else if (k === 1) n = m._pv_message2(vec, alloc(hex(v.get("preshared_key")!)), pp, payload.length, out, MSG_CAP);
          else n = m._pv_transport(vec, k % 2 === 0 ? 1 : 0, pp, payload.length, out, MSG_CAP);
          assert.ok(n >= 0, `msg_${k}: step ${n}`);
          assert.equal(toHex(m.HEAPU8.slice(out, out + n)), v.get(`msg_${k}_ciphertext`), `msg_${k} ciphertext`);
          if (k === 1) {
            const h = m._malloc(32);
            ptrs.push(h);
            assert.equal(m._pv_finish(vec, h), 0, "split");
            if (v.has("handshake_hash")) {
              assert.equal(toHex(m.HEAPU8.slice(h, h + 32)), v.get("handshake_hash"), "handshake hash");
            }
          }
        }
      } finally {
        m._free(out);
        for (const p of ptrs) m._free(p);
        m._pv_free(vec);
      }
    });
  });
});
