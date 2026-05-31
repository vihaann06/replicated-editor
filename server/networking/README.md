# Server networking

- **`bridge.hh`** — `client_bridge` queues + `cotamer::event` signals shared with Paxos (browser ↔ leader).
- **`websocket_server.{hh,cc}`** — RFC 6455 upgrade on port **5050** using `cotamer/io.hh` async TCP. Run with the Paxos harness via `pt-paxos --websocket` (same driver as netsim Paxos).
- **`ws_sha1.cc`** — SHA-1 for `Sec-WebSocket-Accept` only (no extra crypto dependency).

Framing, auth, and pushing committed Paxos entries to browsers will extend this layer. Keep consensus rules in `../paxos/`; deserialize blobs and hand them to `../document/` after commit.
