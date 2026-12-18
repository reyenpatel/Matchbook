# 0007: Engine order ids pack the session id

- **Status:** Accepted
- **Date:** 2026-12-18

## Context

Clients choose their own order ids, so two clients may use the same id. Replies must find their
way back to the right connection, and in threaded mode that routing happens on a different
thread from the one that decoded the order.

## Options

1. **Gateway assigns engine ids** from a counter and keeps a map engine id → (session, client id).
   That map would be shared between threads or need its own synchronization.
2. **Pack the session into the id:** `engine_id = (session << 48) | client_order_id`.

## Decision

Option 2. Client order ids are limited to 48 bits, and session ids to 16 bits (65,535 sessions
per server run).

## Consequences

- No shared state between threads for routing; replies route from the event alone.
- Duplicate-id detection works per session for free.
- Session ids are not reused within a run; a long-running server would need a larger scheme.
