# Legacy (pset3 carryover)

Code that is **not** the collaborative editor yet, but still required so `pt-paxos`, `pt-single`, and `pt-backup` compile.

- **`pancy_kv/`** — Original Pancy key–value protocol: `pancydb`, messages, `client_model`, `lockseq_model` test harness.
- **`simulation/`** — In-process network simulation (`netsim.hh`), RNG helpers (`random_source.hh`, `utils`).
- **`runners/`** — Entrypoints `pt-single.cc`, `pt-backup.cc`.

When the editor is live, migrate callers to `../document/` and real `../networking/`, then shrink or remove pieces here.
