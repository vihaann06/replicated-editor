# Full app E2E (Playwright) — main test suite

Runs **real Chromium** against **`frontend/index.html`**: WebSocket connection, Yjs merge, textarea binding, and presence UI. This is the **primary** automated test for pset 4.

## Prerequisites

1. **Paxos + WebSocket** must be listening on `ws://localhost:5050` (what the page uses).

   From `pset4/build`:

   ```bash
   ./pt-paxos --websocket -S 1
   ```

2. **Node.js** (v18+) for Playwright.

## One-time setup

From this directory (`pset4/tests/e2e`):

```bash
npm install
npx playwright install chromium
```

## Run tests

With `pt-paxos --websocket` still running in another terminal:

```bash
npm test
```

For **clearer terminal output** (test titles + `test.step` hierarchy + `console.log` PASS lines):

```bash
npx playwright test --reporter=list
```

Playwright will start a static server on port **8765** for `pset4/` (or reuse one you already started).

## What is asserted

- Both tabs reach **Connected** (`#status.connected`).
- **Replicated baseline** text across tabs.
- **Concurrent** appends from both tabs; editors **eventually match** and contain both tokens (Yjs + Paxos path).
- Final **ordered** append appears at end on both sides.
- **Presence** shows **2 active** when two tabs are open.

## CI / headless

Default run is headless. Set `CI=1` to match stricter Playwright settings from `playwright.config.ts`.
