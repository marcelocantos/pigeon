// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Playwright globalSetup: starts a local pigeon relay when PIGEON_TOKEN is
// not set, so the browser E2E tests can run unattended without a remote relay.
//
// The relay is started with --cert-validity 14 so its self-signed cert is
// accepted by Chromium via serverCertificateHashes (Chromium's 14-day limit).
// The cert hash and relay URL are passed to the test worker processes via
// environment variables:
//
//   PIGEON_RELAY_URL   — e.g. "https://127.0.0.1:53211"
//   PIGEON_CERT_HASH   — hex SHA-256 fingerprint (set only for local relay)
//
// The relay binds 127.0.0.1 on ports it picks itself and reports them on its
// readiness line (see GoRelayProcess.ts), so two runs on one machine never
// contend for a port. The browser dials the same address the relay bound, and
// the relay's certificate covers it (it is also pinned by hash).

import { RELAY_HOST, startRelay } from "../src/test-helpers/GoRelayProcess.js";
import type { FullConfig } from "@playwright/test";

export default async function globalSetup(_config: FullConfig): Promise<() => Promise<void>> {
  // If a real relay token is provided, the tests connect to the live relay
  // and no local relay is needed.
  if (process.env.PIGEON_TOKEN) {
    return async () => {};
  }

  const relay = await startRelay();

  // Inject env vars that relay.spec.ts reads to find the relay and cert.
  process.env.PIGEON_RELAY_URL = `https://${RELAY_HOST}:${relay.wtPort}`;
  process.env.PIGEON_CERT_HASH = relay.certHash;
  // Use a sentinel token so tests don't skip (local relay requires no token).
  process.env.PIGEON_TOKEN = "__local__";

  console.log(
    `[globalSetup] Local relay started on port ${relay.wtPort}, cert-hash=${relay.certHash}`,
  );

  // Playwright runs the function a globalSetup returns as its teardown.
  // (The config used to name this module as globalTeardown too, which ran
  // the setup a second time and stopped nothing: two relays outlived every run.)
  return async () => {
    relay.close();
  };
}
