// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// The pigeon v2 web client (docs/protocol-v2.md): pairing as the
// initiator (section 8) and sessions to a paired backend (sections
// 10-13), over WebTransport or any other PigeonTransport.
//
// Every handshake, key, record and replay check is the C core's, run as
// WebAssembly (core.ts). This file owns only the asynchronous half:
// dialling the relay and its greeting, reading whole frames off each
// stream before handing them to the core, writing what the core queued,
// and the stream bookkeeping an application sees (named rendezvous,
// bounded buffers, timeouts).
//
// Wire, briefly:
//   1. `${relayURL}/pigeon`, primary stream, frame "connect:<id>",
//      then the relay's admission challenge R (32 bytes, section 5.5).
//   2. The Noise_IKpsk2 handshake on the primary stream (pairing:
//      purpose "pair", psk from the token; session: purpose "session",
//      psk from the stored record), then the confirm record. Message 1's
//      payload starts with R; the relay bridges this connection to a
//      backend listen only once the backend has admitted message 1, so
//      a refused connect ends before message 2.
//   3. Each stream: a number the opener allocates, a sealed open record
//      carrying the name, data records and an authenticated close.
//   4. Datagrams: an explicit sequence checked by a 64-entry replay
//      window, with the channel ID and fragment header inside.

import {
  ADMIT_CHALLENGE_LEN,
  CoreConn,
  CoreConnect,
  CorePairing,
  CoreSession,
  CoreStream,
  CoreToken,
  Identity,
  OutKind,
  PigeonError,
  Status,
  isAbort,
  loadCore,
  recordInfo,
} from "./core.js";
import {
  type Dialer,
  FrameReader,
  type PigeonBidiStream,
  type PigeonTransport,
  frame,
  relayEndpoint,
  webTransportDialer,
  withDeadline,
} from "./transport.js";
import { encodeRelayGreetingConnect } from "./wireGen.js";

// --- Limits ----------------------------------------------------------

/** The handshake deadline, from the relay's admission challenge (section 14). */
export const HANDSHAKE_DEADLINE_MS = 10_000;
/** How long a rejecting side lingers so the peer can read the reject. */
const REJECT_LINGER_MS = 10_000;
/** How long a closing pairing waits for the peer's close record. */
const CLOSE_LINGER_MS = 10_000;
/** A peer-opened stream must complete its first frame within this. */
export const FIRST_FRAME_DEADLINE_MS = 10_000;
/** Peer-opened streams still reading their first frame, at most. */
export const MAX_PENDING_INCOMING = 16;
/** How long an un-accepted stream waits for acceptStream (Go: DefaultStreamRendezvous). */
export const STREAM_RENDEZVOUS_MS = 2_000;
/** Un-accepted streams parked per name (Go: DefaultMaxBufferedStreams). */
export const MAX_BUFFERED_PER_NAME = 1;
/** Un-accepted streams parked per session, across names. */
export const MAX_BUFFERED_STREAMS = 8;
/** Undelivered datagram parts queued per channel; newer parts are dropped. */
export const MAX_DATAGRAM_QUEUE = 64;
/** How long Session.close waits for its close record to be written. */
const CLOSE_FLUSH_MS = 2_000;
/**
 * How long Session.close then waits for the peer's close record or the
 * end of the primary stream before closing the carrier (Go: closeLinger).
 */
const SESSION_CLOSE_LINGER_MS = 1_000;
/** After the carrier closes, how long the primary stream may still report a clean close. */
const LOST_GRACE_MS = 250;

// QUIC application error codes (sections 13 and 14).
const CLOSE_CODE = 0;
const ABORT_CODE = 1;

// --- Carrier -------------------------------------------------------------

interface StreamIO {
  ready: Promise<void>;
  chain: Promise<void>;
  writer: WritableStreamDefaultWriter<Uint8Array> | null;
  reader: FrameReader | null;
  writeError: unknown;
}

/** @internal One relay connection: its streams' readers and write queues. */
export class Carrier {
  readonly wt: PigeonTransport;
  readonly conn: CoreConn;
  private ios = new Map<number, StreamIO>();
  private dgWriter: WritableStreamDefaultWriter<Uint8Array> | null = null;
  private dgChain: Promise<void> = Promise.resolve();
  closed = false;

  /** The relay's admission challenge R (section 5.5), which message 1 carries. */
  readonly challenge: Uint8Array;

