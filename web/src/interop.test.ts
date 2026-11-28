// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// The web SDK against the Go SDK (🎯T73.9): the TypeScript client, on
// the C core compiled to WebAssembly, pairs with a Go pairing responder
// and then reconnects to a Go backend through a pigeon relay, both in
// cmd/pigeon-web-fixture. Node has no WebTransport, so the client's
// carrier is the fixture's TCP bridge, which puts every stream and
// datagram on a real WebTransport session to the relay.

import { after, before, describe, it } from "node:test";
import assert from "node:assert/strict";

import { Identity, PigeonError, Status } from "./core.js";
import { connect, pair } from "./relay.js";
import type { Dialer, PigeonBidiStream, PigeonTransport } from "./transport.js";
import { tcpBridgeDialer } from "./test-helpers/tcpTransport.js";
import { WebFixture } from "./test-helpers/WebFixture.js";

const enc = new TextEncoder();
const dec = new TextDecoder();
const DATAGRAMS = new Map([["dg", 7n]]);
const ROUTE = "web-test";

/** A carrier wrapper that plays a hostile relay on peer-opened streams. */
function hostile(dial: Dialer): Dialer {
  return async (url) => {
    const t = await dial(url);
    // Inject one stream that never completes its first frame, ahead of
    // the real ones; then strip close records (a 17-byte frame whose
    // first byte is the close type) from every real peer-opened stream,
    // so a clean end becomes a bare FIN.
    const stalled: PigeonBidiStream = {
      readable: new ReadableStream<Uint8Array>({ start: (c) => c.enqueue(Uint8Array.of(0, 0)) }),
      writable: new WritableStream<Uint8Array>(),
    };
    const inner = t.incomingBidirectionalStreams.getReader();
    let injected = false;
    const incoming = new ReadableStream<PigeonBidiStream>({
      async pull(c) {
        if (!injected) {
          injected = true;
          c.enqueue(stalled);
          return;
        }
        const r = await inner.read();
        if (r.done) c.close();
        else c.enqueue({ readable: stripCloseRecords(r.value.readable), writable: r.value.writable });
      },
    });
    const wrapped: PigeonTransport = {
      ready: t.ready,
      closed: t.closed,
      createBidirectionalStream: () => t.createBidirectionalStream(),
      incomingBidirectionalStreams: incoming,
      datagrams: t.datagrams,
      close: (info) => t.close(info),
    };
    return wrapped;
  };
}

function stripCloseRecords(src: ReadableStream<Uint8Array>): ReadableStream<Uint8Array> {
  const reader = src.getReader();
  let buf = new Uint8Array(0);
  return new ReadableStream<Uint8Array>({
    async pull(c) {
      for (;;) {
        if (buf.length >= 4) {
          const len = new DataView(buf.buffer, buf.byteOffset).getUint32(0, false);
          if (buf.length >= 4 + len) {
            const f = buf.slice(0, 4 + len);
            buf = buf.slice(4 + len);
            const isClose = len === 17 && f[4] === 0x02;
            if (!isClose) {
              c.enqueue(f);
              return;
            }
            continue;
          }
        }
        const r = await reader.read().catch(() => null);
        if (!r) { c.error(new Error("reset")); return; }
        if (r.done) { c.close(); return; }
        const next = new Uint8Array(buf.length + r.value.length);
        next.set(buf);
        next.set(r.value, buf.length);
        buf = next;
      }
    },
  });
}

async function datagramRoundTrip(d: { send(p: Uint8Array): void; recv(): Promise<{ payload: Uint8Array }> }): Promise<string> {
  const got = d.recv();
  for (let i = 0; i < 25; i++) {
    d.send(enc.encode("dg-ping"));
    const r = await Promise.race([got, new Promise<null>((res) => setTimeout(() => res(null), 200))]);
    if (r) return dec.decode(r.payload);
  }
  throw new Error("no datagram reply");
}

