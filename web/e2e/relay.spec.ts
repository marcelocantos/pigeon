// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

import { test, expect } from "@playwright/test";
import { createServer } from "http";
import type { Server } from "http";

// Relay coordinates. When PIGEON_TOKEN is set to "__local__" (injected by
// globalSetup), tests run against a local relay started automatically.
// When a real PIGEON_TOKEN is set, tests run against the live relay.
// Tests skip if PIGEON_TOKEN is absent entirely.
const RELAY_URL = process.env.PIGEON_RELAY_URL || "https://carrier-pigeon.fly.dev";
const TOKEN = process.env.PIGEON_TOKEN || "";

// SHA-256 fingerprint (hex) of the self-signed cert, set by globalSetup for
// local relay. Empty when using the live relay (cert is publicly trusted).
const CERT_HASH = process.env.PIGEON_CERT_HASH || "";

/**
 * Start a minimal HTTP server on localhost that serves a blank page.
 * Chromium treats localhost as a secure context, so WebTransport works.
 */
function startLocalServer(): Promise<{ server: Server; port: number }> {
  return new Promise((resolve) => {
    const server = createServer((_req, res) => {
      res.writeHead(200, { "Content-Type": "text/html" });
      res.end("<html><body></body></html>");
    });
    server.listen(0, "localhost", () => {
      const addr = server.address();
      const port = typeof addr === "object" && addr ? addr.port : 0;
      resolve({ server, port });
    });
  });
}

/**
 * Browser-side relay protocol helpers, injected via new Function().
 * Mirrors the length-prefixed framing from relay.ts and the T45
 * remote-Listen L1 wire model: a single `/pigeon` endpoint whose
 * greeting (register / listen / connect) selects the role.
 *
 * Each helper returns { transport, writer, reader, state } where the
 * primary stream's reader carries a per-call `state` buffer for partial
 * frames. The bridged pair is listen ↔ connect: a backend must have a
 * parked `listen` for a `connect` to be matched and the two whole
 * connections to be bridged end-to-end. `register` only assigns/echoes
 * the instance ID and keeps the control connection alive.
 */
