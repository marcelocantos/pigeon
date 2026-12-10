// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

import { defineConfig } from "@playwright/test";

export default defineConfig({
  testDir: "./e2e",
  timeout: 60_000,
  retries: 0,
  // Start a local relay when PIGEON_TOKEN is not set (unattended mode).
  globalSetup: "./e2e/global-setup.ts",
  globalTeardown: "./e2e/global-setup.ts",
  use: {
    // Chromium is the only browser with WebTransport support.
    browserName: "chromium",
    headless: true,
  },
  projects: [
    {
      name: "chromium",
      use: {
        browserName: "chromium",
        launchOptions: {
          args: [
            // Playwright's bundled Chromium may not trust system CAs.
            // Allow connections to carrier-pigeon.fly.dev with any cert.
            "--ignore-certificate-errors",
          ],
        },
      },
    },
  ],
});
