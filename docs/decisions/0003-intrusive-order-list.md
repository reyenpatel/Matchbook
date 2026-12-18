# 0003: Intrusive doubly linked list per price level, plus an order-id index

- **Status:** Accepted
- **Date:** 2026-12-18

## Context

Each price level is a FIFO queue. Matching takes from the front; cancels and modifies remove
orders from anywhere, and cancels are most of real order flow.

## Options

1. **`std::deque` or `std::vector` per level.** Fast to scan, but removing from the middle is O(n).
2. **`std::list` + stored iterators.** O(1) removal, but a separate node allocation per order
   and an extra indirection.
3. **Intrusive list:** `prev`/`next` live inside `Order`; an index maps id → `Order*`.

## Decision

Intrusive list, with each `PriceLevel` holding head, tail, aggregate quantity and count, and a
hash index from order id to `Order*`.

## Consequences

- Cancel is O(1): one hash lookup and four pointer writes.
- Level-2 queries read the aggregate without walking the queue.
- The book must keep aggregates in sync by hand; debug builds check this after every command.