  private constructor(wt: PigeonTransport, conn: CoreConn, primary: StreamIO, challenge: Uint8Array) {
    this.wt = wt;
    this.conn = conn;
    this.challenge = challenge;
    this.ios.set(conn.primaryID, primary);
  }

  /** Dials the relay, runs its greeting and reads its admission challenge (sections 4 and 5.5). */
  static async dial(dialer: Dialer, relayURL: string, instanceID: string): Promise<Carrier> {
    if (!relayURL) throw new Error("pigeon: no relay URL");
    const m = await loadCore();
    const wt = await dialer(relayEndpoint(relayURL));
    try {
      await wt.ready;
      const primary = await wt.createBidirectionalStream();
      const writer = primary.writable.getWriter();
      const reader = new FrameReader(primary.readable);
      await writer.write(frame(encodeRelayGreetingConnect(instanceID)));
      const challenge = await withDeadline(reader.read(), HANDSHAKE_DEADLINE_MS, "relay connect");
      if (challenge.kind !== "frame" || challenge.data.length !== ADMIT_CHALLENGE_LEN) {
        throw new Error("pigeon: relay sent no admission challenge");
      }
      const io: StreamIO = { ready: Promise.resolve(), chain: Promise.resolve(), writer, reader, writeError: null };
      return new Carrier(wt, new CoreConn(m), io, challenge.data);
    } catch (e) {
      try { wt.close({ closeCode: CLOSE_CODE, reason: "" }); } catch { /* ignore */ }
      throw e;
    }
  }

  /** Writes out everything the core queued, in order per stream. */
  flush(): void {
    for (const ev of this.conn.drain()) {
      switch (ev.kind) {
        case OutKind.OPEN: {
          const io: StreamIO = { ready: Promise.resolve(), chain: Promise.resolve(), writer: null, reader: null, writeError: null };
          io.ready = this.wt.createBidirectionalStream().then((b) => {
            io.writer = b.writable.getWriter();
            io.reader = new FrameReader(b.readable);
          });
          io.chain = io.ready.catch((e) => { io.writeError = e; });
          this.ios.set(ev.id, io);
          break;
        }
        case OutKind.FRAME:
          this.enqueue(ev.id, (w) => w.write(frame(ev.data)));
          break;
        case OutKind.FIN:
          this.enqueue(ev.id, (w) => w.close());
          break;
        case OutKind.RESET: {
          this.ios.get(ev.id)?.reader?.cancel();
          this.enqueue(ev.id, (w) => w.abort());
          break;
        }
        case OutKind.DATAGRAM: {
          const data = ev.data;
          this.dgChain = this.dgChain
            .then(() => {
              this.dgWriter ??= this.wt.datagrams.writable.getWriter();
              return this.dgWriter.write(data);
            })
            .catch(() => { /* datagrams are unreliable */ });
          break;
        }
      }
    }
  }

  private enqueue(id: number, op: (w: WritableStreamDefaultWriter<Uint8Array>) => Promise<void>): void {
    const io = this.ios.get(id);
    if (!io) return;
    io.chain = io.chain
      .then(() => (io.writer && !io.writeError ? op(io.writer) : undefined))
      .catch((e) => { io.writeError ??= e; });
  }

  /** Resolves once stream id's queued writes are done; throws if one failed. */
  async settled(id: number): Promise<void> {
    const io = this.ios.get(id);
    if (!io) return;
    await io.chain;
    if (io.writeError) throw new PigeonError(Status.RESET, "stream write");
  }

  /** The stream's reader, once the stream exists. */
  async reader(id: number): Promise<FrameReader | null> {
    const io = this.ios.get(id);
    if (!io) return null;
    await io.ready.catch(() => {});
    return io.reader;
  }

  bindIncoming(id: number, bidi: PigeonBidiStream, reader: FrameReader): void {
    this.ios.set(id, {
      ready: Promise.resolve(),
      chain: Promise.resolve(),
      writer: bidi.writable.getWriter(),
      reader,
      writeError: null,
    });
  }