const RELAY_HELPERS = [
  "async function writeMessage(writer, data) {",
  "  const frame = new Uint8Array(4 + data.length);",
  "  new DataView(frame.buffer).setUint32(0, data.length, false);",
  "  frame.set(data, 4);",
  "  await writer.write(frame);",
  "}",
  "",
  "async function readExact(state, reader, n) {",
  "  const buf = new Uint8Array(n);",
  "  let offset = 0;",
  "  if (state.remainder) {",
  "    const take = Math.min(state.remainder.length, n);",
  "    buf.set(state.remainder.subarray(0, take), 0);",
  "    offset = take;",
  "    state.remainder = take < state.remainder.length",
  "      ? state.remainder.subarray(take) : null;",
  "  }",
  "  while (offset < n) {",
  "    const { value, done } = await reader.read();",
  "    if (done || !value) throw new Error('stream ended');",
  "    const take = Math.min(value.length, n - offset);",
  "    buf.set(value.subarray(0, take), offset);",
  "    offset += take;",
  "    if (take < value.length) {",
  "      state.remainder = value.subarray(take);",
  "    }",
  "  }",
  "  return buf;",
  "}",
  "",
  "async function readMessage(state, reader) {",
  "  const hdr = await readExact(state, reader, 4);",
  "  const len = new DataView(hdr.buffer, hdr.byteOffset, 4).getUint32(0, false);",
  "  return readExact(state, reader, len);",
  "}",
  "",
  "function wtOpts(certHash) {",
  "  const opts = {};",
  "  if (certHash) {",
  "    const hashBytes = new Uint8Array(certHash.match(/../g).map(h => parseInt(h, 16)));",
  "    opts.serverCertificateHashes = [{ algorithm: 'sha-256', value: hashBytes.buffer }];",
  "  }",
  "  return opts;",
  "}",
  "",
  "// Open a WebTransport session to /pigeon, send the greeting on the",
  "// primary stream, and return the live primary writer/reader.",
  "async function openPigeon(relayUrl, greeting, certHash) {",
  "  const transport = new WebTransport(relayUrl + '/pigeon', wtOpts(certHash));",
  "  await transport.ready;",
  "  const stream = await transport.createBidirectionalStream();",
  "  const writer = stream.writable.getWriter();",
  "  const reader = stream.readable.getReader();",
  "  const state = { remainder: null };",
  "  await writeMessage(writer, new TextEncoder().encode(greeting));",
  "  return { transport, writer, reader, state };",
  "}",
  "",
  "// register: open the control connection; the relay assigns the",
  "// instance ID and writes it back on the primary, followed by the",
  "// 32-byte listen capability that listens on it must present (T73.10).",
  "const LISTEN_CAPABILITY_SIZE = 32;",
  "async function registerSession(relayUrl, certHash) {",
  "  const s = await openPigeon(relayUrl, 'register', certHash);",
  "  const ack = await readMessage(s.state, s.reader);",
  "  const split = ack.length - LISTEN_CAPABILITY_SIZE;",
  "  if (split <= 0) throw new Error('register ack lacks a listen capability');",
  "  s.instanceID = new TextDecoder().decode(ack.subarray(0, split));",
  "  s.listenCapability = ack.slice(split);",
  "  return s;",
  "}",
  "",
  "// listen: park a fresh connection as an available slot for the",
  "// instance. The relay challenges the listen (answered with the",
  "// register's capability), acks with the instance ID, then parks until",
  "// a client connects and is bridged onto this connection.",
  "async function listenSession(relayUrl, control, certHash) {",
  "  const s = await openPigeon(relayUrl, 'listen::' + control.instanceID, certHash);",
  "  await readMessage(s.state, s.reader);",
  "  await writeMessage(s.writer, control.listenCapability);",
  "  await readMessage(s.state, s.reader);",
  "  return s;",
  "}",
  "",
  "// connect: dial the backend through admission (docs/protocol-v2.md",
  "// section 5.5). The relay answers with a 32-byte challenge R; the client",
  "// sends a message 1 (a pairing-length stand-in: the instance is",
  "// relay-assigned); the relay asks the backend on its control connection",
  "// with seq || R || message 1; this test backend accepts with seq || 0x01;",
  "// the relay hands message 1 to the parked listen as its first frame and",
  "// bridges the two whole connections end-to-end.",
  "async function connectSession(relayUrl, control, backend, certHash) {",
  "  const s = await openPigeon(relayUrl, 'connect:' + control.instanceID, certHash);",
  "  const challenge = await readMessage(s.state, s.reader);",
  "  if (challenge.length !== 32) throw new Error('expected a 32-byte admission challenge');",
  "  const message1 = new Uint8Array(128).fill(0x5a);",
  "  await writeMessage(s.writer, message1);",
  "  const request = await readMessage(control.state, control.reader);",
  "  const verdict = new Uint8Array(9);",
  "  verdict.set(request.subarray(0, 8));",
  "  verdict[8] = 1;",
  "  await writeMessage(control.writer, verdict);",
  "  await readMessage(backend.state, backend.reader); // message 1",
  "  return s;",
  "}",
].join("\n");

