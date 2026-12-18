# 0009: UDP market data with in-band snapshots

- **Status:** Accepted
- **Date:** 2026-12-18

## Context

Subscribers need level-2 updates with sequence numbers, must detect loss, and need a way to
(re)build the book when they join late or lose packets.

## Options

1. **TCP per subscriber.** Reliable, but one slow subscriber can back up the publisher.
2. **UDP multicast, separate snapshot channel.** Standard on exchanges, but the subscriber must
   line up snapshot and incremental sequence numbers across two channels.
3. **UDP multicast, snapshots in the same sequenced stream.**

## Decision

Option 3, with multicast on the loopback interface by default (TTL 0) and plain unicast as a
fallback for machines where multicast is unavailable. The publisher keeps its own level-2 view
from the updates it sends and emits a full snapshot per symbol every second, plus heartbeats.

## Consequences

- A gap makes every book stale until its next snapshot, so recovery takes up to one snapshot
  interval.
- Snapshots cost bandwidth proportional to book depth, every interval.
- Simple subscriber logic: apply in sequence order, reset on SnapshotBegin.