  /**
   * Reads the next frame (or the end) of stream id into the core.
   * With a deadline, a timeout is pushed as a failed stream, so the
   * core step that follows fails instead of finding nothing.
   */
  async pull(id: number, deadlineMs?: number): Promise<void> {
    const reader = await this.reader(id);
    if (!reader) {
      this.conn.pushEnd(id, true);
      return;
    }
    let r;
    try {
      r = deadlineMs === undefined ? await reader.read() : await withDeadline(reader.read(), deadlineMs, "read");
    } catch {
      r = { kind: "reset" } as const;
    }
    if (!this.conn.ptr) return;
    try {
      switch (r.kind) {
        case "frame": this.conn.pushFrame(id, r.data); break;
        // A FIN inside a frame is a truncation too (section 11.7).
        case "fin": this.conn.pushEnd(id, false); break;
        // A length over 1 MiB aborts the session, not just this stream
        // (section 4): the core reads it and reports a protocol error.
        case "oversize": this.conn.pushOversize(id); break;
        default: this.conn.pushEnd(id, true); break;
      }
    } catch {
      // The stream already ended (an earlier timeout); the core reads that.
    }
  }

  /** Ends this side of the primary stream (FIN). */
  finPrimary(): void {
    this.enqueue(this.conn.primaryID, (w) => w.close());
  }

  /**
   * Gives stream id up: stops reading it (STOP_SENDING, so the peer's slot
   * for the stream returns even if its direction was never read to the
   * end) and releases the core's handle. The write side is left alone: a
   * close record and FIN already queued are still delivered.
   */
  release(id: number): void {
    this.ios.get(id)?.reader?.cancel();
    this.ios.delete(id);
    this.conn.release(id);
  }

  close(code: number): void {
    if (this.closed) return;
    this.closed = true;
    try { this.wt.close({ closeCode: code, reason: "" }); } catch { /* ignore */ }
  }
}

// --- Pairing (section 8), initiator -------------------------------------

/** Options for pair(). */
export interface PairArgs {
  /** The token text from the QR code (base64url-nopad). */
  token: string;
  /** This device's static key. */
  identity: Identity;
  /** The carrier; defaults to browser WebTransport. */
  dial?: Dialer;
  /** For the default dialer: pinned hashes of a self-signed relay certificate. */
  serverCertificateHashes?: WebTransportHash[];
}

/**
 * Scans a pairing token: dials the relay, runs the "pair" handshake and
 * returns once the 6-digit confirmation code exists. Show `code`; on
 * the user's yes call confirm() and store the record it returns; on no,
 * reject().
 */
export async function pair(args: PairArgs): Promise<PairingCeremony> {
  const m = await loadCore();
  const token = CoreToken.decode(m, args.token.trim());
  let carrier: Carrier | null = null;
  let p: CorePairing | null = null;
  try {
    // Before any network I/O (section 8.3).
    if (token.expired(Date.now() / 1000)) throw new PigeonError(Status.TOKEN_EXPIRED, "pairing token");
    const dial = args.dial ?? webTransportDialer({ serverCertificateHashes: args.serverCertificateHashes });
    carrier = await Carrier.dial(dial, token.relayURL, token.relayInstanceID);
    p = new CorePairing(carrier.conn, args.identity, token, carrier.challenge);
    p.writeMessage1();
    carrier.flush();
    await carrier.pull(carrier.conn.primaryID, HANDSHAKE_DEADLINE_MS);
    p.readMessage2(); // and queues the confirm record
    carrier.flush();
    return new PairingCeremony(carrier, p, token, p.code());
  } catch (e) {
    p?.free();
    token.free();
    if (carrier) {
      carrier.close(ABORT_CODE);
      carrier.conn.free();
    }
    throw e;
  }
}

/** One pairing in progress, after the handshake. */
export class PairingCeremony {
  /** The 6-digit confirmation code to show the user. */
  readonly code: string;
  private carrier: Carrier;
  private p: CorePairing;
  private token: CoreToken;
  private decided = false;
  private cancel: () => void = () => {};
  private cancelled: Promise<"cancelled">;

  /** @internal Use pair(). */
  constructor(carrier: Carrier, p: CorePairing, token: CoreToken, code: string) {
    this.carrier = carrier;
    this.p = p;
    this.token = token;
    this.code = code;
    this.cancelled = new Promise((resolve) => { this.cancel = () => resolve("cancelled"); });
  }

  /**
   * The codes match: sends accept and waits for the peer's verdict.
   * Returns the pairing record to store (an opaque blob; it holds the
   * pairing secret, so keep it where the platform protects secrets).
   * Throws a PigeonError with Status.REJECTED when the peer rejected.
   */
  async confirm(): Promise<Uint8Array> {
    const record = await this.finish(true);
    return record!;
  }

  /** The codes differ (or the user cancelled): sends reject. Nothing is stored. */
  async reject(): Promise<void> {
    await this.finish(false).catch((e) => {
      if (!(e instanceof PigeonError && e.code === Status.REJECTED)) throw e;
    });
  }

