# 0006: Deterministic matching core with no I/O, threads or clock

- **Status:** Accepted
- **Date:** 2026-12-18

## Context

The core must be easy to test and its behavior reproducible from an input log.

## Options

1. **Engine stamps orders with a clock** and sorts by timestamp.
2. **Arrival order defines time priority**; the core never reads a clock.

## Decision

Option 2. `OrderBook` and `MatchingEngine` are pure: commands in, events out. The FIFO
queue order is the time order. Networking and threads live outside (`src/net`, `src/app`).

## Consequences

- Identical input gives identical output (checked by `replay`'s event checksum).
- The core can be fuzzed against a reference implementation event by event.
- A command journal would be enough to rebuild a book after a restart.
- Arrival order is decided by the gateway thread's read order, which is fair per connection
  but not across connections at microsecond scale.
