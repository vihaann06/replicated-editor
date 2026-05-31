# Server

Collaborative editor backend: Paxos replication, real networking, and document state.

| Subfolder | Role |
|-----------|------|
| `paxos/` | Multi-Paxos core (proposer / acceptor / learner roles) + `pt-paxos` simulator harness |
| `networking/` | WebSocket server, client sessions, broadcast (to be implemented) |
| `document/` | Yjs update blobs, disk log, snapshots, replay (to be implemented) |
| `legacy/` | Pset3 Pancy KV + in-process `netsim` + `pt-single` / `pt-backup` runners (kept until migrated) |

Add a small `main` (or library) here later that wires `networking/` → `paxos/` → `document/` without growing `pt-paxos.cc`.