  /** Aborts the ceremony if no verdict was sent; idempotent. */
  close(): void {
    this.cancel();
    if (!this.decided) this.teardown(ABORT_CODE);
  }

  private async finish(accept: boolean): Promise<Uint8Array | null> {
    if (this.decided) throw new PigeonError(Status.STATE, "pairing verdict already sent");
    this.decided = true;
    const c = this.carrier;
    const primary = c.conn.primaryID;
    try {
      this.p.sendVerdict(accept);
      if (!accept) this.p.close(); // a reject decides the outcome now
      c.flush();
      // The verdict wait is the users' time, so an accept has no
      // deadline; close() cancels it. A reject only lingers.
      const read = c.pull(primary, accept ? undefined : REJECT_LINGER_MS);
      if ((await Promise.race([read, this.cancelled])) === "cancelled") {
        throw new PigeonError(Status.ABORTED, "pairing closed");
      }
      const peer = this.p.readVerdict();
      c.flush();
      if (accept && peer !== Status.OK && peer !== Status.REJECTED) {
        throw new PigeonError(peer, "pairing verdict");
      }
      const outcome = accept ? peer : Status.REJECTED;
      // Both verdicts are known; the close exchange is best effort. The
      // primary stream ends only after the peer's close record arrived,
      // so a verdict still in flight is not torn down (pairing.h).
      if (accept) this.p.close();
      c.flush();
      await c.pull(primary, CLOSE_LINGER_MS);
      this.p.awaitClose();
      c.finPrimary();
      c.flush();
      const record = outcome === Status.OK ? this.p.record() : null;
      await c.settled(primary).catch(() => {});
      this.teardown(CLOSE_CODE);
      if (outcome !== Status.OK) throw new PigeonError(outcome, "pairing");
      return record;
    } catch (e) {
      this.teardown(ABORT_CODE);
      throw e;
    }
  }

  private teardown(code: number): void {
    if (!this.p.ptr) return;
    this.carrier.close(code);
    this.p.free();
    this.token.free();
    this.carrier.conn.free();
  }
}

// --- Sessions (sections 10-13) ------------------------------------------

/** Options for connect(). */
export interface ConnectArgs {
  /** This device's static key: the one the record was made for. */
  identity: Identity;
  /** The stored pairing record (the blob PairingCeremony.confirm returned). */
  record: Uint8Array;
  /** Optional service route (0..128 bytes of UTF-8); travels encrypted. */
  route?: string;
  /** Overrides the record's relay URL. */
  relayURL?: string;
  /** Pre-agreed datagram channels, name to ID (ID 0 is reserved). Both peers declare the same map. */
  datagrams?: Map<string, bigint>;
  /** If set, the only stream names acceptStream will see; others are reset. */
  streams?: string[];
  /** The carrier; defaults to browser WebTransport. */
  dial?: Dialer;
  /** For the default dialer: pinned hashes of a self-signed relay certificate. */
  serverCertificateHashes?: WebTransportHash[];
}

/**
 * Connects to the paired backend named by the record and runs the
 * "session" handshake. Returns once message 2 has decrypted and the
 * confirm record is queued (section 7).
 */
export async function connect(args: ConnectArgs): Promise<Session> {
  const info = recordInfo(args.identity, args.record);
  const dial = args.dial ?? webTransportDialer({ serverCertificateHashes: args.serverCertificateHashes });
  const datagrams = args.datagrams ?? new Map<string, bigint>();
  const carrier = await Carrier.dial(dial, args.relayURL ?? info.relayURL, info.peerInstanceID);
  let hs: CoreConnect | null = null;
  try {
    hs = new CoreConnect(carrier.conn, args.identity, args.record, args.route ?? "", carrier.challenge, datagrams);
    hs.writeMessage1();
    carrier.flush();
    await carrier.pull(carrier.conn.primaryID, HANDSHAKE_DEADLINE_MS);
    const core = hs.readMessage2();
    carrier.flush(); // the confirm record
    return new Session(carrier, core, datagrams, args.streams);
  } catch (e) {
    carrier.close(ABORT_CODE);
    carrier.conn.free();
    throw e;
  } finally {
    hs?.free();
  }
}

/** Why a session ended. */
export type SessionEnd =
  /** This side called close(). */
  | "closed"
  /** The peer sent its close record (section 13). */
  | "peer-closed"
  /** The connection ended without a close record. */
  | "lost"
  /** A record failed authentication or broke the protocol (section 14). */
  | "aborted";

