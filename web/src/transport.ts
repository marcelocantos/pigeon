// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// The carrier under a pigeon connection: the subset of the browser's
// WebTransport API that the SDK uses, so tests (and other runtimes) can
// supply their own. A browser WebTransport object satisfies it as is.
//
// This file owns only byte movement: the 4-byte big-endian frame prefix
// of docs/protocol-v2.md section 4 and stream ends. It never sees keys
// or plaintext of the end-to-end protocol.

/** One bidirectional stream (WebTransportBidirectionalStream). */
export interface PigeonBidiStream {
  readonly readable: ReadableStream<Uint8Array>;
  readonly writable: WritableStream<Uint8Array>;
}

/** The parts of WebTransport the SDK uses. */
export interface PigeonTransport {
  readonly ready: Promise<unknown>;
  readonly closed: Promise<unknown>;
  createBidirectionalStream(): Promise<PigeonBidiStream>;
  readonly incomingBidirectionalStreams: ReadableStream<PigeonBidiStream>;
  readonly datagrams: {
    readonly readable: ReadableStream<Uint8Array>;
    readonly writable: WritableStream<Uint8Array>;
  };
  close(info?: { closeCode?: number; reason?: string }): void;
}

/** Opens a carrier to `${relayURL}/pigeon`. */
export type Dialer = (url: string) => Promise<PigeonTransport>;

/** Options for the browser WebTransport dialer. */
export interface WebTransportDialerOptions {
  /** Pinned certificate hashes for a self-signed development relay. */
  serverCertificateHashes?: WebTransportHash[];
}

/** The browser dialer: a WebTransport session per connection. */
export function webTransportDialer(opts: WebTransportDialerOptions = {}): Dialer {
  return async (url: string) => {
    const wtOpts: WebTransportOptions = {};
    if (opts.serverCertificateHashes) {
      wtOpts.serverCertificateHashes = opts.serverCertificateHashes;
    }
    const wt = new WebTransport(url, wtOpts);
    await wt.ready;
    return wt as unknown as PigeonTransport;
  };
}

/** The relay endpoint for a relay base URL. */
export function relayEndpoint(relayURL: string): string {
  return relayURL.replace(/^https?:/, "https:").replace(/\/$/, "") + "/pigeon";
}

/** Frames are at most 1 MiB (section 4). */
export const MAX_FRAME = 1 << 20;

const FRAME_PREFIX = 4;

/** What one read of a framed stream produced. */
export type FrameRead =
  | { kind: "frame"; data: Uint8Array }
  /** The peer ended its direction; `partial` when inside a frame. */
  | { kind: "fin"; partial: boolean }
  /** The stream was reset, or the carrier failed. */
  | { kind: "reset" }
  /** A length prefix over MAX_FRAME: a protocol error. */
  | { kind: "oversize" };

/**
 * Reads length-prefixed frames from one stream. A frame is returned
 * only when it is complete; nothing is allocated for a length over
 * MAX_FRAME.
 */
export class FrameReader {
  private reader: ReadableStreamDefaultReader<Uint8Array>;
  private chunks: Uint8Array[] = [];
  private buffered = 0;
  private ended: FrameRead | null = null;

  constructor(readable: ReadableStream<Uint8Array>) {
    this.reader = readable.getReader();
  }

  async read(): Promise<FrameRead> {
    for (;;) {
      if (this.buffered >= FRAME_PREFIX) {
        const len = new DataView(this.peek(FRAME_PREFIX).buffer).getUint32(0, false);
        if (len > MAX_FRAME) return { kind: "oversize" };
        if (this.buffered >= FRAME_PREFIX + len) {
          this.take(FRAME_PREFIX);
          return { kind: "frame", data: this.take(len) };
        }
      }
      if (this.ended) {
        if (this.ended.kind === "fin") return { kind: "fin", partial: this.buffered > 0 };
        return this.ended;
      }
      try {
        const { value, done } = await this.reader.read();
        if (done) {
          this.ended = { kind: "fin", partial: false };
        } else if (value && value.length > 0) {
          this.chunks.push(value);
          this.buffered += value.length;
        }
      } catch {
        this.ended = { kind: "reset" };
      }
    }
  }

  /** Stops reading (STOP_SENDING on WebTransport). */
  cancel(): void {
    this.reader.cancel().catch(() => {});
  }

  private peek(n: number): Uint8Array {
    const out = new Uint8Array(n);
    let off = 0;
    for (const c of this.chunks) {
      const k = Math.min(c.length, n - off);
      out.set(c.subarray(0, k), off);
      off += k;
      if (off === n) break;
    }
    return out;
  }

  private take(n: number): Uint8Array {
    const out = new Uint8Array(n);
    let off = 0;
    while (off < n) {
      const c = this.chunks[0];
      const k = Math.min(c.length, n - off);
      out.set(c.subarray(0, k), off);
      off += k;
      if (k === c.length) this.chunks.shift();
      else this.chunks[0] = c.subarray(k);
    }
    this.buffered -= n;
    return out;
  }
}

/** Prefixes one frame for the wire. */
export function frame(data: Uint8Array): Uint8Array {
  if (data.length > MAX_FRAME) throw new Error(`frame too large: ${data.length}`);
  const out = new Uint8Array(FRAME_PREFIX + data.length);
  new DataView(out.buffer).setUint32(0, data.length, false);
  out.set(data, FRAME_PREFIX);
  return out;
}

/** Resolves after ms, or rejects with `what` if `p` is slower. */
export function withDeadline<T>(p: Promise<T>, ms: number, what: string): Promise<T> {
  let timer: ReturnType<typeof setTimeout> | undefined;
  const t = new Promise<never>((_, reject) => {
    timer = setTimeout(() => reject(new Error(`${what}: deadline exceeded`)), ms);
  });
  return Promise.race([p, t]).finally(() => clearTimeout(timer));
}
