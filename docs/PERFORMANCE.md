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

## Optimizations (Milestone 7)

Each step is a separate book configuration (see `include/matchbook/order_book.hpp`), so all
of them are benchmarked side by side in the same run and fuzzed against the reference book.

| Config | Price levels | Order index | Order allocation |
|--------|--------------|-------------|------------------|
| `baseline` | `std::map` | `std::unordered_map` | `new` / `delete` |
| `ladder` | array ladder + bitmap | `std::unordered_map` | `new` / `delete` |
| `pooled` | array ladder + bitmap | `std::unordered_map` | `ObjectPool` free list |
| `fast` | array ladder + bitmap | `FlatOrderIndex` (open addressing) | `ObjectPool` free list |

### Steps 1 to 3: ladder, pool, open-addressing index

All four configurations from one run:
[`20261218-050351-linux-x86_64.json`](../bench/results/20261218-050351-linux-x86_64.json)
(cloud-x86, median of 5). Values are ns per command; lower is better.

| Benchmark | baseline | ladder | pooled | fast | baseline → fast |
|-----------|---------:|-------:|-------:|-----:|----------------:|
| AddNoMatch | 144.8 | 65.1 | 63.7 | 81.2 | 1.8x |
| MatchOneLevel | 60.3 | 61.1 | 56.2 | 51.4 | 1.2x |
| SweepTenLevels | 681.3 | 394.1 | 353.9 | 287.8 | 2.4x |
| Cancel | 84.1 | 77.5 | 64.8 | 40.5 | 2.1x |
| ModifyReduceQty | 25.4 | 26.0 | 26.1 | 25.0 | 1.0x |
| ModifyPrice | 147.2 | 81.5 | 73.8 | 60.1 | 2.4x |
| **MixedFlow** | **116.0** | **91.8** | **85.0** | **53.2** | **2.2x** |

| Change | Biggest effect | Why it helped |
|--------|----------------|---------------|
| 1. `std::map` → array price ladder | AddNoMatch 144.8 → 65.1, SweepTenLevels 681 → 394, ModifyPrice 147 → 82 | Finding a level becomes `levels[price - min]`: no tree walk, no node allocation when a level appears, no rebalancing or `free` when it empties. When the best level empties, a bitmap scan (`countr_zero`/`countl_zero`) skips 64 empty ticks per step. |
| 2. `new`/`delete` → object pool | Cancel 77.5 → 64.8, SweepTenLevels 394 → 354 | Freeing and allocating an `Order` becomes two pointer moves on a free list instead of a `malloc`/`free` call. Recently freed slots are reused first, so they are usually still in cache. |
| 3. `std::unordered_map` → open-addressing `FlatOrderIndex` | Cancel 64.8 → 40.5, MixedFlow 85.0 → 53.2 | `std::unordered_map` allocates a node per entry and chases a pointer from bucket to node. The flat table stores `(id, Order*)` inline, so a lookup is usually one cache miss, and insert/erase allocate nothing. |

Step 3 made AddNoMatch slower (63.7 → 81.2). The flat table starts small and doubles when half
full, and every doubling rehashes every entry inside the timed loop. That led to step 4.
ModifyReduceQty does not change across configurations because it only does an index lookup
and two subtractions; sequential ids keep its lookups cache-friendly in every index.

### Step 4: pre-size the index and pool at startup

`SymbolConfig::expected_orders` makes the book reserve index capacity and pool chunks in its
constructor. Measured on `fast` only. The benchmark book holds up to 16,385 live orders.

| Benchmark | fast, grow on demand | pre-size 16,384 | pre-size 32,768 (kept) |
|-----------|-----:|-----:|-----:|
| AddNoMatch | 81.2 | 62.7 | 42.1 |
| Cancel | 40.5 | 40.4 | 45.3 |
| MixedFlow | 53.2 | 52.3 | 49.0 |

Runs: [`presize16k`](../bench/results/20261218-presize16k-linux-x86_64.json),
[`presize32k`](../bench/results/20261218-presize32k-linux-x86_64.json).

- Pre-sizing to exactly 16,384 still rehashed once: the table grows at 50% load, and the
  16,385th insert crossed it. Sizing for 2x the expected live orders removed every rehash and
  cut AddNoMatch roughly in half.
- The trade-off: a bigger table is a bigger cache footprint. Cancel (random lookups) got about
  10% slower with the larger table. An earlier run that pre-sized for 65,536 orders showed the
  same pattern more strongly (AddNoMatch 45 ns but Cancel 49 ns); its JSON was not kept, so
  it is not in the table.
- The real win is predictability: without pre-sizing, the insert that triggers a rehash takes
  far longer than the others, which shows up in tail latency rather than in these averages.

### Step 5: smaller `Order` (48 → 40 bytes)

The `Order` struct stored its price, which duplicates `level->price`. Removing it made the
struct 40 bytes. Run: [`order40`](../bench/results/20261218-order40-linux-x86_64.json).

| Benchmark | before (48 B) | after (40 B) |
|-----------|-----:|-----:|
| AddNoMatch | 42.1 | 41.5 |
| Cancel | 45.3 | 44.7 |
| ModifyPrice | 67.8 | 63.7 |
| MixedFlow | 49.0 | 48.9 |

No significant change: these benchmarks hold at most about 16,000 orders (under 1 MB), which
fits in this CPU's 2 MB L2 cache either way. A smaller struct should matter once the working
set outgrows the cache (millions of resting orders). The change is kept because it costs nothing.

### Summary

On the realistic mixed flow, the matching core went from **116.0 to 48.9 ns per command**
(about **20 million commands per second** on one core of a shared cloud VM).