interface AcceptWaiter {
  resolve: (s: Stream) => void;
  reject: (e: unknown) => void;
}

interface Parked {
  stream: Stream;
  timer: ReturnType<typeof setTimeout>;
}

/** An end-to-end session with a paired backend. */
export class Session {
  /** InstanceID of the peer's authenticated static key (section 3). */
  readonly peerID: string;
  /** Resolves when the session ends, with the reason. */
  readonly ended: Promise<SessionEnd>;

  /** @internal */ readonly carrier: Carrier;
  /** @internal */ readonly core: CoreSession;
  private resolveEnded!: (r: SessionEnd) => void;
  private endReason: SessionEnd | null = null;
  private closing = false;
  private readonly primaryWatched: Promise<void>;
  private streams = new Set<Stream>();
  private waiters = new Map<string, AcceptWaiter[]>();
  private parked = new Map<string, Parked[]>();
  private parkedCount = 0;
  private pendingIncoming = 0;
  private allow: Set<string> | null;
  private datagramsByName = new Map<string, Datagram>();
  private datagramsByID = new Map<bigint, Datagram>();

  /** @internal Use connect(). */
  constructor(carrier: Carrier, core: CoreSession, datagrams: Map<string, bigint>, streams?: string[]) {
    this.carrier = carrier;
    this.core = core;
    this.peerID = core.peerInstanceID;
    this.allow = streams && streams.length > 0 ? new Set(streams) : null;
    this.ended = new Promise((resolve) => { this.resolveEnded = resolve; });
    for (const [name, id] of datagrams) {
      const d = new Datagram(this, name, id);
      this.datagramsByName.set(name, d);
      this.datagramsByID.set(id, d);
    }
    this.primaryWatched = this.watchPrimary().catch(() => {});
    void this.acceptLoop();
    void this.datagramPump();
    // The primary watcher normally reports the end; this covers a
    // carrier that closes without failing its streams' reads.
    const lost = () => setTimeout(() => this.end("lost", CLOSE_CODE), LOST_GRACE_MS);
    void carrier.wt.closed.then(lost, lost);
  }

  /** True once the session has ended for any reason. */
  get isEnded(): boolean {
    return this.endReason !== null;
  }

  /** Datagrams the core dropped (replay window, tag, plaintext, channel). */
  get datagramsDropped(): number {
    return this.core.ptr ? this.core.datagramsDropped : 0;
  }

  /** Opens a stream; the name (1..64 bytes of UTF-8, no 0x00) travels sealed. */
  async openStream(name: string): Promise<Stream> {
    this.ensureOpen();
    let core: CoreStream;
    try {
      core = this.core.open(name);
    } catch (e) {
      this.carrier.flush();
      throw e;
    }
    this.carrier.flush();
    const s = new Stream(this, core);
    this.streams.add(s);
    return s;
  }

  /**
   * Waits for the peer to open a stream with this name. One stream that
   * arrives first is parked for STREAM_RENDEZVOUS_MS.
   */
  acceptStream(name: string): Promise<Stream> {
    if (this.endReason) return Promise.reject(this.endedError());
    const q = this.parked.get(name);
    if (q && q.length > 0) {
      const p = q.shift()!;
      if (q.length === 0) this.parked.delete(name);
      this.parkedCount--;
      clearTimeout(p.timer);
      return Promise.resolve(p.stream);
    }
    return new Promise((resolve, reject) => {
      const w = this.waiters.get(name) ?? [];
      w.push({ resolve, reject });
      this.waiters.set(name, w);
    });
  }

  /** A pre-declared datagram channel. */
  datagram(name: string): Datagram {
    const d = this.datagramsByName.get(name);
    if (!d) throw new Error(`pigeon: datagram channel "${name}" not declared in connect args`);
    return d;
  }

  /** The largest datagram the carrier takes; larger sends are split. */
  setMaxDatagramPayload(max: number): void {
    this.ensureOpen();
    this.core.setMaxDatagramPayload(max);
  }

  /** Closes gracefully: a close record on the primary stream, then the connection (section 13). */
  async close(): Promise<void> {
    if (this.endReason || this.closing) return;
    this.closing = true;
    this.core.close();
    this.carrier.flush();
    const primary = this.carrier.conn.primaryID;
    await withDeadline(this.carrier.settled(primary), CLOSE_FLUSH_MS, "close").catch(() => {});
    // Closing the carrier at once can make the relay discard the close
    // record before it has read it, and the peer would see a lost
    // session: wait, bounded, for the peer's close record (a Go peer
    // answers with one) or the end of the primary stream.
    await withDeadline(this.primaryWatched, SESSION_CLOSE_LINGER_MS, "close").catch(() => {});
    this.end("closed", CLOSE_CODE);
  }

