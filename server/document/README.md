# Document state

Reserved for:

- Persisted Paxos log segments (opaque update blobs)
- Periodic snapshots of CRDT / document state
- Catch-up path for reconnecting clients

Wire this to `../paxos/` for ordering and to `../networking/` for delivery.
