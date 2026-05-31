# Multi-Paxos core

- **`pt-paxos.cc`** — Replica implementation, message types, leader/follower logic, failure schedules, and the `pt-paxos` simulator harness (still coupled to `../legacy/pancy_kv` for the lockseq workload).

Future refactors can split protocol types vs. harness into separate translation units.