  // --- internals ---

  /** @internal */
  ensureOpen(): void {
    if (this.endReason) throw this.endedError();
  }

  /** @internal */
  endedError(): PigeonError {
    return new PigeonError(this.endReason === "aborted" ? Status.ABORTED : Status.SESSION_LOST,
      `session ${this.endReason ?? "ended"}`);
  }

  /** @internal Called for an error from the core: aborts if it was aborting. */
  fail(e: unknown): void {
    if (e instanceof PigeonError && (isAbort(e.code) || this.core.aborted)) this.end("aborted", ABORT_CODE);
  }

  /** @internal */
  forget(s: Stream): void {
    this.streams.delete(s);
  }

  private async watchPrimary(): Promise<void> {
    const primary = this.carrier.conn.primaryID;
    await this.carrier.pull(primary);
    if (this.endReason) return;
    const rv = this.core.awaitClose();
    this.carrier.flush();
    if (this.closing) return; // close() is waiting on this, and decides the end
    if (rv === Status.OK) this.end("peer-closed", CLOSE_CODE);
    else if (rv === Status.SESSION_LOST) this.end("lost", CLOSE_CODE);
    else this.end("aborted", ABORT_CODE);
  }

  private async acceptLoop(): Promise<void> {
    const incoming = this.carrier.wt.incomingBidirectionalStreams.getReader();
    for (;;) {
      let r: ReadableStreamReadResult<PigeonBidiStream>;
      try {
        r = await incoming.read();
      } catch {
        return;
      }
      if (r.done) return;
      if (this.endReason || this.pendingIncoming >= MAX_PENDING_INCOMING) {
        resetBidi(r.value);
        continue;
      }
      // Each stream reads its first frame on its own: one that never
      // completes it cannot hold up the next.
      void this.admit(r.value);
    }
  }

  private async admit(bidi: PigeonBidiStream): Promise<void> {
    this.pendingIncoming++;
    const reader = new FrameReader(bidi.readable);
    let first;
    try {
      const ended = this.ended.then(() => null);
      first = await withDeadline(Promise.race([reader.read(), ended]), FIRST_FRAME_DEADLINE_MS, "first frame");
    } catch {
      first = null;
    } finally {
      this.pendingIncoming--;
    }
    const oversize = first?.kind === "oversize";
    if (this.endReason || !first || (first.kind !== "frame" && !oversize)) {
      // Discarded without delivery and without touching the seen-number
      // state (section 11.7).
      reader.cancel();
      resetBidi(bidi);
      return;
    }
    const conn = this.carrier.conn;
    const id = conn.incoming();
    this.carrier.bindIncoming(id, bidi, reader);
    // A length over 1 MiB where the first frame should be aborts the
    // session (section 4): the core reads it in accept below.
    if (first.kind === "frame") conn.pushFrame(id, first.data);
    else conn.pushOversize(id);
    conn.queueAccept(id);
    let core: CoreStream | null;
    try {
      core = this.core.accept();
    } catch (e) {
      this.carrier.flush();
      this.fail(e);
      return;
    }
    this.carrier.flush(); // a reset for a discarded library stream
    if (!core) {
      this.carrier.release(id);
      return;
    }
    const s = new Stream(this, core);
    this.streams.add(s);
    this.deliver(s);
  }

  private deliver(s: Stream): void {
    if (this.allow && !this.allow.has(s.name)) {
      s.reset();
      return;
    }
    const w = this.waiters.get(s.name);
    if (w && w.length > 0) {
      const next = w.shift()!;
      if (w.length === 0) this.waiters.delete(s.name);
      next.resolve(s);
      return;
    }
    const q = this.parked.get(s.name) ?? [];
    if (q.length >= MAX_BUFFERED_PER_NAME || this.parkedCount >= MAX_BUFFERED_STREAMS) {
      s.reset();
      return;
    }
    const entry: Parked = {
      stream: s,
      timer: setTimeout(() => {
        const list = this.parked.get(s.name);
        const i = list ? list.indexOf(entry) : -1;
        if (i < 0) return;
        list!.splice(i, 1);
        if (list!.length === 0) this.parked.delete(s.name);
        this.parkedCount--;
        s.reset();
      }, STREAM_RENDEZVOUS_MS),
    };
    q.push(entry);
    this.parked.set(s.name, q);
    this.parkedCount++;
  }

