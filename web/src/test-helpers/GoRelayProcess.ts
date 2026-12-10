// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Manages a Go pigeon relay server as a subprocess for local E2E tests.
// Modeled after android/pigeon/src/test/kotlin/.../GoRelayProcess.kt.

import { execFileSync, spawn } from "node:child_process";
import { mkdtempSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import path from "node:path";

export interface RelayProcess {
  /** The WebTransport (HTTP/3) port the relay is listening on. */
  wtPort: number;
  /** The raw QUIC port the relay is listening on. */
  quicPort: number;
  /**
   * SHA-256 fingerprint (hex) of the self-signed TLS certificate.
   * Pass this to WebTransport's serverCertificateHashes for Chromium.
   */
  certHash: string;
  /** Tear down the relay server. */
  close: () => void;
}

const REPO_ROOT = path.resolve(import.meta.dirname, "../../..");

/**
 * The address the relay binds and the browser dials. The relay binds this
 * address itself, not every interface: a wildcard bind on port 0 can be
 * handed a port a 127.0.0.1 socket of another process already holds
 * (macOS checks the two address families separately), and datagrams to
 * 127.0.0.1 then reach that other socket and never the relay. The
 * relay's default self-signed certificate covers this address.
 */
export const RELAY_HOST = "127.0.0.1";

/**
 * Build the Go relay server and start it on loopback ports the relay
 * picks (port 0). The ports come from the relay's own "pigeon starting"
 * line, which it logs once both sockets are bound, so there is no window
 * between choosing a port and binding it.
 */
export async function startRelay(): Promise<RelayProcess> {
  // Build the relay binary into a fresh directory for this run.
  const binDir = mkdtempSync(path.join(tmpdir(), "pigeon-e2e-relay-"));
  const relayBin = path.join(binDir, "pigeon");
  execFileSync("go", ["build", "-o", relayBin, "./cmd/pigeon/"], {
    cwd: REPO_ROOT,
    stdio: "inherit",
    env: { ...process.env, GOWORK: "off" },
  });

  const proc = spawn(
    relayBin,
    [
      "--udp-host", RELAY_HOST,
      "--port", "0",
      "--quic-port", "0",
      // Use a 14-day cert so Chromium accepts it via serverCertificateHashes.
      "--cert-validity", "14",
    ],
    {
      cwd: REPO_ROOT,
      stdio: ["ignore", "pipe", "pipe"],
      // Settings in the environment must not override the flags above.
      env: { ...process.env, PIGEON_TOKEN: "", PORT: "", QUIC_PORT: "", PIGEON_UDP_HOST: "" },
    },
  );
  proc.on("exit", () => rmSync(binDir, { recursive: true, force: true }));

  // Wait for "pigeon starting" on stderr (slog writes to stderr). It
  // names the ports the relay bound. Also capture cert-hash= from the
  // self-signed cert log line.
  let certHash = "";
  let wtPort = 0;
  let quicPort = 0;
  await new Promise<void>((resolve, reject) => {
    const timeout = setTimeout(() => {
      proc.kill();
      reject(new Error("Timed out waiting for relay to start (30s)"));
    }, 30000);

    let stderrBuf = "";

    proc.stderr!.on("data", (chunk: Buffer) => {
      const text = chunk.toString();
      stderrBuf += text;
      process.stderr.write(`[pigeon-relay] ${text}`);

      // Parse cert-hash from slog key=value output.
      // slog TextHandler format: key=value or key="value"
      if (!certHash) {
        const m = stderrBuf.match(/cert-hash=([0-9a-f]{64})/);
        if (m) {
          certHash = m[1];
        }
      }

      // "pigeon starting" is logged after both UDP sockets are bound and
      // names their addresses (wt-addr=127.0.0.1:PORT quic-addr=...).
      if (!wtPort) {
        const m = stderrBuf.match(
          /msg="pigeon starting" wt-addr=\S*:(\d+) quic-addr=\S*:(\d+)/,
        );
        if (m) {
          wtPort = Number(m[1]);
          quicPort = Number(m[2]);
          if (proc.exitCode === null) {
            clearTimeout(timeout);
            resolve();
          }
        }
      }

      // Treat "pigeon failed" as immediate failure (e.g. port in use).
      if (
        stderrBuf.includes('msg="pigeon failed"') ||
        stderrBuf.includes("msg=pigeon failed")
      ) {
        clearTimeout(timeout);
        proc.kill();
        reject(new Error("Relay failed to start (port in use or other error)"));
      }
    });

    proc.on("error", (err) => {
      clearTimeout(timeout);
      reject(err);
    });

    proc.on("exit", (code) => {
      clearTimeout(timeout);
      reject(new Error(`Relay exited prematurely with code ${code}`));
    });
  });

  if (!certHash) {
    proc.kill();
    throw new Error("Relay started but cert-hash not found in log output");
  }

  return {
    wtPort,
    quicPort,
    certHash,
    close() {
      proc.kill();
    },
  };
}
