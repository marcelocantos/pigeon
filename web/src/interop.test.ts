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

/** What a QUIC peer's stream allowance sees of the streams the carrier delivers. */
interface SlotStats {
  /** Streams delivered whose readable has been neither read to its end nor cancelled. */
  outstanding: number;
  /** The most that were ever outstanding at once. */
  max: number;
}

/**
 * A carrier wrapper that models the peer's allowance of incoming streams
 * (100 in QUIC): a stream's slot returns only when its readable is read to
 * the end or cancelled, so a stream the application finishes with but
 * neither reads to the end nor cancels stays outstanding.
 */
function countingSlots(dial: Dialer, stats: SlotStats): Dialer {
  return async (url) => {
    const t = await dial(url);
    const inner = t.incomingBidirectionalStreams.getReader();
    const incoming = new ReadableStream<PigeonBidiStream>({
      async pull(c) {
        const r = await inner.read();
        if (r.done) {
          c.close();
          return;
        }
        stats.outstanding++;
        stats.max = Math.max(stats.max, stats.outstanding);
        let returned = false;
        const giveBack = () => {
          if (!returned) {
            returned = true;
            stats.outstanding--;
          }
        };
        const src = r.value.readable.getReader();
        const readable = new ReadableStream<Uint8Array>({
          async pull(rc) {
            const x = await src.read();
            if (x.done) {
              giveBack();
              rc.close();
            } else {
              rc.enqueue(x.value);
            }
          },
          cancel(reason) {
            giveBack();
            return src.cancel(reason);
          },
        }, { highWaterMark: 0 }); // read only on demand, as a slot's credit requires
        c.enqueue({ readable, writable: r.value.writable });
      },
    });
    return {
      ready: t.ready,
      closed: t.closed,
      createBidirectionalStream: () => t.createBidirectionalStream(),
      incomingBidirectionalStreams: incoming,
      datagrams: t.datagrams,
      close: (info) => t.close(info),
    };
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

// --- A hostile relay that puts a length over 1 MiB on the wire (section 4) ---

const OVERSIZE = Uint8Array.of(0x00, 0x10, 0x00, 0x01); // L = 1 MiB + 1
const ABORT = 1;

/** Passes the first n frames of src, then a length over 1 MiB in place of the next. */
function oversizeAfter(src: ReadableStream<Uint8Array>, n: number): ReadableStream<Uint8Array> {
  const reader = src.getReader();
  let buf = new Uint8Array(0);
  let passed = 0;
  return new ReadableStream<Uint8Array>({
    async pull(c) {
      for (;;) {
        if (passed >= n) {
          c.enqueue(OVERSIZE);
          c.close();
          return;
        }
        if (buf.length >= 4) {
          const len = new DataView(buf.buffer, buf.byteOffset).getUint32(0, false);
          if (buf.length >= 4 + len) {
            c.enqueue(buf.slice(0, 4 + len));
            buf = buf.slice(4 + len);
            passed++;
            return;
          }
        }
        const r = await reader.read().catch(() => null);
        if (!r || r.done) { c.close(); return; }
        const next = new Uint8Array(buf.length + r.value.length);
        next.set(buf);
        next.set(r.value, buf.length);
        buf = next;
      }
    },
  });
}

/** A stream that yields what src does until fire(), then a length over 1 MiB. */
function fireable(src: ReadableStream<Uint8Array>): { stream: ReadableStream<Uint8Array>; fire(): void } {
  const reader = src.getReader();
  let fire!: () => void;
  const fired = new Promise<"fire">((res) => { fire = () => res("fire"); });
  const stream = new ReadableStream<Uint8Array>({
    async pull(c) {
      const r = await Promise.race([reader.read().catch(() => null), fired]);
      if (r === "fire") { c.enqueue(OVERSIZE); return; }
      if (!r || r.done) c.close();
      else c.enqueue(r.value);
    },
  });
  return { stream, fire };
}

interface OversizeHostile {
  dial: Dialer;
  /** The application error code the carrier was closed with, once closed. */
  closeCode(): number | null;
  /** A new peer stream whose first frame has a length over 1 MiB. */
  injectStream(): void;
  /** The primary stream's next frame has a length over 1 MiB. */
  injectPrimary(): void;
}

/**
 * tailAfter: peer-opened streams end with a length over 1 MiB after that
 * many frames (their open frame and "bye n"), in place of the close record.
 */
function oversizeHostile(dial: Dialer, tailAfter?: number): OversizeHostile {
  let code: number | null = null;
  let injectStream = () => {};
  let injectPrimary = () => {};
  const wrapped: Dialer = async (url) => {
    const t = await dial(url);
    const inner = t.incomingBidirectionalStreams.getReader();
    let ctl!: ReadableStreamDefaultController<PigeonBidiStream>;
    const incoming = new ReadableStream<PigeonBidiStream>({
      start(c) { ctl = c; },
      async pull(c) {
        const r = await inner.read();
        if (r.done) { c.close(); return; }
        const readable = tailAfter === undefined ? r.value.readable : oversizeAfter(r.value.readable, tailAfter);
        c.enqueue({ readable, writable: r.value.writable });
      },
    });
    injectStream = () => ctl.enqueue({
      readable: new ReadableStream<Uint8Array>({ start: (c) => c.enqueue(OVERSIZE) }),
      writable: new WritableStream<Uint8Array>(),
    });
    let primary = true;
    const out: PigeonTransport = {
      ready: t.ready,
      closed: t.closed,
      createBidirectionalStream: async () => {
        const b = await t.createBidirectionalStream();
        if (!primary) return b;
        primary = false;
        const f = fireable(b.readable);
        injectPrimary = f.fire;
        return { readable: f.stream, writable: b.writable };
      },
      incomingBidirectionalStreams: incoming,
      datagrams: t.datagrams,
      close: (info) => { code = info?.closeCode ?? 0; return t.close(info); },
    };
    return out;
  };
  return { dial: wrapped, closeCode: () => code, injectStream: () => injectStream(), injectPrimary: () => injectPrimary() };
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

  // 🎯T97.11 L1: a length over 1 MiB aborts the session with application
  // error 0x1, whichever stream carries it. Each case runs one full
  // session first (the fixture backend expects the usual dance), then the
  // hostile relay puts the length on the wire.
  async function danceThrough(session: Awaited<ReturnType<typeof connect>>, n: number): Promise<{ recv(): Promise<Uint8Array | null> }> {
    const chat = await session.openStream("chat");
    await chat.send(enc.encode("hi"));
    assert.equal(dec.decode((await chat.recv())!), "echo: hi");
    await chat.closeWrite();
    assert.equal(await chat.recv(), null);
    const notify = await session.acceptStream("notify");
    assert.equal(dec.decode((await notify.recv())!), `bye ${n}`);
    return notify;
  }

  it("aborts the session on a length over 1 MiB on an established stream", async () => {
    const identity = await Identity.load(identityBlob);
    const h = oversizeHostile(dial, 2);
    const session = await connect({ identity, record, route: ROUTE, datagrams: DATAGRAMS, dial: h.dial });
    // The relay replaced the close record of every peer-opened stream.
    const notify = await danceThrough(session, 3);
    await assert.rejects(notify.recv(), (e: unknown) => e instanceof PigeonError && e.code === Status.PROTOCOL);
    assert.equal(await session.ended, "aborted");
    assert.equal(h.closeCode(), ABORT, "the connection closed with application error 0x1");
    identity.dispose();
  });

  it("aborts the session on a length over 1 MiB in a peer stream's first frame", async () => {
    const identity = await Identity.load(identityBlob);
    const h = oversizeHostile(dial);
    const session = await connect({ identity, record, route: ROUTE, datagrams: DATAGRAMS, dial: h.dial });
    const notify = await danceThrough(session, 4);
    assert.equal(await notify.recv(), null);
    h.injectStream();
    assert.equal(await session.ended, "aborted");
    assert.equal(h.closeCode(), ABORT, "the connection closed with application error 0x1");
    identity.dispose();
  });

  it("aborts the session on a length over 1 MiB on the primary stream", async () => {
    const identity = await Identity.load(identityBlob);
    const h = oversizeHostile(dial);
    const session = await connect({ identity, record, route: ROUTE, datagrams: DATAGRAMS, dial: h.dial });
    const notify = await danceThrough(session, 5);
    assert.equal(await notify.recv(), null);
    h.injectPrimary();
    assert.equal(await session.ended, "aborted");
    assert.equal(h.closeCode(), ABORT, "the connection closed with application error 0x1");
    identity.dispose();
  });

  it("runs more request/response streams than a QUIC peer allows open, closing each", async () => {
    // 🎯T97.12. The Go backend replies on each "rpc" stream and closes it
    // without reading the web client's end; the web client reads the reply
    // and closes. Neither side may run out of stream slots at the 100th.
    const identity = await Identity.load(identityBlob);
    const slots: SlotStats = { outstanding: 0, max: 0 };
    const session = await connect({ identity, record, route: ROUTE, datagrams: DATAGRAMS, dial: countingSlots(dial, slots) });
    // The fixture's backend serves every session's "chat" and "notify"
    // first.
    const chat = await session.openStream("chat");
    await chat.send(enc.encode("hi"));
    assert.equal(dec.decode((await chat.recv())!), "echo: hi");
    await chat.closeWrite();
    assert.equal(await chat.recv(), null);
    const notify = await session.acceptStream("notify");
    assert.equal(dec.decode((await notify.recv())!), "bye 3");
    assert.equal(await notify.recv(), null);
    await fixture.expect("SESSION 3 OK");
    const ROUNDS = 250;
    for (let i = 0; i < ROUNDS; i++) {
      const rpc = await session.openStream("rpc");
      await rpc.send(enc.encode(`req ${i}`));
      await rpc.closeWrite();
      assert.equal(dec.decode((await rpc.recv())!), `rpc: req ${i}`);
      assert.equal(await rpc.recv(), null, "the backend's close record ends the stream");
      await rpc.close();
    }
    // A stream the client abandons after the reply, never reading its end.
    for (let i = 0; i < ROUNDS; i++) {
      const rpc = await session.openStream("rpc");
      await rpc.send(enc.encode(`abandon ${i}`));
      assert.equal(dec.decode((await rpc.recv())!), `rpc: abandon ${i}`);
      await rpc.close();
      await assert.rejects(rpc.recv(), (e: unknown) => e instanceof PigeonError && e.code === Status.STATE);
    }
    // Streams the backend opens and the client abandons after one message,
    // never reading to the end: the client stops reading them, so their
    // slots return and the backend can open the 250th.
    for (let i = 0; i < ROUNDS; i++) {
      const rpc = await session.openStream("rpc");
      await rpc.send(enc.encode("tick"));
      const tick = await Promise.race([
        session.acceptStream("tick"),
        new Promise<never>((_, reject) => setTimeout(() => reject(new Error(`no tick stream ${i}`)), 10_000)),
      ]);
      assert.equal(dec.decode((await tick.recv())!), "tick");
      await tick.close();
      assert.equal(dec.decode((await rpc.recv())!), "rpc: tick");
      await rpc.close();
    }
    // 250 streams were abandoned, and the allowance was never near used up.
    assert.ok(slots.max <= 10, `${slots.max} of the carrier's incoming streams were outstanding at once`);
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
