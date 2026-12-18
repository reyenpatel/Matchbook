# Performance

Every number in this file came from a real run. The raw Google Benchmark JSON for
each run is saved in [`bench/results/`](../bench/results/).

## Methodology

- **One command:** `scripts/bench.sh` builds the `release` preset (`-O3 -DNDEBUG`) and runs
  `matchbook_bench` with 5 repetitions. The tables below list the **median** of those 5.
- **What is timed:** each benchmark builds a fresh book and runs its setup commands
  *untimed*, then times a batch of 16,384 commands (1,024 for the sweep). The book's
  destruction is not timed. `ns/op` is the average time per command, including writing
  its events to an output vector.
- **Scenarios:**

| Benchmark | What each timed command does |
|-----------|------------------------------|
| AddNoMatch | Adds a passive buy at one of 1,000 price levels. Never trades. |
| MatchOneLevel | A buy that fully fills the oldest resting sell at one deep level. |
| SweepTenLevels | A buy that fills and empties 10 price levels (one order each). |
| Cancel | Cancels a resting order, in random order, from a book of 16,384 orders over 1,000 levels. |
| ModifyReduceQty | Reduces an order's quantity at the same price (keeps priority). |
| ModifyPrice | Moves an order to a new random price (loses priority). |
| MixedFlow | Realistic random flow from `util::OrderFlow`: 55% limit, 5% market, 25% cancel, 12% modify, 3% invalid, after 65,536 warm-up commands. |

- **Noise:** these runs are on a shared cloud VM, so treat differences under ~10% as noise.
  Compare configurations from the same run on the same machine.

## Machines

| Name | CPU | OS | Compiler |
|------|-----|----|----------|
| cloud-x86 | Intel Xeon @ 2.10GHz, 4 vCPU (shared VM) | Linux 6.18 x86_64 | GCC 13.3.0, `-O3 -DNDEBUG` |

## Baseline (Milestone 6)

`std::map` price levels, `std::unordered_map` order index, `new`/`delete` per order.
Run: [`20261218-044257-linux-x86_64.json`](../bench/results/20261218-044257-linux-x86_64.json) on cloud-x86.

| Benchmark | ns/op | Mops/s |
|-----------|------:|-------:|
| AddNoMatch | 134.6 | 7.43 |
| MatchOneLevel | 45.1 | 22.2 |
| SweepTenLevels | 687.1 | 1.46 |
| Cancel | 79.4 | 12.6 |
| ModifyReduceQty | 12.4 | 80.8 |
| ModifyPrice | 137.3 | 7.29 |
| MixedFlow | 108.3 | 9.23 |

Observations:

- **AddNoMatch and ModifyPrice are the slowest single-order paths.** Both allocate an
  `Order` with `new`, may insert a `std::map` node (another allocation plus an O(log L)
  tree walk with a cache miss per level), and insert into the `unordered_map` (a third
  allocation for its node).
- **SweepTenLevels** costs about 69 ns per level emptied: each empty level is a `std::map`
  erase (tree rebalancing and a `free`), plus a `delete` per filled order and an
  `unordered_map` erase.
- **ModifyReduceQty is fast** because it touches only the index and one level: no allocation
  and no tree operation.

## Optimizations

_Added in Milestone 7: each change with before and after numbers and why it helped._
