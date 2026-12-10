// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Binding to the pigeon C core compiled to WebAssembly (🎯T73.9;
// web/wasm/pigeon_wasm.c, built by `make wasm`).
//
// The handshake, the record layer, the replay windows, the pairing
// token and the stored record all run in the C core. This file moves
// bytes in and out of WASM memory and turns status codes into errors.
// It holds no key: identities, tokens, ceremonies and sessions are
// opaque pointers into WASM memory, and the identity and pairing record
// cross the boundary only as opaque blobs the core produces and reads.

import createPigeonCore from "./wasm/pigeon_core.mjs";

// --- Status codes (c/include/pigeon/pigeon.h) ------------------------

export const Status = {
  OK: 0,
  ERR: -1,
  WRONG_CHANNEL: -2,
  EOF: -3,
  TRUNCATED: -4,
  RESET: -5,
  AUTH: -6,
  PROTOCOL: -7,
  EXHAUSTED: -8,
  ABORTED: -9,
  NAME: -10,
  TOO_LARGE: -11,
  HANDSHAKE: -12,
  SESSION_LOST: -13,
  REJECTED: -14,
  TOKEN_EXPIRED: -15,
  TOKEN_USED: -16,
  MALFORMED: -17,
  STATE: -18,
  UNKNOWN_PEER: -19,
} as const;

const STATUS_NAMES: Record<number, string> = Object.fromEntries(
  Object.entries(Status).map(([k, v]) => [v, k]),
);

/** Codes that mean the session has aborted (docs/protocol-v2.md section 14). */
export function isAbort(code: number): boolean {
  return code === Status.AUTH || code === Status.PROTOCOL || code === Status.ABORTED;
}

/** An error from the pigeon core, with its status code. */
export class PigeonError extends Error {
  readonly code: number;
  constructor(code: number, what: string) {
    super(`${what}: ${STATUS_NAMES[code] ?? `status ${code}`}`);
    this.name = "PigeonError";
    this.code = code;
  }
}

function check(rv: number, what: string): number {
  if (rv < 0) throw new PigeonError(rv, what);
  return rv;
}

// --- The module ----------------------------------------------------------

/* eslint-disable @typescript-eslint/naming-convention */
interface CoreModule {
  HEAPU8: Uint8Array;
  HEAPU32: Uint32Array;
  UTF8ToString(ptr: number, maxBytes?: number): string;
  stringToUTF8(s: string, ptr: number, maxBytes: number): void;
  lengthBytesUTF8(s: string): number;
  _malloc(n: number): number;
  _free(p: number): void;
  _pw_wipe_free(p: number, n: number): void;
  _pw_init(): number;

  _pw_identity_generate(): number;
  _pw_identity_load(blob: number, len: number): number;
  _pw_identity_export(id: number, out: number, cap: number): number;
  _pw_identity_public_key(id: number): number;
  _pw_identity_instance_id(id: number): number;
  _pw_identity_free(id: number): void;

  _pw_conn_new(): number;
  _pw_conn_primary_id(): number;
  _pw_conn_incoming(c: number): number;
  _pw_conn_push_frame(c: number, id: number, data: number, len: number): number;
  _pw_conn_push_oversize(c: number, id: number): number;
  _pw_conn_discard_datagrams(c: number): void;
  _pw_conn_datagrams_queued(c: number): number;
  _pw_conn_push_end(c: number, id: number, reset: number): number;
  _pw_conn_queue_accept(c: number, id: number): number;
  _pw_conn_push_datagram(c: number, data: number, len: number): number;
  _pw_conn_out_kind(c: number): number;
  _pw_conn_out_id(c: number): number;
  _pw_conn_out_data(c: number): number;
  _pw_conn_out_len(c: number): number;
  _pw_conn_out_pop(c: number): void;
  _pw_conn_starved(c: number): number;
  _pw_conn_release(c: number, id: number): void;
  _pw_conn_free(c: number): void;

