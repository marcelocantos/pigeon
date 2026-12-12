// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// A journey or tamper client ends when the harness that started it is
// gone (🎯T100). The harness kills its clients when it ends, and its
// watchdog does when the harness itself is killed; this is what is left
// when neither ran. internal/proctree sets PIGEON_HARNESS_PID.

import { existsSync } from "node:fs";

const POLL_MS = 1000;
/** The exit status of a client that ended because its harness was gone. */
export const HARNESS_GONE_EXIT = 3;

function alive(pid: number): boolean {
  try {
    process.kill(pid, 0);
    return true;
  } catch (e) {
    // EPERM: the process is there and is someone else's.
    return (e as NodeJS.ErrnoException).code !== "ESRCH";
  }
}

/**
 * Exits this process when the harness's process is gone or the run
 * directory `dir` has been removed.
 */
export function endWithHarness(dir: string): void {
  const pid = Number(process.env.PIGEON_HARNESS_PID ?? "");
  const timer = setInterval(() => {
    const why =
      Number.isInteger(pid) && pid > 1 && !alive(pid)
        ? `the harness (pid ${pid}) is gone`
        : !existsSync(dir)
          ? `the run directory ${dir} is gone`
          : "";
    if (why) {
      console.error(`ERROR ${why}`);
      process.exit(HARNESS_GONE_EXIT);
    }
  }, POLL_MS);
  timer.unref();
}
