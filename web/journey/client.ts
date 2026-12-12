// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// The TypeScript SDK's journey client (cmd/pigeon-journey, 🎯T73.13):
// the web SDK on the C core compiled to WebAssembly, run under node.
// PIGEON_JOURNEY_DIR holds the token; the client writes "code", waits
// for "ready", and writes "result" (the contract in
// cmd/pigeon-journey/main.go).
//
// Node has no WebTransport. The carrier is the web fixture's TCP bridge
// (PIGEON_JOURNEY_BRIDGE, from `pigeon-web-fixture -bridge-to`), which
// carries every stream and datagram on a real WebTransport session to
// the relay; the bridge never sees a key.

import { existsSync, readFileSync, renameSync, writeFileSync } from "node:fs";
import path from "node:path";

import { Identity, connect, pair } from "../src/index.js";
import { tcpBridgeDialer } from "../src/test-helpers/tcpTransport.js";
import { endWithHarness } from "./harness.js";

const SDK = "typescript";
const enc = new TextEncoder();
const dec = new TextDecoder();

function env(name: string): string {
  const v = process.env[name];
  if (!v) throw new Error(`${name} is not set`);
  return v;
}

const dir = env("PIGEON_JOURNEY_DIR");
endWithHarness(dir);
const dial = tcpBridgeDialer(env("PIGEON_JOURNEY_BRIDGE"));

function writeSecret(name: string, data: string | Uint8Array): void {
  const p = path.join(dir, name);
  writeFileSync(p + ".tmp", data, { mode: 0o600 });
  renameSync(p + ".tmp", p);
}

async function waitFile(name: string, ms: number): Promise<void> {
  const p = path.join(dir, name);
  const end = Date.now() + ms;
  while (!existsSync(p)) {
    if (Date.now() > end) throw new Error(`no ${name} within ${ms} ms`);
    await new Promise((r) => setTimeout(r, 100));
  }
}

async function main(): Promise<void> {
  // Pair, store, and drop everything.
  const token = readFileSync(path.join(dir, "token"), "utf8").trim();
  let code: string;
  {
    const identity = await Identity.generate();
    const ceremony = await pair({ token, identity, dial });
    code = ceremony.code;
    writeSecret("code", code);
    const record = await ceremony.confirm();
    writeSecret("record", record);
    writeSecret("identity", identity.export());
    identity.dispose();
  }

  await waitFile("ready", 180_000);

  // Reconnect from what was stored.
  const identity = await Identity.load(new Uint8Array(readFileSync(path.join(dir, "identity"))));
  const record = new Uint8Array(readFileSync(path.join(dir, "record")));
  const session = await connect({ identity, record, datagrams: new Map([["dg", 1n]]), dial });

  const st = await session.openStream("echo");
  await st.send(enc.encode(`up from ${SDK}`));
  const reply = await st.recv();
  if (reply === null || dec.decode(reply) !== `down to ${SDK}`) {
    throw new Error(`stream reply ${reply === null ? "end" : JSON.stringify(dec.decode(reply))}`);
  }
  if ((await st.recv()) !== null) throw new Error("stream: expected the backend's close record");

  const dg = session.datagram("dg");
  let got = "";
  const first = dg.recv();
  for (let i = 0; i < 20 && got === ""; i++) {
    dg.send(enc.encode(`dg up from ${SDK}`));
    const r = await Promise.race([first, new Promise<null>((res) => setTimeout(() => res(null), 500))]);
    if (r) got = dec.decode(r.payload);
  }
  if (got !== `dg down to ${SDK}`) throw new Error(`datagram reply ${JSON.stringify(got)}`);

  await st.closeWrite();
  await session.close();
  if ((await session.ended) !== "closed") throw new Error("session did not end by this side's close");
  const line = `JOURNEY-RESULT sdk=${SDK} code=${code} peer=${session.peerID} stream=ok datagram=ok close=ok`;
  console.log(line);
  writeSecret("result", line + "\n");
  identity.dispose();
}

main().then(
  () => process.exit(0),
  (e) => {
    console.error(`ERROR ${e instanceof Error ? e.stack ?? e.message : String(e)}`);
    process.exit(1);
  },
);