describe("web SDK interop with the Go SDK", { timeout: 120_000 }, () => {
  let fixture: WebFixture;
  let dial: Dialer;
  let backendID: string;

  before(async () => {
    fixture = WebFixture.start();
    dial = tcpBridgeDialer(await fixture.expect("BRIDGE", 120_000));
    backendID = await fixture.expect("BACKEND");
  });

  after(() => fixture?.stop());

  let identityBlob: Uint8Array;
  let record: Uint8Array;

  it("pairs as the initiator with a Go pairing responder", async () => {
    const token = await fixture.expect("TOKEN");
    const identity = await Identity.generate();
    const ceremony = await pair({ token, identity, dial });
    assert.match(ceremony.code, /^\d{6}$/);
    assert.equal(await fixture.expect("CODE"), ceremony.code, "both sides show the same code");
    fixture.send(`CODE=${ceremony.code}`);
    record = await ceremony.confirm();
    assert.ok(record.length >= 124 && record.length <= 379, `record length ${record.length}`);
    assert.deepEqual(Array.from(record.subarray(0, 4)), [0x50, 0x47, 0x52, 0x02], "PGR v2");
    identityBlob = identity.export();
    identity.dispose();
    await fixture.expect("READY");
  });

  it("reconnects to the Go backend and exchanges stream messages and datagrams", async () => {
    // A fresh identity object from the stored blob: the record and the
    // identity both survive a restart as opaque bytes.
    const identity = await Identity.load(identityBlob);
    const session = await connect({ identity, record, route: ROUTE, datagrams: DATAGRAMS, dial });
    assert.equal(session.peerID, backendID, "peer ID is InstanceID of the backend's static key");

    const chat = await session.openStream("chat");
    await chat.send(enc.encode("ping"));
    assert.equal(dec.decode((await chat.recv())!), "echo: ping");

    assert.equal(await datagramRoundTrip(session.datagram("dg")), "dg-pong");

    await chat.closeWrite();
    assert.equal(await chat.recv(), null, "the backend's verified close record is a clean end");

    const notify = await session.acceptStream("notify");
    assert.equal(dec.decode((await notify.recv())!), "bye 1");
    assert.equal(await notify.recv(), null);

    await fixture.expect("SESSION 1 OK");
    await session.close();
    assert.equal(await session.ended, "closed");
    identity.dispose();
  });

  it("survives a stalled peer stream and reports a stripped close record as truncation", async () => {
    const identity = await Identity.load(identityBlob);
    const session = await connect({ identity, record, route: ROUTE, datagrams: DATAGRAMS, dial: hostile(dial) });

    const chat = await session.openStream("chat");
    await chat.send(enc.encode("again"));
    assert.equal(dec.decode((await chat.recv())!), "echo: again");
    await chat.closeWrite();
    assert.equal(await chat.recv(), null);

    // The stalled stream injected ahead of "notify" holds its own first
    // frame open; "notify" is accepted regardless, well inside the
    // first-frame deadline.
    const start = Date.now();
    const notify = await session.acceptStream("notify");
    assert.ok(Date.now() - start < 5_000, "accept was not held up by the stalled stream");
    assert.equal(dec.decode((await notify.recv())!), "bye 2");
    // The relay stripped the backend's close record on this stream: a
    // bare FIN is a truncation, never a clean end (section 11.7).
    await assert.rejects(notify.recv(), (e: unknown) => e instanceof PigeonError && e.code === Status.TRUNCATED);

    await fixture.expect("SESSION 2 OK");
    await session.close();
    identity.dispose();
  });

  it("rejects a record presented with another identity", async () => {
    const other = await Identity.generate();
    await assert.rejects(connect({ identity: other, record, dial }), (e: unknown) =>
      e instanceof PigeonError && e.code === Status.MALFORMED);
    other.dispose();
  });

  it("the fixture saw both sessions and passes", async () => {
    fixture.send("DONE");
    await fixture.expect("PASS");
    assert.equal(await fixture.wait(), 0);
  });
});