  _pw_token_decode(text: number, len: number, err: number): number;
  _pw_token_expired(t: number, now: number): number;
  _pigeon_pairing_token_relay_url(t: number): number;
  _pigeon_pairing_token_relay_instance_id(t: number): number;
  _pigeon_pairing_token_free(t: number): void;

  _pw_pair_new(c: number, id: number, t: number, challenge: number, err: number): number;
  _pigeon_pairing_write_message1(p: number): number;
  _pigeon_pairing_read_message2(p: number): number;
  _pw_pair_code(p: number, out: number): number;
  _pigeon_pairing_send_verdict(p: number, accept: number): number;
  _pigeon_pairing_read_verdict(p: number): number;
  _pigeon_pairing_close(p: number): number;
  _pigeon_pairing_await_close(p: number): number;
  _pw_pair_record(p: number, out: number, cap: number): number;
  _pigeon_pairing_free(p: number): void;
  _pw_record_info(id: number, blob: number, len: number, outID: number, outURL: number): number;

  _pw_connect_new(c: number, id: number, rec: number, recLen: number, route: number,
    challenge: number, dg: number, dgLen: number, err: number): number;
  _pw_connect_write_message1(pc: number): number;
  _pw_connect_read_message2(pc: number, err: number): number;
  _pw_connect_free(pc: number): void;

  _pw_session_open(s: number, name: number, err: number): number;
  _pw_session_accept(s: number, err: number): number;
  _pigeon_session_close(s: number): number;
  _pigeon_session_await_close(s: number): number;
  _pigeon_session_aborted(s: number): number;
  _pigeon_session_free(s: number): void;
  _pigeon_session_peer_instance_id(s: number): number;
  _pigeon_session_set_max_datagram_payload(s: number, max: number): number;
  _pw_session_datagrams_dropped(s: number): number;
  _pw_datagram_send(s: number, name: number, data: number, len: number): number;
  _pw_datagram_recv(s: number, out: number, meta: number): number;

  _pw_stream_id(st: number): number;
  _pigeon_stream_name(st: number): number;
  _pigeon_stream_send(st: number, data: number, len: number): number;
  _pw_stream_recv(st: number, out: number): number;
  _pigeon_stream_close_write(st: number): number;
  _pigeon_stream_reset(st: number): number;
  _pigeon_stream_free(st: number): void;
}
/* eslint-enable @typescript-eslint/naming-convention */

// Sizes from the C headers.
const IDENTITY_BLOB_LEN = 36;
const PUBLIC_KEY_LEN = 32;
const CODE_BUF = 7; // 6 digits + NUL
const RECORD_MAX = 379;
const INSTANCE_ID_BUF = 23;
const RELAY_URL_BUF = 256;
const ROLE_INITIATOR = 1;
/** The relay's admission challenge R (docs/protocol-v2.md section 5.5). */
export const ADMIT_CHALLENGE_LEN = 32;

let modulePromise: Promise<CoreModule> | null = null;

/** Loads and initialises the WASM core once per page or process. */
export function loadCore(): Promise<CoreModule> {
  if (!modulePromise) {
    modulePromise = (async () => {
      const m = (await createPigeonCore({
        // libsodium's randombytes reads this (randombytes.c, __EMSCRIPTEN__).
        getRandomValue: () => globalThis.crypto.getRandomValues(new Uint32Array(1))[0] >>> 0,
      })) as CoreModule;
      check(m._pw_init(), "sodium_init");
      return m;
    })();
  }
  return modulePromise;
}

// Scratch helpers. Every buffer that held a secret, or plaintext, is
// wiped before it is freed.

// alloc returns n bytes of WASM memory or throws. A failed _malloc
// returns 0, which is a live address in linear memory: writing a secret
// there would leave it at the start of the shared module, where
// pw_wipe_free (which ignores 0) never clears it.
function alloc(m: CoreModule, n: number): number {
  const p = m._malloc(n);
  if (!p) throw new PigeonError(Status.ERR, "out of memory");
  return p;
}

