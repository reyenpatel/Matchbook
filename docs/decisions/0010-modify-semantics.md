# 0010: Modify semantics

- **Status:** Accepted
- **Date:** 2026-12-18

## Context

Modify (cancel-replace) must define what the quantity means and when the order keeps its place.

## Options

1. **Quantity is the new total original quantity** (including what already filled).
2. **Quantity is the new open (remaining) quantity.**

## Decision

Option 2. Same price and lower quantity: reduced in place, keeps time priority. Same price and
same quantity: no change. New price or higher quantity: removed and re-entered as a new GTC
limit order at the back of its level, which may trade if it crosses. Zero quantity is rejected
(use cancel).

## Consequences

- Simple to reason about and to implement in O(1) for the common reduce case.
- A client racing a fill can modify to a quantity above what is now open; it then loses priority
  and rests with the new quantity. The reply (`Modified`) reports the new open quantity.
