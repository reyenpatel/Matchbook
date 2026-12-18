# 0004: Array price ladder instead of std::map

- **Status:** Accepted
- **Date:** 2026-12-18

## Context

The baseline stored each side as `std::map<Price, PriceLevel>`. Benchmarks showed level
creation and removal (tree walks, node allocation, rebalancing) dominated adds, sweeps and
price modifies.

## Options

1. **Keep `std::map`.** O(log L), memory proportional to live levels, any price range.
2. **Sorted vector of levels.** Cache-friendly, but O(L) inserts in the middle.
3. **Array ladder:** one slot per tick in a bounded range, plus a tracked best price.

## Decision

Array ladder per side, indexed by `price - min_price`, with a bitmap of non-empty levels so
the next best level is found 64 ticks at a time with `countl_zero` / `countr_zero`.

## Consequences

- Add, cancel and level lookup are O(1); mixed-flow cost fell from 116 to 92 ns per command.
- Each symbol needs a configured price range, and memory is 40 bytes per tick per side.
  Prices outside the range are rejected (`PriceOutOfRange`), which the spec needed anyway.
- If the best level empties and the next one is far away, the bitmap scan is longer,
  but still 64 ticks per step.