function copyIn(m: CoreModule, data: Uint8Array): number {
  const p = alloc(m, Math.max(data.length, 1));
  m.HEAPU8.set(data, p);
  return p;
}

function copyOut(m: CoreModule, p: number, n: number): Uint8Array {
  return m.HEAPU8.slice(p, p + n);
}

function stringIn(m: CoreModule, s: string): number {
  const n = m.lengthBytesUTF8(s) + 1;
  const p = alloc(m, n);
  m.stringToUTF8(s, p, n);
  return p;
}

function readI32(m: CoreModule, p: number): number {
  return new Int32Array(m.HEAPU8.buffer, p, 1)[0];
}

function withErr<T>(m: CoreModule, fn: (errPtr: number) => T): [T, number] {
  const e = alloc(m, 4);
  try {
    new Int32Array(m.HEAPU8.buffer, e, 1)[0] = Status.ERR;
    const r = fn(e);
    return [r, readI32(m, e)];
  } finally {
    m._free(e);
  }
}

const finalizer = new FinalizationRegistry<() => void>((free) => free());

// --- Identity --------------------------------------------------------

/**
 * A device's long-term X25519 static key (docs/protocol-v2.md section
 * 3), held inside WASM memory. Persist it with export() and restore it
 * with load(); the blob holds the private key, so store it where the
 * platform protects secrets (e.g. IndexedDB under the origin).
 */
export class Identity {
  /** @internal */ readonly m: CoreModule;
  /** @internal */ ptr: number;
  private readonly unregister = {};

  private constructor(m: CoreModule, ptr: number) {
    this.m = m;
    this.ptr = ptr;
    finalizer.register(this, () => m._pw_identity_free(ptr), this.unregister);
  }

  /** Generates a fresh identity from the CSPRNG. */
  static async generate(): Promise<Identity> {
    const m = await loadCore();
    const p = m._pw_identity_generate();
    if (!p) throw new PigeonError(Status.ERR, "identity generate");
    return new Identity(m, p);
  }

  /** Restores an identity from a blob made by export(). */
  static async load(blob: Uint8Array): Promise<Identity> {
    const m = await loadCore();
    const b = copyIn(m, blob);
    try {
      const p = m._pw_identity_load(b, blob.length);
      if (!p) throw new PigeonError(Status.MALFORMED, "identity load");
      return new Identity(m, p);
    } finally {
      m._pw_wipe_free(b, blob.length);
    }
  }

  /** The opaque blob to persist. */
  export(): Uint8Array {
    const out = alloc(this.m, IDENTITY_BLOB_LEN);
    try {
      const n = check(this.m._pw_identity_export(this.live(), out, IDENTITY_BLOB_LEN), "identity export");
      return copyOut(this.m, out, n);
    } finally {
      this.m._pw_wipe_free(out, IDENTITY_BLOB_LEN);
    }
  }

  /** The 32-byte static public key. */
  get publicKey(): Uint8Array {
    return copyOut(this.m, this.m._pw_identity_public_key(this.live()), PUBLIC_KEY_LEN);
  }

  /** InstanceID(public key): 22 base64url characters. */
  get instanceID(): string {
    return this.m.UTF8ToString(this.m._pw_identity_instance_id(this.live()));
  }

  /** Wipes the key from WASM memory. */
  dispose(): void {
    if (!this.ptr) return;
    finalizer.unregister(this.unregister);
    this.m._pw_identity_free(this.ptr);
    this.ptr = 0;
  }

  /** @internal */
  live(): number {
    if (!this.ptr) throw new PigeonError(Status.STATE, "identity disposed");
    return this.ptr;
  }
}

