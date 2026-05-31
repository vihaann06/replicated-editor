Problem set 4 turnin
====================

Commit #5f3b7f9 (architecture: WebSocket bridge + Paxos + browser editor)

In this commit I wired the full collaborative path on top of my existing Multi-Paxos implementation from pset 3.

First, I started by adding a real WebSocket listener (`pt-paxos --websocket`) that lets me connect the multi-paxos server to the browser end client. Additionally, I added a small bridge layer between the network thread and the replica coroutines. This made the data flow much easier to track since requests from the browser side can now be treated in the same way as a pancydb request. The inbound frame payloads from the clietn land in `client_bridge::incoming_blobs`, the drainer task moves them into per-replica `pending_bridge_blobs`, and the leader path treats those blobs like any other replicated payload. Put simply, when I am leader and the bridge queue is non-empty, I allocate a log slot, build a `paxos_log_entry` that carries the opaque blob, append it to my log state, and replicate using the same suffix machinery that I implemented in pset 3. On apply, committed blobs go to `outgoing_blobs` and `outgoing_ready` so the WebSocket server can broadcast binary frames to every connected client.

The tricky part was concurrency with the coroutine runtime: I had to make sure the leader actually wakes up when blobs arrive. I integrated `pending_bridge_blobs_event` into the leader’s `cot::first(...)` wait set alongside the existing Paxos events. I also fixed a lost-wakeup edge case where the event could arm, then a blob could arrive before the leader blocked again—if the queue was still non-empty after arming. I re-triggered the event so nothing sat in `pending_bridge_blobs` forever. I added a simple propagation log line when the leader replicates a bridge blob so I could correlate browser traffic with Paxos messages during manual runs.

On the frontend I kept the editor as Yjs-backed text: inbound WebSocket messages apply as `Y.applyUpdate`, and the Yjs update observer sends to the server only for local transactions so remote echoes do not create a feedback loop. After this commit, two tabs connected at the same time converged live over the replicated log.

Commit #b472b0b (testing: Playwright full-app E2E)

In this commit I added automated coverage for a real browser loading `frontend/index.html`, opening a WebSocket to `ws://127.0.0.1:5050`, and driving the same Yjs + textarea UI a human would use.

The suite assumes `pt-paxos --websocket` is already running, then Playwright serves the repo root and launches Chromium headless by default. Tests assert that both pages reach a connected status, that a baseline edit replicated across tabs, that concurrent appends from two contexts eventually merge to the same string, that a final ordered append lands at the end on both sides, and that presence reflects two active clients when two tabs are open. I used `test.step` and list reporter options so failures pin down which phase (connect, concurrent write, ordering, presence) broke.

Commit #b9b4024 (stress test)

In this commit I added a stress test that checks eventual consistency under heavier concurrent load, instead of the initial two-tab consistency. This was motivated by my conversation with Eddie, where we discussed the need to expose my code to harder environments to see how unexpected behaviours affect functionality.

The stress suite opens many browser clients at once (default 25 tabs), waits for all to connect, resets the document, and then runs multiple waves of concurrent appends from every client. Each append includes a unique wave token so I can later verify that contributions from different clients and waves are all present in the final converged text. The test then waits for all editors to become identical and stable.

The key correctness checks are: (1) all clients converge to exactly the same document after the concurrent waves, (2) the merged document length exceeds a conservative lower bound for the expected workload, and (3) representative wave/client tokens are present in the final state.

Commit #7963f1a (no-consensus baseline + e2e latency logs)

In this commit I added a `--no-consensus` mode to `pt-paxos` so I could run a single-server relay baseline without Paxos, then compare it directly against replicated runs.

I also added runtime latency logging to the `tests/e2e/full-app.spec.ts` flow (total time plus per-phase timings). This gave me a consistent way to quantify consensus overhead for the evaluation section using the same workload across baseline and Paxos configurations.

Commit #00608f3 (client catch-up + failure-recovery evaluation)

In this commit I added client catch-up support for late-joining browsers. Committed blobs are now persisted in an in-memory ordered history, and a new client connection replays that history before it is inserted into the live WebSocket hub. This fixes the stale-join problem where a user opening a tab after active edits could miss earlier updates and begin from an out-of-date local state.

For evaluation, I added a failure recovery test, which runs a failover matrix across Baseline and Paxos with different replica numbers. This is discussed further in the paper.