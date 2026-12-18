# matchbook design

This document describes how matchbook works and why. It is updated whenever a
design choice is made or changed. Individual decisions are recorded in
[decisions/](decisions/).

## Goals

- Correct price-time priority matching for limit, market, cancel and modify orders.
- A deterministic matching core: the same input sequence always produces the same output.
- Low, measurable latency, with every optimization backed by a before/after benchmark.

## Architecture

_To be written in Milestones 8 to 10._ Planned shape:

```
TCP clients -> [Gateway thread] -> SPSC ring -> [Matching thread] -> SPSC ring -> [Publisher thread]
```

## Core data structures

_To be written in Milestones 2 to 4 and 7._ Each entry will list the structure, why it was
chosen, and the complexity of every operation.

| Structure | Purpose | Operations and complexity |
|-----------|---------|---------------------------|
| _tbd_     |         |                           |

## Price representation

_To be written in Milestone 2._ Prices are integer ticks (`int64_t`), never floating point.

## Determinism

_To be written in Milestone 2._

## Threading model and memory ordering

_To be written in Milestone 9._

## Build and tooling

- C++20, CMake 3.20+ with presets (3.25+) for one-command builds.
- Dependencies: GoogleTest and Google Benchmark only, fetched with `FetchContent`
  and pinned to release tags. See [0001](decisions/0001-build-system-and-dependencies.md).
- Sanitizers are a single cache option, `MATCHBOOK_SANITIZE`, applied to the whole
  build so third-party code is instrumented too (required for accurate TSan results).
- Warnings are strict (`-Wall -Wextra -Wpedantic -Wconversion` and more) and become
  errors in CI. They apply only to our own targets, not to fetched dependencies.

## Open proposals

These were suggested during planning and will be decided in the milestone that needs them:

- **Time priority by sequence number** (M2): the engine orders by an arrival sequence
  number rather than a clock timestamp, keeping the core deterministic.
- **Per-symbol price bounds** (M2/M7): each symbol has a configured min and max price in
  ticks. This bounds the array price ladder and defines the "price out of range" reject.
- **Modify semantics** (M4): the new quantity is the new remaining open quantity; zero is
  rejected (use cancel).
- **Order IDs** (M8): the gateway maps (session, client order ID) to a global engine ID.
- **Market data transport** (M10): UDP multicast with a TCP fallback.
- **Fuzz budget** (M5): 1M events per CI run, 10M with one local command.

## Known limitations and future work

- Self-trade prevention is out of scope for now.
