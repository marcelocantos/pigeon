// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Builds and runs cmd/pigeon-web-fixture (a Go relay, pairing responder,
// backend and TCP bridge in one process) for web/src/interop.test.ts.
// The binary goes in a fresh temporary directory per run.

import { execFileSync, spawn, type ChildProcess } from "node:child_process";
import { mkdtempSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import path from "node:path";

const REPO_ROOT = path.resolve(import.meta.dirname, "../../..");

export class WebFixture {
  private proc: ChildProcess;
  private dir: string;
  private lines: string[] = [];
  private waiters: Array<() => void> = [];
  private exited: Promise<number | null>;

  private constructor(proc: ChildProcess, dir: string) {
    this.proc = proc;
    this.dir = dir;
    let partial = "";
    proc.stdout!.on("data", (chunk: Buffer) => {
      partial += chunk.toString();
      let nl: number;
      while ((nl = partial.indexOf("\n")) >= 0) {
        this.lines.push(partial.slice(0, nl));
        partial = partial.slice(nl + 1);
      }
      for (const w of this.waiters.splice(0)) w();
    });
    proc.stderr!.on("data", (chunk: Buffer) => process.stderr.write(`[web-fixture] ${chunk}`));
    this.exited = new Promise((resolve) => proc.on("exit", (code) => {
      resolve(code);
      for (const w of this.waiters.splice(0)) w();
    }));
  }

  static start(): WebFixture {
    const dir = mkdtempSync(path.join(tmpdir(), "pigeon-web-fixture-"));
    const bin = path.join(dir, "pigeon-web-fixture");
    execFileSync("go", ["build", "-o", bin, "./cmd/pigeon-web-fixture"], {
      cwd: REPO_ROOT,
      stdio: "inherit",
      env: { ...process.env, GOWORK: "off" },
    });
    const proc = spawn(bin, [], { cwd: dir, stdio: ["pipe", "pipe", "pipe"] });
    return new WebFixture(proc, dir);
  }

  /** The value of the next unread line "<key>=<value>" (or the line equal to key). */
  async expect(key: string, timeoutMs = 30_000): Promise<string> {
    const deadline = Date.now() + timeoutMs;
    for (;;) {
      const i = this.lines.findIndex((l) => l === key || l.startsWith(key + "="));
      if (i >= 0) {
        const line = this.lines.splice(i, 1)[0];
        return line === key ? "" : line.slice(key.length + 1);
      }
      const fail = this.lines.find((l) => l.startsWith("FAIL"));
      if (fail) throw new Error(`fixture: ${fail}`);
      if (this.proc.exitCode !== null) throw new Error(`fixture exited (${this.proc.exitCode}) before ${key}`);
      const left = deadline - Date.now();
      if (left <= 0) throw new Error(`fixture: no ${key} within ${timeoutMs} ms`);
      await new Promise<void>((resolve) => {
        const t = setTimeout(resolve, left);
        this.waiters.push(() => { clearTimeout(t); resolve(); });
      });
    }
  }

  send(line: string): void {
    this.proc.stdin!.write(line + "\n");
  }

  /** Waits for the process to exit and returns its exit code. */
  async wait(timeoutMs = 30_000): Promise<number | null> {
    let t: ReturnType<typeof setTimeout> | undefined;
    const timeout = new Promise<never>((_, reject) => {
      t = setTimeout(() => reject(new Error("fixture did not exit")), timeoutMs);
    });
    try {
      return await Promise.race([this.exited, timeout]);
    } finally {
      clearTimeout(t);
    }
  }

  stop(): void {
    if (this.proc.exitCode === null) this.proc.kill();
    rmSync(this.dir, { recursive: true, force: true });
  }
}