`replay` gives a second view: 2,000,000 commands over 4 symbols, generated with
`replay --generate 2000000 --seed 1 --out orders.csv` and run with `--repeat 5` (best of 5,
engine only, cloud-x86):

| Config | ns/command | M commands/s | Event checksum |
|--------|-----------:|-------------:|----------------|
| baseline | 144.4 | 6.92 | `cf8814c800054e3c` |
| ladder | 120.1 | 8.33 | `cf8814c800054e3c` |
| pooled | 113.5 | 8.81 | `cf8814c800054e3c` |
| fast | 88.5 | 11.30 | `cf8814c800054e3c` |

The identical checksum shows every configuration produces exactly the same events, in the
same order, for the same input. This workload is slower per command than MixedFlow because
it spreads orders over 4 books with 100,000-tick ladders, so more of the working set is out
of cache.

### Profile

To profile on macOS, build the `release` preset and run
`xcrun xctrace record --template 'Time Profiler' --launch -- ./build/release/bench/matchbook_bench --benchmark_filter=MixedFlow/fast`,
then open the trace in Instruments. On Linux, use `perf record -g` and `perf report`.

Profiled with `perf record -g` (Linux perf 6.8) on `matchbook_bench --benchmark_filter=MixedFlow/fast`.
Ignoring benchmark setup (ladder construction and the page faults from touching its memory,
which are outside the timed region), the top entries were:

| Share of samples | Function | What it means |
|-----:|----------|---------------|
| 18.9% | `std::vector<Event>::emplace_back` | Appending 64-byte events to the output vector. The compiler did not inline it (it keeps a reallocation path), so every event pays a call plus a capacity check. |
| 12.4% | `OrderBook::process` | Validation, top-of-book comparison, dispatch (with matching inlined into it). |
| 5.0% | `OrderBook::execute` | The matching loop for orders that did not inline. |
| 1.6% | `OrderBook::remove_order` | Cancel path. |

The order book data structures themselves no longer dominate: **writing events out costs more
than finding and updating orders.** The next optimization would replace `std::vector<Event>`
with a fixed-capacity event buffer whose `push` is a bounds-checked store, or write events
straight into the outgoing SPSC ring. That is not done yet.

## End-to-end (Milestone 11)

`scripts/e2e_bench.sh [threaded|single] [seconds]` starts `matchbook_server` (Release), runs
`loadgen` with 4 TCP connections over loopback at 10k, 100k and 500k requests/s, then at
an unlimited rate with at most 256 requests in flight per connection. Latency is from each
request's **intended** send time to its acknowledgment (Accepted, Rejected, Modified or
Cancelled), recorded in a log-linear histogram (about 3% precision). The order flow is
`util::OrderFlow`: about 58% limit, 5% market, 25% cancel, 12% modify, so roughly 15% of
requests are rejected (mostly cancels of orders that already filled) and many trade.

Raw output:
[threaded](../bench/results/20261218-063213-e2e-threaded-linux-x86_64.txt),
[single-threaded](../bench/results/20261218-063237-e2e-single-linux-x86_64.txt). Machine:
cloud-x86 (4 vCPUs), so loadgen (which busy-polls) and the server's threads compete for the same 4 cores.

| Server | Offered rate | Achieved | p50 | p90 | p99 | p99.9 | max |
|--------|-------------:|---------:|----:|----:|----:|------:|----:|
| threaded | 10k/s | 10k/s | 12.3 µs | 23.0 µs | 410 µs | 7.9 ms | 12.7 ms |
| threaded | 100k/s | 100k/s | 17.9 µs | 28.2 µs | 573 µs | 2.4 ms | 5.7 ms |
| threaded | 500k/s | 500k/s | 48.1 µs | 69.6 µs | 573 µs | 2.2 ms | 3.6 ms |
| threaded | unlimited | **3.38M/s** | 262 µs | 320 µs | 500 µs | 2.4 ms | 7.0 ms |
| single | 10k/s | 10k/s | 22.0 µs | 33.8 µs | 451 µs | 2.9 ms | 6.3 ms |
| single | 100k/s | 100k/s | 28.2 µs | 49.2 µs | 1.3 ms | 26.2 ms | 30.2 ms |
| single | 500k/s | 500k/s | 50.2 µs | 84.0 µs | 967 µs | 3.6 ms | 7.2 ms |
| single | unlimited | 2.02M/s | 434 µs | 492 µs | 705 µs | 1.6 ms | 6.2 ms |

What this shows:

- **Threading raised peak throughput by about 1.7x** (2.02M → 3.38M requests/s): socket I/O
  and matching overlap on different cores instead of taking turns.
- **Median latency is tens of microseconds**, dominated by two loopback TCP hops and the
  kernel, not by matching (about 50 ns).
- At the unlimited rate the latency is queueing: 1,024 requests in flight divided by 3.4M/s
  is about 300 µs, which matches the p50.
- **Tails (p99 and up) are noisy and high on this VM.** With 4 vCPUs shared by loadgen and
  3 server threads, any thread can be descheduled for milliseconds. Pinning threads to
  isolated cores on a quiet machine is the standard fix; it is not done here.

### Step 6: batching in the network path

Both network paths batch instead of making one system call per message:

- **Order entry:** the gateway appends every reply to a per-session buffer and writes each
  buffer once per event-loop iteration, so one `send()` carries many replies.
- **Market data:** the publisher packs up to 40 messages per datagram and sends when the
  packet fills or its queue runs dry. From the server's own counters at the end of the runs
  above: threaded mode sent 26.6M messages in 2.36M packets (**11.3 messages per `send()`**),
  single-threaded mode 17.5M in 0.90M packets (19.5 per `send()`). Without batching it would
  be one system call per message.
