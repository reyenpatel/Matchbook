# 0005: Object pool for orders and an open-addressing order index

- **Status:** Accepted
- **Date:** 2026-12-18

## Context

After the ladder, `new`/`delete` per order and `std::unordered_map`'s per-entry nodes were the
next costs on the hot path.

## Options

1. **Keep the system allocator and `std::unordered_map`.**
2. **Object pool** with an intrusive free list, carved from large chunks.
3. **Open-addressing hash map** storing `(id, Order*)` inline in one array.

## Decision

Both 2 and 3: `ObjectPool<Order>` and `FlatOrderIndex` (linear probing, power-of-two capacity,
Fibonacci hashing, backward-shift deletion so no tombstones, grows at 50% load). Both can be
pre-sized from `SymbolConfig::expected_orders`.

## Consequences

- Cancel 84 → 41 ns; mixed flow 85 → 53 ns (then 49 with pre-sizing).
- Order id 0 is reserved as the empty-slot marker, so the engine rejects it.
- Pool memory is never returned to the OS while the book lives.
- Pre-sizing trades memory and cache footprint for no rehash stalls on the hot path.