  private async datagramPump(): Promise<void> {
    const reader = this.carrier.wt.datagrams.readable.getReader();
    for (;;) {
      let r: ReadableStreamReadResult<Uint8Array>;
      try {
        r = await reader.read();
      } catch {
        return;
      }
      if (r.done || this.endReason) return;
      if (!r.value || !this.carrier.conn.pushDatagram(r.value)) continue;
      const part = this.core.datagramRecv();
      if (!part) continue; // dropped and counted by the core
      this.datagramsByID.get(part.channelID)?.deliver({
        msgID: part.msgID,
        index: part.index,
        total: part.total,
        payload: part.payload,
      });
    }
  }

  private end(reason: SessionEnd, code: number): void {
    if (this.endReason) return;
    this.endReason = reason;
    const err = this.endedError();
    for (const list of this.waiters.values()) for (const w of list) w.reject(err);
    this.waiters.clear();
    for (const list of this.parked.values()) for (const p of list) clearTimeout(p.timer);
    this.parked.clear();
    this.parkedCount = 0;
    for (const d of this.datagramsByName.values()) d.fail(err);
    this.carrier.close(code);
    // Wipe every key: streams first, then the session, then the queues.
    for (const s of this.streams) s.release();
    this.streams.clear();
    this.core.free();
    this.carrier.conn.free();
    this.resolveEnded(reason);
  }
}

function resetBidi(bidi: PigeonBidiStream): void {
  bidi.writable.abort().catch(() => {});
  bidi.readable.cancel().catch(() => {});
}

/**
 * A reliable, ordered, message-framed stream. Each message is one sealed
 * record; the end of the peer's direction is authenticated.
 */
export class Stream {
  readonly name: string;
  private session: Session;
  private core: CoreStream;
  private recvChain: Promise<unknown> = Promise.resolve();
  /** The read side's end: null (clean close), an error, or undefined (open). */
  private readEnd: PigeonError | null | undefined = undefined;
  private writeDone = false;

  /** @internal */
  constructor(session: Session, core: CoreStream) {
    this.session = session;
    this.core = core;
    this.name = core.name;
  }

  /** Seals and sends one message (at most 1 048 559 bytes). */
  async send(msg: Uint8Array): Promise<void> {
    this.live();
    try {
      this.core.send(msg);
    } catch (e) {
      this.session.carrier.flush();
      this.session.fail(e);
      throw e;
    }
    this.session.carrier.flush();
    await this.session.carrier.settled(this.core.id);
  }

  /**
   * The next message, or null once the peer closed its direction with a
   * verified close record. A stream that ended without one throws a
   * PigeonError with Status.TRUNCATED; a reset throws Status.RESET.
   */
  recv(): Promise<Uint8Array | null> {
    const next = this.recvChain.then(() => this.recvOne());
    this.recvChain = next.catch(() => {});
    return next;
  }

  private async recvOne(): Promise<Uint8Array | null> {
    if (this.readEnd !== undefined) {
      if (this.readEnd === null) return null;
      throw this.readEnd;
    }
    this.live();
    const id = this.core.id;
    await this.session.carrier.pull(id);
    this.live();
    const r = this.core.recv();
    this.session.carrier.flush();
    if (r.kind === "data") return r.data;
    if (r.code === Status.EOF) {
      // A verified close record. The peer's direction is not over until
      // its FIN: read on, so bytes after the close record are seen (the
      // core aborts the session on them, section 11.7) and are not left
      // unread behind a cached end. An honest peer sends the FIN straight
      // after the close record.
      await this.session.carrier.pull(id);
      this.live();
      const after = this.core.recv();
      this.session.carrier.flush();
      if (after.kind === "error" && after.code === Status.EOF) {
        this.readEnd = null;
        this.maybeRelease();
        return null;
      }
      const err = new PigeonError(after.kind === "error" ? after.code : Status.PROTOCOL,
        `stream "${this.name}" recv after the close record`);
      this.session.fail(err);
      throw err;
    }
    const err = new PigeonError(r.code, `stream "${this.name}" recv`);
    if (r.code === Status.TRUNCATED || r.code === Status.RESET) {
      this.readEnd = err;
      this.maybeRelease();
    } else {
      this.session.fail(err);
    }
    throw err;
  }

