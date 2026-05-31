import path from "node:path";
import { fileURLToPath } from "node:url";
import { defineConfig, devices } from "@playwright/test";

/** `pset4/` directory (parent of `tests/`). */
const pset4Root = path.join(
  path.dirname(fileURLToPath(import.meta.url)),
  "..",
  ".."
);

export default defineConfig({
  testDir: ".",
  timeout: 180_000,
  expect: { timeout: 25_000 },
  fullyParallel: false,
  forbidOnly: !!process.env.CI,
  retries: process.env.CI ? 1 : 0,
  workers: 1,
  use: {
    baseURL: "http://127.0.0.1:8765",
    trace: "on-first-retry",
  },
  projects: [{ name: "chromium", use: { ...devices["Desktop Chrome"] } }],
  webServer: {
    command: "python3 -m http.server 8765",
    cwd: pset4Root,
    url: "http://127.0.0.1:8765/frontend/index.html",
    reuseExistingServer: true,
    timeout: 60_000,
  },
});
