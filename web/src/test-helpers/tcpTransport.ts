// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// A PigeonTransport over TCP to the Go fixture's bridge
// (cmd/pigeon-web-fixture), for node tests: node has no WebTransport.
// The bridge carries each stream and datagram on a real WebTransport
// session to the relay, so the SDK above this sees what a browser sees.
//
// Multiplex, both directions: type u8 || stream id u32 BE || length u32
// BE || payload. Types: 1 open, 2 data, 3 fin, 4 reset, 5 datagram,
// 6 close (id = application error code), 7 stop (STOP_SENDING: this
// side stops reading the stream; its write side is untouched), 8 stopped (the
// bridge's peer stopped reading the stream: this side's writes fail, its reads go on). This side numbers the streams
// it opens 1, 3, 5, ...; the bridge numbers the others 2, 4, 6, ...

import net from "node:net";

import type { Dialer, PigeonBidiStream, PigeonTransport } from "../transport.js";

const OPEN = 1;
const DATA = 2;
const FIN = 3;
const RESET = 4;
const DATAGRAM = 5;
const CLOSE = 6;
const STOP = 7;
const STOPPED = 8;
const HEADER = 9;

interface Remote {
  readable: ReadableStreamDefaultController<Uint8Array>;
  ended: boolean;
}

class TcpTransport implements PigeonTransport {
  readonly ready: Promise<void>;
  readonly closed: Promise<{ closeCode: number }>;
  readonly incomingBidirectionalStreams: ReadableStream<PigeonBidiStream>;
  readonly datagrams: { readable: ReadableStream<Uint8Array>; writable: WritableStream<Uint8Array> };

  private sock: net.Socket;
  private nextID = 1;
  private remotes = new Map<number, Remote>();
  private writers = new Map<number, WritableStreamDefaultController>();
  private incoming!: ReadableStreamDefaultController<PigeonBidiStream>;
  private dgIn!: ReadableStreamDefaultController<Uint8Array>;
  private buf = Buffer.alloc(0);
  private isClosed = false;
  private resolveClosed!: (v: { closeCode: number }) => void;
  private closeCode = 0;

  constructor(sock: net.Socket) {
    this.sock = sock;
    this.ready = Promise.resolve();
    this.closed = new Promise((r) => { this.resolveClosed = r; });
    this.incomingBidirectionalStreams = new ReadableStream({ start: (c) => { this.incoming = c; } });
    this.datagrams = {
      readable: new ReadableStream({ start: (c) => { this.dgIn = c; } }),
      writable: new WritableStream({ write: (d) => this.send(DATAGRAM, 0, d) }),
    };
    sock.on("data", (chunk: Buffer) => this.onData(chunk));
    sock.on("close", () => this.onClosed());
    sock.on("error", () => this.onClosed());
  }

  async createBidirectionalStream(): Promise<PigeonBidiStream> {
    if (this.isClosed) throw new Error("transport closed");
    const id = this.nextID;
    this.nextID += 2;
    this.send(OPEN, id, new Uint8Array(0));
    return this.makeStream(id);
  }

  close(info?: { closeCode?: number }): void {
    if (this.isClosed) return;
    this.send(CLOSE, info?.closeCode ?? 0, new Uint8Array(0));
    this.closeCode = info?.closeCode ?? 0;
    this.sock.end();
    this.onClosed();
  }

  private makeStream(id: number): PigeonBidiStream {
    const readable = new ReadableStream<Uint8Array>({
      start: (c) => { this.remotes.set(id, { readable: c, ended: false }); },
      cancel: () => {
        // The reader stopped reading: what the bridge still sends is dropped.
        const r = this.remotes.get(id);
        if (r) r.ended = true;
        try { this.send(STOP, id, new Uint8Array(0)); } catch { /* closed */ }
      },
    });
    const writable = new WritableStream<Uint8Array>({
      start: (c) => { this.writers.set(id, c); },
      write: (d) => this.send(DATA, id, d),
      close: () => this.send(FIN, id, new Uint8Array(0)),
      abort: () => this.send(RESET, id, new Uint8Array(0)),
    });
    return { readable, writable };
  }

  private send(kind: number, id: number, payload: Uint8Array): void {
    if (this.isClosed) throw new Error("transport closed");
    const hdr = Buffer.alloc(HEADER);
    hdr[0] = kind;
    hdr.writeUInt32BE(id, 1);
    hdr.writeUInt32BE(payload.length, 5);
    this.sock.write(Buffer.concat([hdr, payload]));
  }

  private onData(chunk: Buffer): void {
    this.buf = Buffer.concat([this.buf, chunk]);
    while (this.buf.length >= HEADER) {
      const len = this.buf.readUInt32BE(5);
      if (this.buf.length < HEADER + len) return;
      const kind = this.buf[0];
      const id = this.buf.readUInt32BE(1);
      const payload = new Uint8Array(this.buf.subarray(HEADER, HEADER + len));
      this.buf = this.buf.subarray(HEADER + len);
      this.dispatch(kind, id, payload);
    }
  }

  private dispatch(kind: number, id: number, payload: Uint8Array): void {
    const r = this.remotes.get(id);
    switch (kind) {
      case OPEN:
        this.incoming.enqueue(this.makeStream(id));
        break;
      case DATA:
        if (r && !r.ended) r.readable.enqueue(payload);
        break;
      case FIN:
        if (r && !r.ended) { r.ended = true; r.readable.close(); }
        break;
      case STOPPED:
        // The peer stopped reading: writes fail, the readable carries on.
        this.writers.get(id)?.error(new Error("stream stopped by the peer"));
        break;
      case RESET:
        if (r && !r.ended) { r.ended = true; r.readable.error(new Error("stream reset")); }
        break;
      case DATAGRAM:
        this.dgIn.enqueue(payload);
        break;
      case CLOSE:
        this.closeCode = id;
        this.onClosed();
        break;
    }
  }

  private onClosed(): void {
    if (this.isClosed) return;
    this.isClosed = true;
    for (const r of this.remotes.values()) {
      if (!r.ended) { r.ended = true; r.readable.error(new Error("connection closed")); }
    }
    try { this.incoming.close(); } catch { /* ignore */ }
    try { this.dgIn.close(); } catch { /* ignore */ }
    this.sock.destroy();
    this.resolveClosed({ closeCode: this.closeCode });
  }
}

/** A Dialer that ignores the URL and connects to the bridge at addr ("host:port"). */
export function tcpBridgeDialer(addr: string): Dialer {
  const i = addr.lastIndexOf(":");
  const host = addr.slice(0, i);
  const port = Number(addr.slice(i + 1));
  return () =>
    new Promise((resolve, reject) => {
      const sock = net.connect({ host, port }, () => {
        sock.off("error", reject);
        sock.setNoDelay(true);
        resolve(new TcpTransport(sock));
      });
      sock.once("error", reject);
    });
}