  /** Ends this side: a close record, then FIN. */
  async closeWrite(): Promise<void> {
    if (this.writeDone) return;
    this.live();
    this.writeDone = true;
    const rv = this.core.closeWrite();
    this.session.carrier.flush();
    // A close record the peer's stop (STOP_SENDING) kept from being sent is
    // not a failure: the direction is over either way.
    if (rv < 0 && rv !== Status.ERR) {
      const err = new PigeonError(rv, `stream "${this.name}" close`);
      this.session.fail(err);
      throw err;
    }
    const id = this.core.id;
    await this.session.carrier.settled(id).catch(() => {});
    this.maybeRelease();
  }

  /**
   * Finishes the stream in both directions: this side's close record and
   * FIN go out if they have not, the stream stops reading (a peer still
   * sending is told to stop, and its slot for the stream returns even if
   * its direction was never read to the end), and the stream's keys and
   * handle are released at once. A recv in progress rejects; later calls
   * reject. Use closeWrite for the half-close. Safe to call more than
   * once.
   */
  async close(): Promise<void> {
    if (!this.core.ptr) return;
    let failure: unknown;
    if (!this.writeDone && !this.session.isEnded) {
      try {
        await this.closeWrite();
      } catch (e) {
        failure = e;
      }
    }
    this.readEnd ??= new PigeonError(Status.STATE, `stream "${this.name}" is closed`);
    this.writeDone = true;
    this.release();
    // A close record the peer's stop (or a lost connection) kept from being
    // sent is not a failure of close: the stream is finished either way.
    const benign = failure instanceof PigeonError && (failure.code === Status.STATE || failure.code === Status.ERR);
    if (failure !== undefined && !benign) throw failure;
  }

  /** Aborts both directions (RESET_STREAM). */
  reset(): void {
    if (!this.core.ptr) return;
    this.core.reset();
    this.session.carrier.flush();
    this.writeDone = true;
    this.readEnd ??= new PigeonError(Status.RESET, `stream "${this.name}" reset`);
    this.release();
  }

  private live(): void {
    this.session.ensureOpen();
    if (!this.core.ptr) throw new PigeonError(Status.STATE, `stream "${this.name}" is finished`);
  }

  private maybeRelease(): void {
    if (this.writeDone && this.readEnd !== undefined) this.release();
  }

  /** @internal Wipes the stream's keys; later calls fail. */
  release(): void {
    if (!this.core.ptr) return;
    const id = this.core.id;
    this.core.free();
    this.session.carrier.release(id);
    this.session.forget(this);
  }
}

/** One received datagram part. Whole messages have total 1. */
export interface DatagramPart {
  msgID: number;
  index: number;
  total: number;
  payload: Uint8Array;
}

/** A pre-declared, unreliable, unordered datagram channel. */
export class Datagram {
  readonly name: string;
  readonly id: bigint;
  /** Parts dropped here because the queue was full. */
  dropped = 0;
  private session: Session;
  private queue: DatagramPart[] = [];
  private waiters: Array<{ resolve: (p: DatagramPart) => void; reject: (e: unknown) => void }> = [];

  /** @internal */
  constructor(session: Session, name: string, id: bigint) {
    this.session = session;
    this.name = name;
    this.id = id;
  }

  /** Seals and sends one message; a large one goes as several parts. */
  send(payload: Uint8Array): void {
    this.session.ensureOpen();
    this.session.core.datagramSend(this.name, payload);
    this.session.carrier.flush();
  }

  /** The next part on this channel. */
  recv(): Promise<DatagramPart> {
    const p = this.queue.shift();
    if (p) return Promise.resolve(p);
    if (this.session.isEnded) return Promise.reject(this.session.endedError());
    return new Promise((resolve, reject) => this.waiters.push({ resolve, reject }));
  }

  /** @internal */
  deliver(p: DatagramPart): void {
    const w = this.waiters.shift();
    if (w) w.resolve(p);
    else if (this.queue.length < MAX_DATAGRAM_QUEUE) this.queue.push(p);
    else this.dropped++;
  }

  /** @internal */
  fail(e: unknown): void {
    const w = this.waiters;
    this.waiters = [];
    for (const x of w) x.reject(e);
  }
}

/**
 * Wakes a Fly.io relay that may be auto-stopped by requesting /health.
 * Best effort.
 */
export async function wakeRelay(relayURL: string): Promise<void> {
  try {
    await fetch(relayURL.replace(/\/$/, "") + "/health");
  } catch {
    // Best effort.
  }
}
