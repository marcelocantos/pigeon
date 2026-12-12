// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// The TypeScript SDK in the tamper harness (c/test/csdke2e, 🎯T97.4): a
// loop of tampered sessions in place of web/journey/client.ts's one echo.
// The client writes "pub" (its public key, hex), the harness mints the
// pairing records and writes "record" then "ready". For scenario i the harness
// sets the tamper relay's plan, then writes "go.<i>"; the client
// reconnects from what it stored, runs the workload of
// c/test/csdke2e/tamper_workload_test.go (two streams and two datagram
// channels each way, a barrier stream, a clean close), writes what it
// sent and what its SDK delivered to "log.<i>" (tab-separated: kind,
// channel, payload) and then "done.<i>". "quit" ends the loop. Every wait
// is bounded; the log says how each stream and the session ended.
//
// Node has no WebTransport: the carrier is the web fixture's TCP bridge
// (PIGEON_JOURNEY_BRIDGE), which carries every stream and datagram on a
// real WebTransport session to the relay.

import { existsSync, readFileSync, renameSync, writeFileSync } from "node:fs";
import path from "node:path";

import { PigeonError, Status } from "../src/core.js";
import { Identity, connect, pair } from "../src/index.js";
import { tcpBridgeDialer } from "../src/test-helpers/tcpTransport.js";
import { endWithHarness } from "./harness.js";

const MSGS = 8; // messages per stream per direction
const DGS = 48; // datagrams per channel per direction
const STREAMS = ["s1", "s2"];
const CHANNELS = ["d1", "d2"];
const DG_IDS = new Map<string, bigint>([["d1", 1n], ["d2", 2n]]);
const BARRIER = "sync";
// How long the client waits for the harness to start the next scenario or
// say "quit". The harness spends under three minutes between two.
const NEXT_SCENARIO_MS = 10 * 60_000;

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

const sleep = (ms: number) => new Promise<void>((r) => setTimeout(r, ms));

async function waitFile(name: string, ms: number): Promise<void> {
  const p = path.join(dir, name);
  const end = Date.now() + ms;
  while (!existsSync(p)) {
    if (Date.now() > end) throw new Error(`no ${name} within ${ms} ms`);
    await sleep(50);
  }
}

// within resolves with p's value, or rejects with a "timeout" marker.
const TIMEOUT = Symbol("timeout");
async function within<T>(p: Promise<T>, ms: number): Promise<T> {
  let timer: ReturnType<typeof setTimeout> | undefined;
  const t = new Promise<never>((_, rej) => {
    timer = setTimeout(() => rej(TIMEOUT), ms);
  });
  try {
    return await Promise.race([p, t]);
  } finally {
    clearTimeout(timer);
  }
}

// kind names how an error ended a stream or a connect, in the words of
// the Go harness (tamper_workload_test.go).
function kind(e: unknown): string {
  if (e === TIMEOUT) return "timeout";
  if (e instanceof PigeonError) {
    switch (e.code) {
      case Status.TRUNCATED: return "truncated";
      case Status.RESET: return "reset";
      case Status.AUTH: return "auth";
      case Status.PROTOCOL: return "protocol";
      case Status.ABORTED: return "aborted";
      case Status.SESSION_LOST: return "lost";
      case Status.HANDSHAKE: return "handshake";
      case Status.UNKNOWN_PEER: return "unknown-peer";
    }
  }
  return `other:${e instanceof Error ? e.message : String(e)}`.replace(/[\t\n]/g, " ");
}

function filler(n: number, seed: number): string {
  let s = "";
  for (let i = 0; i < n; i++) s += String.fromCharCode(97 + ((i * 7 + seed) % 26));
  return s;
}
const streamPayload = (sender: string, stream: string, j: number) =>
  `${sender}|${stream}|${j}|${filler(20 + ((j * 53) % 600), j)}`;
const dgPayload = (sender: string, ch: string, j: number) =>
  `${sender}|${ch}|${j}|${filler(20 + (j % 30) * 8, j)}`;

class Log {
  lines: string[] = [];
  add(kind: string, ch: string, payload: string): void {
    this.lines.push(`${kind}\t${ch}\t${payload}`);
  }
}

