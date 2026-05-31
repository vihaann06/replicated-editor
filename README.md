# Replicated Editor

Collaborative editing on top of Multi-Paxos with a WebSocket bridge between
browser clients and the replicated log.

Course context for the original KV lab:
https://read.seas.harvard.edu/cs2620/2026/pset3/

Put your lab notebook in `TURNIN.md`, and document collaborators in `AUTHORS.md`.

## Project layout

| Path | Role |
|------|------|
| `frontend/` | Browser UI and Yjs integration |
| `server/paxos/` | Multi-Paxos core and `pt-paxos` harness |
| `server/networking/` | WebSocket server, SHA-1 helper, bridge plumbing |
| `server/document/` | Reserved for snapshots/replay/doc service |
| `server/legacy/` | Pancy KV, netsim, legacy runners |
| `tests/e2e/` | Playwright full-app tests (main test suite) |

## What is implemented

### 1) WebSocket server and bridge

- `pt-paxos --websocket` starts a real WebSocket listener on `ws://127.0.0.1:5050/`.
- Browser frames are parsed in `server/networking/websocket_server.cc`.
- Incoming text/binary frame payloads are queued into:
  - `client_bridge::incoming_blobs`
  - then `client_bridge::incoming_ready.trigger()` is fired.
- Committed blobs are broadcast back to all connected clients as binary WebSocket frames:
  - from `client_bridge::outgoing_blobs`
  - awakened by `client_bridge::outgoing_ready`.

### 2) Paxos integration for WebSocket/doc blobs

In `server/paxos/pt-paxos.cc`:

- `bridge_incoming_drainer(...)` transfers bridge input into replica instance state:
  - `inst.pending_bridge_blobs.push_back(...)`
  - `inst.pending_bridge_blobs_event.trigger()`.
- In leader mode, `cot::first(...)` includes `pending_bridge_blobs_event`.
- When a pending bridge blob exists, leader:
  - allocates a fresh log slot,
  - creates a `paxos_log_entry` carrying `blob`,
  - appends it to log state,
  - replicates with `leader_send_suffix_to(...)`.
- On apply, committed blobs are moved to `bridge_->outgoing_blobs` and `outgoing_ready` is triggered.

### 3) Reliability/logging improvements added

- Added leader-side propagation log line for bridge blobs, e.g.:
  - `"[Paxos] leader replica ... replicating bridge blob ..."`
- Fixed a lost-wakeup edge case for bridge blob events:
  - after `pending_bridge_blobs_event.arm()`, if queue is non-empty, event is re-triggered.
  - this prevents blobs from being stuck when trigger happened while leader was not waiting.

### 4) Frontend live-collaboration behavior

In `frontend/index.html`:

- WebSocket inbound messages are applied to Yjs:
  - `Y.applyUpdate(ydoc, new Uint8Array(ev.data), ...)`.
- Yjs observer sends updates to server only for local transactions:
  - prevents remote-update echo loops.
- Remote transactions refresh textarea through existing observer path.

Current behavior:

- Two simultaneously connected clients converge live.
- Late-joining clients do not automatically replay older state yet
  (snapshot/log replay for join is not implemented here).

## Build

From `pset4/`:

- `cmake -B build`
- `cmake --build build`

## Run collaborative server + UI

1. Start server:
   - from `pset4/build`: `./pt-paxos --websocket -S 1`
2. Serve frontend/tests over HTTP:
   - from `pset4`: `python3 -m http.server 8765`
3. Open editor UI:
   - `http://localhost:8765/frontend/index.html`

(`python3 -m http.server` is just a convenient static file server; any equivalent is fine.)

## Tests

The **main** suite is **Playwright** in `tests/e2e/` (real browser, real `index.html`, WebSocket + Paxos backend). See **`tests/README.md`**.