/** The non-secret fields of a stored pairing record, for dialling. */
export function recordInfo(identity: Identity, record: Uint8Array): { peerInstanceID: string; relayURL: string } {
  const m = identity.m;
  // Allocations happen inside the try so that one failing still wipes
  // and frees the ones before it (free and pw_wipe_free ignore 0).
  let b = 0, id = 0, url = 0;
  try {
    b = copyIn(m, record);
    id = alloc(m, INSTANCE_ID_BUF);
    url = alloc(m, RELAY_URL_BUF);
    const role = check(m._pw_record_info(identity.live(), b, record.length, id, url), "pairing record");
    if (role !== ROLE_INITIATOR) throw new PigeonError(Status.MALFORMED, "pairing record is not an initiator record");
    return { peerInstanceID: m.UTF8ToString(id), relayURL: m.UTF8ToString(url) };
  } finally {
    m._pw_wipe_free(b, record.length);
    m._free(id);
    m._free(url);
  }
}

// --- In-memory transport ------------------------------------------------

export const OutKind = { NONE: 0, OPEN: 1, FRAME: 2, FIN: 3, RESET: 4, DATAGRAM: 5 } as const;

export interface OutEvent {
  kind: number;
  id: number;
  data: Uint8Array;
}

/**
 * The connection's in-memory transport (pw_conn): the core writes into
 * its outbox and reads only frames already pushed.
 */
export class CoreConn {
  readonly m: CoreModule;
  ptr: number;
  readonly primaryID: number;

  constructor(m: CoreModule) {
    this.m = m;
    this.ptr = m._pw_conn_new();
    if (!this.ptr) throw new PigeonError(Status.ERR, "conn new");
    this.primaryID = m._pw_conn_primary_id();
  }

  /** Takes every event the core has queued, oldest first. */
  drain(): OutEvent[] {
    const out: OutEvent[] = [];
    const m = this.m;
    if (m._pw_conn_starved(this.ptr) !== 0) {
      throw new Error("pigeon: internal error: the core read a frame the driver had not pushed");
    }
    for (;;) {
      const kind = m._pw_conn_out_kind(this.ptr);
      if (kind === OutKind.NONE) return out;
      const id = m._pw_conn_out_id(this.ptr);
      const len = m._pw_conn_out_len(this.ptr);
      const data = len ? copyOut(m, m._pw_conn_out_data(this.ptr), len) : new Uint8Array(0);
      m._pw_conn_out_pop(this.ptr);
      out.push({ kind, id, data });
    }
  }

  incoming(): number {
    const id = this.m._pw_conn_incoming(this.ptr);
    if (!id) throw new PigeonError(Status.ERR, "conn incoming");
    return id;
  }

  pushFrame(id: number, data: Uint8Array): void {
    const p = copyIn(this.m, data);
    try {
      check(this.m._pw_conn_push_frame(this.ptr, id, p, data.length), "push frame");
    } finally {
      this.m._free(p);
    }
  }

  pushEnd(id: number, reset: boolean): void {
    check(this.m._pw_conn_push_end(this.ptr, id, reset ? 1 : 0), "push end");
  }
  /**
   * The next frame on stream id has a length prefix over 1 MiB (section
   * 4). The core aborts the session when it reads it (section 14); it is
   * not the reset of one stream that pushEnd(id, true) is.
   */
  pushOversize(id: number): void {
    check(this.m._pw_conn_push_oversize(this.ptr, id), "push oversize");
  }


  queueAccept(id: number): void {
    check(this.m._pw_conn_queue_accept(this.ptr, id), "queue accept");
  }

  /** False when the datagram queue is full (the datagram is dropped). */
  pushDatagram(data: Uint8Array): boolean {
    const p = copyIn(this.m, data);
    try {
      return this.m._pw_conn_push_datagram(this.ptr, p, data.length) === Status.OK;
    } finally {
      this.m._free(p);
    }
  }
  /**
   * @internal Drops the datagrams queued so far, as the core does on a
   * responder when key confirmation succeeds (section 7). The web SDK
   * never responds, so only a responder driver and the tests call it.
   */
  discardDatagrams(): void {
    this.m._pw_conn_discard_datagrams(this.ptr);
  }

