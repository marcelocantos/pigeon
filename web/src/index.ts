// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// The pigeon v2 web SDK. The handshake, keys and record layer are the C
// core's, run as WebAssembly (core.ts); this package adds no crypto.

export { Identity, PigeonError, Status } from "./core.js";
export {
  connect,
  pair,
  wakeRelay,
  Datagram,
  PairingCeremony,
  Session,
  Stream,
  HANDSHAKE_DEADLINE_MS,
  FIRST_FRAME_DEADLINE_MS,
  MAX_PENDING_INCOMING,
  STREAM_RENDEZVOUS_MS,
  MAX_BUFFERED_PER_NAME,
  MAX_BUFFERED_STREAMS,
  MAX_DATAGRAM_QUEUE,
  type ConnectArgs,
  type DatagramPart,
  type PairArgs,
  type SessionEnd,
} from "./relay.js";
export {
  webTransportDialer,
  type Dialer,
  type PigeonBidiStream,
  type PigeonTransport,
  type WebTransportDialerOptions,
} from "./transport.js";
