# 0002: Integer prices in ticks

- **Status:** Accepted
- **Date:** 2026-12-18

## Context

Prices are compared for equality (same level), ordered (best price), used as map keys and,
in the ladder, as array indexes.

## Options

1. **`double`.** Familiar, but most decimal prices are not exactly representable, so equal
   prices can compare unequal, and results can differ between compilers and CPUs.
2. **Decimal type** (scaled integer class or library). Exact, but adds a dependency or code.
3. **`int64_t` ticks.** The price is an integer number of minimum price increments.

## Decision

`using Price = std::int64_t;` in ticks. Quantities are `uint32_t`, ids `uint64_t`.

## Consequences

- Exact comparisons, cheap arithmetic, usable directly as keys and indexes, deterministic.
- Clients must convert to and from display prices using the symbol's tick size.
- `int64_t` cannot overflow for any realistic price.
