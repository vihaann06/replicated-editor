# Tests

The **main automated test suite** is the Playwright end-to-end tests in **`e2e/`**. They drive real Chromium against **`frontend/index.html`** (Yjs, WebSocket, presence UI) with **`pt-paxos --websocket`** running.

## Run

1. Start the server (keeps `ws://localhost:5050` open):

   ```bash
   cd pset4/build && ./pt-paxos --websocket -S 1
   ```

2. Install and run Playwright (one-time `npm install` and `npx playwright install chromium`):

   ```bash
   cd pset4/tests/e2e && npm test
   ```

Details, prerequisites, and reporter options: **`e2e/README.md`**.