  /** @internal How many datagrams are queued for the core. */
  get datagramsQueued(): number {
    return this.m._pw_conn_datagrams_queued(this.ptr);
  }


  release(id: number): void {
    if (this.ptr) this.m._pw_conn_release(this.ptr, id);
  }

  free(): void {
    if (!this.ptr) return;
    this.m._pw_conn_free(this.ptr);
    this.ptr = 0;
  }
}

// --- Pairing token and ceremony (section 8) ---------------------------------

/** A decoded pairing token; its psk stays in WASM memory. */
export class CoreToken {
  readonly m: CoreModule;
  ptr: number;

  private constructor(m: CoreModule, ptr: number) {
    this.m = m;
    this.ptr = ptr;
  }

  static decode(m: CoreModule, text: string): CoreToken {
    const s = stringIn(m, text);
    const len = m.lengthBytesUTF8(text);
    try {
      const [p, err] = withErr(m, (e) => m._pw_token_decode(s, len, e));
      if (!p) throw new PigeonError(err, "pairing token");
      return new CoreToken(m, p);
    } finally {
      m._pw_wipe_free(s, len + 1);
    }
  }

  get relayURL(): string {
    return this.m.UTF8ToString(this.m._pigeon_pairing_token_relay_url(this.ptr));
  }

  get relayInstanceID(): string {
    return this.m.UTF8ToString(this.m._pigeon_pairing_token_relay_instance_id(this.ptr));
  }

  expired(nowSeconds: number): boolean {
    return this.m._pw_token_expired(this.ptr, nowSeconds) !== 0;
  }

  free(): void {
    if (!this.ptr) return;
    this.m._pigeon_pairing_token_free(this.ptr);
    this.ptr = 0;
  }
}

/** The initiator's pairing ceremony in the core (pigeon/pairing.h). */
export class CorePairing {
  readonly m: CoreModule;
  ptr: number;

  /** challenge: the relay's admission challenge R (section 5.5), message 1's payload. */
  constructor(conn: CoreConn, identity: Identity, token: CoreToken, challenge: Uint8Array) {
    this.m = conn.m;
    if (challenge.length !== ADMIT_CHALLENGE_LEN) throw new PigeonError(Status.ERR, "admission challenge");
    const ch = copyIn(this.m, challenge);
    try {
      const [p, err] = withErr(this.m, (e) => this.m._pw_pair_new(conn.ptr, identity.live(), token.ptr, ch, e));
      if (!p) throw new PigeonError(err, "pairing");
      this.ptr = p;
    } finally {
      this.m._free(ch);
    }
  }

  writeMessage1(): void { check(this.m._pigeon_pairing_write_message1(this.ptr), "pairing message 1"); }
  readMessage2(): void { check(this.m._pigeon_pairing_read_message2(this.ptr), "pairing message 2"); }

  code(): string {
    const out = alloc(this.m, CODE_BUF);
    try {
      check(this.m._pw_pair_code(this.ptr, out), "pairing code");
      return this.m.UTF8ToString(out, CODE_BUF);
    } finally {
      this.m._free(out);
    }
  }

  sendVerdict(accept: boolean): void {
    check(this.m._pigeon_pairing_send_verdict(this.ptr, accept ? 1 : 0), "pairing verdict");
  }

  /** Status.OK when both accepted, Status.REJECTED, or another error code. */
  readVerdict(): number { return this.m._pigeon_pairing_read_verdict(this.ptr); }
  close(): number { return this.m._pigeon_pairing_close(this.ptr); }
  awaitClose(): number { return this.m._pigeon_pairing_await_close(this.ptr); }

