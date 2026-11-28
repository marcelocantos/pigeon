// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Code generated from protocol/wireformats.yaml. DO NOT EDIT.

export function encodeUvarint(value: bigint): Uint8Array {
  if (value < 0n) throw new Error("uvarint: negative value");
  const out: number[] = [];
  let v = value;
  while (v >= 0x80n) { out.push(Number((v & 0x7fn) | 0x80n)); v >>= 7n; }
  out.push(Number(v));
  return new Uint8Array(out);
}

export function decodeUvarint(buf: Uint8Array, offset = 0): [bigint, number] {
  let v = 0n; let shift = 0n;
  for (let i = 0; offset + i < buf.length; i++) {
    if (i >= 10) throw new Error("uvarint: too many bytes");
    const b = buf[offset + i];
    if ((b & 0x80) === 0) { v |= BigInt(b) << shift; return [v, i + 1]; }
    v |= BigInt(b & 0x7f) << shift; shift += 7n;
  }
  throw new Error("uvarint: truncated");
}

export const enum RelayGreetingVariant { Connect = "connect", Register = "register", Listen = "listen" }

export interface RelayGreetingDecoded {
  variant: RelayGreetingVariant;
  instanceId: string;
  token: string;
}

export function encodeRelayGreetingConnect(instanceId: string): Uint8Array {
  let s = "connect:";
  s += instanceId;
  return new TextEncoder().encode(s);
}

export function encodeRelayGreetingRegister(token: string, instanceId: string): Uint8Array {
  let s = "register";
  const parts = [token, instanceId];
  const anyNonEmpty = parts.some((p) => p !== "");
  if (anyNonEmpty) { for (const p of parts) { s += ":"; s += p; } }
  return new TextEncoder().encode(s);
}

export function encodeRelayGreetingListen(token: string, instanceId: string): Uint8Array {
  let s = "listen";
  const parts = [token, instanceId];
  const anyNonEmpty = parts.some((p) => p !== "");
  if (anyNonEmpty) { for (const p of parts) { s += ":"; s += p; } }
  return new TextEncoder().encode(s);
}

export function decodeRelayGreeting(buf: Uint8Array): RelayGreetingDecoded {
  const s = new TextDecoder().decode(buf);
  if (s.startsWith("connect:")) {
    const rest = s.slice(8);
    return { variant: RelayGreetingVariant.Connect, instanceId: rest, token: "" };
  }
  if (s.startsWith("register")) {
    const rest = s.slice(8);
    let suffix: string[];
    if (rest === "") {
      suffix = new Array(2).fill("");
    } else {
      if (!rest.startsWith(":")) throw new Error("relay_greeting: malformed");
      const body = rest.slice(1);
      const parts = body.split(":");
      if (parts.length > 2) {
        const merged = parts.slice(1).join(":");
        suffix = parts.slice(0, 1);
        suffix.push(merged);
      } else {
        suffix = parts.slice();
        while (suffix.length < 2) suffix.push("");
      }
    }
    return { variant: RelayGreetingVariant.Register, instanceId: suffix[1], token: suffix[0] };
  }
  if (s.startsWith("listen")) {
    const rest = s.slice(6);
    let suffix: string[];
    if (rest === "") {
      suffix = new Array(2).fill("");
    } else {
      if (!rest.startsWith(":")) throw new Error("relay_greeting: malformed");
      const body = rest.slice(1);
      const parts = body.split(":");
      if (parts.length > 2) {
        const merged = parts.slice(1).join(":");
        suffix = parts.slice(0, 1);
        suffix.push(merged);
      } else {
        suffix = parts.slice();
        while (suffix.length < 2) suffix.push("");
      }
    }
    return { variant: RelayGreetingVariant.Listen, instanceId: suffix[1], token: suffix[0] };
  }
  throw new Error("relay_greeting: unrecognised prefix");
}