// runScenario is the initiator's side of the workload, one tampered
// session.
async function runScenario(i: number, record: Uint8Array, identity: Identity): Promise<void> {
  const lg = new Log();
  let session;
  try {
    session = await within(connect({ identity, record, datagrams: DG_IDS, dial }), 30_000);
  } catch (e) {
    lg.add("CONNECT", "", kind(e));
    writeSecret(`log.${i}`, lg.lines.join("\n") + "\n");
    writeSecret(`done.${i}`, "done\n");
    return;
  }
  lg.add("CONNECT", "", "ok");
  const me = "c";
  try {
    const streams = new Map<string, Awaited<ReturnType<typeof session.openStream>>>();
    for (const name of [...STREAMS, BARRIER]) {
      try {
        streams.set(name, await within(session.openStream(name), 5_000));
      } catch (e) {
        lg.add("END", name, `open:${kind(e)}`);
      }
    }

    // The datagram receive loops run until the session ends.
    let quiet = false;
    for (const ch of CHANNELS) {
      const dg = session.datagram(ch);
      void (async () => {
        for (;;) {
          try {
            const part = await dg.recv();
            if (!quiet) lg.add("DGRECV", ch, dec.decode(part.payload));
          } catch {
            return;
          }
        }
      })();
    }

    // B: the streams' messages, interleaved, then each stream's close.
    const sendOK = new Set(STREAMS.filter((n) => streams.has(n)));
    for (let j = 0; j < MSGS; j++) {
      for (const name of STREAMS) {
        const st = streams.get(name);
        if (!st || !sendOK.has(name)) continue;
        const pl = streamPayload(me, name, j);
        lg.add("SEND", name, pl);
        try {
          await within(st.send(enc.encode(pl)), 5_000);
        } catch (e) {
          lg.add("SENDERR", name, kind(e));
          sendOK.delete(name);
        }
      }
    }
    for (const name of STREAMS) {
      const st = streams.get(name);
      if (!st || !sendOK.has(name)) continue;
      try {
        await within(st.closeWrite(), 5_000);
        lg.add("SENDCLOSE", name, "");
      } catch (e) {
        lg.add("SENDERR", name, `close:${kind(e)}`);
      }
    }

    // C: the datagrams, paced.
    for (let j = 0; j < DGS; j++) {
      for (const ch of CHANNELS) {
        const pl = dgPayload(me, ch, j);
        lg.add("DGSEND", ch, pl);
        try {
          session.datagram(ch).send(enc.encode(pl));
        } catch (e) {
          lg.add("SENDERR", ch, `dg:${kind(e)}`);
        }
      }
      await sleep(6);
    }

    // D: every stream to its end.
    const deadline = Date.now() + 6_000;
    for (const name of STREAMS) {
      const st = streams.get(name);
      if (!st) continue;
      for (;;) {
        const left = deadline - Date.now();
        if (left <= 0) {
          lg.add("END", name, "timeout");
          break;
        }
        try {
          const b = await within(st.recv(), Math.min(left, 3_000));
          if (b === null) {
            lg.add("END", name, "eof");
            // Bytes after the close record abort the session, but only a
            // read looks: read once more.
            try {
              const more = await within(st.recv(), 300);
              if (more === null) lg.add("AFTER", name, "eof");
              else lg.add("RECV", name, dec.decode(more));
            } catch (e) {
              lg.add("AFTER", name, kind(e));
            }
            break;
          }
          lg.add("RECV", name, dec.decode(b));
        } catch (e) {
          lg.add("END", name, kind(e));
          break;
        }
      }
    }

    // E: the datagrams still in flight.
    await sleep(500);
    quiet = true;

    // The barrier: the responder says "done" once it has read everything.
    const bar = streams.get(BARRIER);
    if (bar) {
      try {
        const b = await within(bar.recv(), 6_000);
        if (b === null) lg.add("END", BARRIER, "eof");
        else lg.add("RECV", BARRIER, dec.decode(b));
      } catch (e) {
        lg.add("END", BARRIER, kind(e));
      }
    }

    // F: the session's end.
    try {
      await within(session.close(), 5_000);
    } catch {
      // the end below says how it ended
    }
    let end: string;
    try {
      const reason = await within(session.ended, 4_000);
      end = { "closed": "local-closed", "peer-closed": "peer-closed", "lost": "lost", "aborted": "aborted" }[reason] ?? reason;
    } catch {
      end = "still-open";
    }
    lg.add("SESSION", "", end);
  } finally {
    writeSecret(`log.${i}`, lg.lines.join("\n") + "\n");
    writeSecret(`done.${i}`, "done\n");
  }
}

async function main(): Promise<void> {
  // The harness mints the pairing records (the ceremony itself is run
  // against the Go and C initiators): this side makes its identity and
  // says who it is, the harness writes "record" and then "ready".
  const identity = await Identity.generate();
  writeSecret("pub", Buffer.from(identity.publicKey).toString("hex"));
  await waitFile("ready", 180_000);
  const record = new Uint8Array(readFileSync(path.join(dir, "record")));

  // The tampered sessions, one per "go.<i>".
  for (let i = 0; ; i++) {
    const end = Date.now() + NEXT_SCENARIO_MS;
    for (;;) {
      if (existsSync(path.join(dir, "quit"))) {
        identity.dispose();
        return;
      }
      if (existsSync(path.join(dir, `go.${i}`))) break;
      if (Date.now() > end) throw new Error(`no go.${i} or quit within ${NEXT_SCENARIO_MS} ms`);
      await sleep(50);
    }
    await runScenario(i, record, identity);
  }
}

main().then(
  () => process.exit(0),
  (e) => {
    console.error(`ERROR ${e instanceof Error ? e.stack ?? e.message : String(e)}`);
    process.exit(1);
  },
);
