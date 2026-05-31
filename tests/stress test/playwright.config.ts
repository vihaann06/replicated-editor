import { defineConfig, devices } from "@playwright/test";

/** `pset4/` directory (served static files + frontend). */
const pset4Root =
  process.env.PSET4_ROOT ??
  "/Users/vihaangupta/Desktop/cs2620-s26-psets-vihaann06/pset4";

export default defineConfig({
  testDir: ".",
  /** Many clients + long convergence under Paxos/Yjs. */
  timeout: 24 * 60 * 1000,
  expect: { timeout: 120_000 },
  fullyParallel: false,
  forbidOnly: !!process.env.CI,
  retries: 0,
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