  /** The stored record (section 9) as an opaque blob. */
  record(): Uint8Array {
    const out = alloc(this.m, RECORD_MAX);
    try {
      const n = check(this.m._pw_pair_record(this.ptr, out, RECORD_MAX), "pairing record");
      return copyOut(this.m, out, n);
    } finally {
      this.m._pw_wipe_free(out, RECORD_MAX);
    }
  }

  free(): void {
    if (!this.ptr) return;
    this.m._pigeon_pairing_free(this.ptr);
    this.ptr = 0;
  }
}

// --- Session handshake and session (sections 10-13) -------------------------

/** Packs datagram declarations as u8 name_len || name || LE64 id. */
function packDatagrams(datagrams: Map<string, bigint>): Uint8Array {
  const enc = new TextEncoder();
  const parts: number[] = [];
  for (const [name, id] of datagrams) {
    const nb = enc.encode(name);
    if (nb.length === 0 || nb.length > 63) throw new PigeonError(Status.NAME, `datagram channel "${name}"`);
    parts.push(nb.length, ...nb);
    const le = new Uint8Array(8);
    new DataView(le.buffer).setBigUint64(0, BigInt.asUintN(64, id), true);
    parts.push(...le);
  }
  return Uint8Array.from(parts);
}

export class CoreConnect {
  readonly m: CoreModule;
  ptr: number;

  /** challenge: the relay's admission challenge R (section 5.5), which message 1 carries first. */
  constructor(conn: CoreConn, identity: Identity, record: Uint8Array, route: string,
    challenge: Uint8Array, datagrams: Map<string, bigint>) {
    const m = (this.m = conn.m);
    if (challenge.length !== ADMIT_CHALLENGE_LEN) throw new PigeonError(Status.ERR, "admission challenge");
    const dg = packDatagrams(datagrams);
    let rec = 0, rt = 0, ch = 0, dgp = 0;
    try {
      rec = copyIn(m, record);
      rt = stringIn(m, route);
      ch = copyIn(m, challenge);
      dgp = copyIn(m, dg);
      const [p, err] = withErr(m, (e) =>
        m._pw_connect_new(conn.ptr, identity.live(), rec, record.length, rt, ch, dgp, dg.length, e));
      if (!p) throw new PigeonError(err, "session handshake");
      this.ptr = p;
    } finally {
      m._pw_wipe_free(rec, record.length);
      m._pw_wipe_free(rt, m.lengthBytesUTF8(route) + 1);
      m._free(ch);
      m._free(dgp);
    }
  }

  writeMessage1(): void { check(this.m._pw_connect_write_message1(this.ptr), "session message 1"); }

  /** Reads message 2 and queues the confirm record. */
  readMessage2(): CoreSession {
    const [s, err] = withErr(this.m, (e) => this.m._pw_connect_read_message2(this.ptr, e));
    if (!s) throw new PigeonError(err, "session message 2");
    return new CoreSession(this.m, s);
  }

  free(): void {
    if (!this.ptr) return;
    this.m._pw_connect_free(this.ptr);
    this.ptr = 0;
  }
}

/** One datagram part opened by the core. */
export interface CoreDatagram {
  channelID: bigint;
  msgID: number;
  index: number;
  total: number;
  payload: Uint8Array;
}

export class CoreSession {
  readonly m: CoreModule;
  ptr: number;

  constructor(m: CoreModule, ptr: number) {
    this.m = m;
    this.ptr = ptr;
  }

  get peerInstanceID(): string {
    return this.m.UTF8ToString(this.m._pigeon_session_peer_instance_id(this.ptr));
  }

  get aborted(): boolean {
    return !this.ptr || this.m._pigeon_session_aborted(this.ptr) !== 0;
  }

  get datagramsDropped(): number {
    return this.m._pw_session_datagrams_dropped(this.ptr);
  }

  open(name: string): CoreStream {
    const n = stringIn(this.m, name);
    try {
      const [st, err] = withErr(this.m, (e) => this.m._pw_session_open(this.ptr, n, e));
      if (!st) throw new PigeonError(err, `open stream "${name}"`);
      return new CoreStream(this.m, st);
    } finally {
      this.m._free(n);
    }
  }