test.describe("WebTransport relay E2E", () => {
  let server: Server;
  let pageUrl: string;

  test.beforeAll(async () => {
    const local = await startLocalServer();
    server = local.server;
    pageUrl = "http://localhost:" + local.port;
  });

  test.afterAll(async () => {
    if (server) {
      await new Promise<void>((r) => server.close(() => r()));
    }
  });

  test("register assigns a non-empty instance ID", async ({ page }) => {
    test.skip(!TOKEN, "PIGEON_TOKEN not set");
    await page.goto(pageUrl);

    const instanceID = await page.evaluate(
      async ([relayUrl, _token, helpers, certHash]: string[]) => {
        const body = [
          helpers,
          "const backend = await registerSession(relayUrl, certHash);",
          "const id = backend.instanceID;",
          "backend.transport.close();",
          "return id;",
        ].join("\n");
        const AsyncFunction = Object.getPrototypeOf(async function(){}).constructor;
        const fn = new AsyncFunction("relayUrl", "certHash", body);
        return await fn(relayUrl, certHash);
      },
      [RELAY_URL, TOKEN, RELAY_HELPERS, CERT_HASH],
    );

    expect(instanceID).toBeTruthy();
    expect(typeof instanceID).toBe("string");
    expect((instanceID as string).length).toBeGreaterThan(0);
  });

  test("bidirectional stream round-trip", async ({ page }) => {
    test.skip(!TOKEN, "PIGEON_TOKEN not set");
    await page.goto(pageUrl);

    const result = await page.evaluate(
      async ([relayUrl, _token, helpers, certHash]: string[]) => {
        const body = [
          helpers,
          "const enc = new TextEncoder();",
          "const dec = new TextDecoder();",
          "",
          "// Backend: register for an ID, then park a listen slot.",
          "const control = await registerSession(relayUrl, certHash);",
          "const backend = await listenSession(relayUrl, control, certHash);",
          "",
          "// Client: connect; the relay bridges connect <-> listen.",
          "const client = await connectSession(relayUrl, control, backend, certHash);",
          "",
          "// The bridged pipe is connect-primary <-> listen-primary.",
          "await writeMessage(client.writer, enc.encode('hello from browser'));",
          "const received = await readMessage(backend.state, backend.reader);",
          "",
          "await writeMessage(backend.writer, enc.encode('hello from backend'));",
          "const reply = await readMessage(client.state, client.reader);",
          "",
          "client.transport.close();",
          "backend.transport.close();",
          "control.transport.close();",
          "",
          "return { received: dec.decode(received), reply: dec.decode(reply) };",
        ].join("\n");
        const AsyncFunction = Object.getPrototypeOf(async function(){}).constructor;
        const fn = new AsyncFunction("relayUrl", "certHash", body);
        return await fn(relayUrl, certHash);
      },
      [RELAY_URL, TOKEN, RELAY_HELPERS, CERT_HASH],
    );

    expect(result).toHaveProperty("received", "hello from browser");
    expect(result).toHaveProperty("reply", "hello from backend");
  });

  test("datagram round-trip", async ({ page }) => {
    test.skip(!TOKEN, "PIGEON_TOKEN not set");
    await page.goto(pageUrl);

    const result = await page.evaluate(
      async ([relayUrl, _token, helpers, certHash]: string[]) => {
        const body = [
          helpers,
          "const enc = new TextEncoder();",
          "const dec = new TextDecoder();",
          "",
          "const control = await registerSession(relayUrl, certHash);",
          "const backend = await listenSession(relayUrl, control, certHash);",
          "const client = await connectSession(relayUrl, control, backend, certHash);",
          "",
          "// Datagrams flow opaquely between the bridged connections.",
          "const clientDgWriter = client.transport.datagrams.writable.getWriter();",
          "const backendDgReader = backend.transport.datagrams.readable.getReader();",
          "await clientDgWriter.write(enc.encode('dg-from-browser'));",
          "const { value: dg } = await backendDgReader.read();",
          "",
          "const backendDgWriter = backend.transport.datagrams.writable.getWriter();",
          "const clientDgReader = client.transport.datagrams.readable.getReader();",
          "await backendDgWriter.write(enc.encode('dg-from-backend'));",
          "const { value: dgReply } = await clientDgReader.read();",
          "",
          "client.transport.close();",
          "backend.transport.close();",
          "control.transport.close();",
          "",
          "return { received: dec.decode(dg), reply: dec.decode(dgReply) };",
        ].join("\n");
        const AsyncFunction = Object.getPrototypeOf(async function(){}).constructor;
        const fn = new AsyncFunction("relayUrl", "certHash", body);
        return await fn(relayUrl, certHash);
      },
      [RELAY_URL, TOKEN, RELAY_HELPERS, CERT_HASH],
    );

    expect(result).toHaveProperty("received", "dg-from-browser");
    expect(result).toHaveProperty("reply", "dg-from-backend");
  });
});