  /** Accepts the queued stream; null when the core discarded it. */
  accept(): CoreStream | null {
    const [st, err] = withErr(this.m, (e) => this.m._pw_session_accept(this.ptr, e));
    if (st) return new CoreStream(this.m, st);
    if (err === Status.ERR) return null;
    throw new PigeonError(err, "accept stream");
  }

  close(): number { return this.m._pigeon_session_close(this.ptr); }
  awaitClose(): number { return this.m._pigeon_session_await_close(this.ptr); }

  setMaxDatagramPayload(max: number): void {
    check(this.m._pigeon_session_set_max_datagram_payload(this.ptr, max), "max datagram payload");
  }

  datagramSend(name: string, payload: Uint8Array): void {
    let n = 0, p = 0;
    try {
      n = stringIn(this.m, name);
      p = copyIn(this.m, payload);
      check(this.m._pw_datagram_send(this.ptr, n, p, payload.length), `datagram "${name}"`);
    } finally {
      this.m._free(n);
      this.m._pw_wipe_free(p, payload.length);
    }
  }

  /** Opens the pushed datagram; null when the core dropped it. */
  datagramRecv(): CoreDatagram | null {
    const m = this.m;
    let out = 0, meta = 0;
    try {
      out = alloc(m, 4);
      meta = alloc(m, 16);
      const rv = m._pw_datagram_recv(this.ptr, out, meta);
      if (rv === Status.ERR) return null;
      check(rv, "datagram");
      const buf = new Uint32Array(m.HEAPU8.buffer, out, 1)[0];
      const payload = copyOut(m, buf, rv);
      m._pw_wipe_free(buf, rv);
      const md = new Uint32Array(m.HEAPU8.buffer, meta, 4);
      return {
        channelID: (BigInt(md[1]) << 32n) | BigInt(md[0]),
        msgID: md[2],
        index: md[3] & 0xffff,
        total: md[3] >>> 16,
        payload,
      };
    } finally {
      m._free(out);
      m._free(meta);
    }
  }

  free(): void {
    if (!this.ptr) return;
    this.m._pigeon_session_free(this.ptr);
    this.ptr = 0;
  }
}

/** The result of opening one stream record. */
export type CoreRecv =
  | { kind: "data"; data: Uint8Array }
  | { kind: "error"; code: number };

export class CoreStream {
  readonly m: CoreModule;
  ptr: number;
  readonly id: number;
  readonly name: string;

  constructor(m: CoreModule, ptr: number) {
    this.m = m;
    this.ptr = ptr;
    this.id = m._pw_stream_id(ptr);
    this.name = m.UTF8ToString(m._pigeon_stream_name(ptr));
  }

  send(msg: Uint8Array): void {
    const p = copyIn(this.m, msg);
    try {
      check(this.m._pigeon_stream_send(this.ptr, p, msg.length), `stream "${this.name}" send`);
    } finally {
      this.m._pw_wipe_free(p, msg.length);
    }
  }

  /** Opens the pushed frame (or end). Status.EOF after the close record. */
  recv(): CoreRecv {
    const m = this.m;
    const out = alloc(m, 4);
    try {
      const rv = m._pw_stream_recv(this.ptr, out);
      if (rv < 0) return { kind: "error", code: rv };
      const buf = new Uint32Array(m.HEAPU8.buffer, out, 1)[0];
      const data = copyOut(m, buf, rv);
      m._pw_wipe_free(buf, rv);
      return { kind: "data", data };
    } finally {
      m._free(out);
    }
  }

  closeWrite(): number { return this.m._pigeon_stream_close_write(this.ptr); }
  reset(): number { return this.m._pigeon_stream_reset(this.ptr); }

  free(): void {
    if (!this.ptr) return;
    this.m._pigeon_stream_free(this.ptr);
    this.ptr = 0;
  }
}
