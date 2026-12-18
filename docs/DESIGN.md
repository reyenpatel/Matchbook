# matchbook design

How matchbook works and why. Each major choice has a short decision record in
[decisions/](decisions/). Benchmark numbers are in [PERFORMANCE.md](PERFORMANCE.md) and the
wire formats in [PROTOCOL.md](PROTOCOL.md).

## Goals

- Correct **price-time priority** matching for limit, market, cancel and modify orders,
  plus IOC and FOK.
- A **deterministic** matching core: the same input sequence always produces the same output.
- Low, measured latency, with every optimization backed by a before/after benchmark.

## Architecture

```mermaid
flowchart LR
  C1[TCP client] --> GW
  C2[TCP client] --> GW
  subgraph server[matchbook_server]
    GW["Gateway thread<br/>poll() loop, decode, validate"]
    ME["Matching thread<br/>MatchingEngine: one OrderBook per symbol"]
    PUB["Publisher thread<br/>batch, sequence, snapshot"]
    GW -- "commands<br/>(SPSC ring)" --> ME
    ME -- "acks, rejects, fills<br/>(SPSC ring)" --> GW
    ME -- "level updates, trades<br/>(SPSC ring)" --> PUB
  end
  GW -- "replies (TCP)" --> C1
  GW -- "replies (TCP)" --> C2
  PUB -- "UDP multicast" --> S1[book_viewer / subscribers]
```

- **Gateway thread** (`src/net/gateway.cpp`): owns every TCP socket. It accepts connections,
  decodes messages, turns them into engine `Command`s, and writes replies.
- **Matching thread** (`src/app/server.cpp`, `include/matchbook/order_book.hpp`): owns the
  engine. Pops commands, runs them, pushes the resulting events to two output rings.
- **Publisher thread** (`src/net/md_publisher.cpp`): owns the UDP socket. Sequences and
  batches market data, sends periodic snapshots.

The threads share **nothing but three SPSC rings** and one "gateway is asleep" flag. A
`--single-thread` mode runs the same pieces on one thread, which is the baseline for the
threading speed-up in PERFORMANCE.md.

**Deviation from the original plan:** the spec had the publisher thread send acks and fills
back to clients. Instead they go back to the gateway thread, so exactly one thread ever
touches a TCP socket. Otherwise two threads would write the same socket, and a socket closed
by one thread could be reused by the OS for a new connection while the other is still writing
to it. See [0008](decisions/0008-threading-model.md).

## Core data structures

```mermaid
flowchart TB
  subgraph bids["Bids (array ladder, best = highest)"]
    L101["PriceLevel 101<br/>total 12, 2 orders"] --> O1["Order #4<br/>qty 5"] <--> O2["Order #9<br/>qty 7"]
    L100["PriceLevel 100<br/>total 3, 1 order"] --> O3["Order #2<br/>qty 3"]
  end
  IDX["Order index<br/>id → Order*"] -.-> O2
  IDX -.-> O3
```

| Structure | File | Purpose |
|-----------|------|---------|
| `Order` | `order.hpp` | 40-byte node: `prev`/`next` pointers (intrusive list), owning `level`, id, open quantity, side. |
| `PriceLevel` | `order.hpp` | FIFO queue (head = oldest) plus aggregate quantity and count. |
| `MapLevels` | `map_levels.hpp` | Baseline price index: `std::map<Price, PriceLevel>` per side. |
| `LadderLevels` | `ladder_levels.hpp` | Optimized price index: an array with one level per tick, plus a bitmap of non-empty levels. |
| `StdOrderIndex` | `order_index.hpp` | Baseline id index: `std::unordered_map<OrderId, Order*>`. |
| `FlatOrderIndex` | `flat_order_index.hpp` | Optimized id index: open addressing, linear probing, backward-shift delete. |
| `ObjectPool` | `object_pool.hpp` | Free-list allocator for `Order`s, carved from 4,096-slot chunks. |
| `SpscRing` | `spsc_ring.hpp` | Lock-free single-producer single-consumer queue between threads. |

`OrderBook<Config>` is a template over its building blocks, so all four combinations
(`BaselineConfig`, `LadderConfig`, `PooledConfig`, `FastConfig`) share one matching
implementation and are tested and benchmarked side by side. The server uses `FastConfig`.

### Complexity

L = price levels on one side, R = price range in ticks, n = live orders, k = orders filled.

| Operation | Baseline (`std::map`, `unordered_map`) | Fast (ladder, flat index, pool) |
|-----------|------|------|
| Add (rests, no match) | O(log L) + hash insert + `new` | O(1) |
| Cancel | O(1) unlink, O(log L) if the level empties | O(1); bitmap scan only if it was the best level |
| Modify, reduce quantity | O(1) | O(1) |
| Modify, new price | cancel + add | cancel + add |
| Match | O(k + levels emptied × log L) | O(k + levels emptied), plus a bitmap scan per emptied best level |
| Best bid / ask | O(1) | O(1) |
| Top N levels | O(N) | O(N + empty ticks skipped / 64) |
| Memory | O(n + L) | O(n + R) per book |

The bitmap scan is O(R / 64) in the worst case (a huge gap between the best level and the next
one), but it skips 64 empty ticks per instruction using count-leading/trailing-zeros, so in
practice it is a handful of instructions.

### Why an intrusive list gives O(1) cancel

A cancel arrives with an order id. The index maps id → `Order*` in O(1). Because the order
itself holds `prev` and `next`, unlinking it is four pointer writes: no search through the
level's queue, no allocation, no copying. With a `std::list` you would also need to store an
iterator; with a `std::vector` or `std::deque` you would have to shift elements.

## Matching rules

- **Price-time priority:** an incoming order trades against the best opposite price first, and
  within a price level, the oldest order first (the head of the FIFO).
- **Trade price** is always the resting (maker) order's price. The taker gets any price improvement.
- **Partial fills:** a partially filled maker keeps its place at the head of the queue.
- **Market orders** never rest: whatever is not filled is cancelled (`NoLiquidity`).
- **IOC** fills what it can and cancels the rest. **FOK** first checks that enough quantity
  exists at acceptable prices; if not, it is cancelled with no trades.
- **Modify** is cancel-replace with an exception: lowering the quantity at the same price keeps
  priority (the order only gets smaller, which cannot hurt anyone behind it). Changing the price
  or raising the quantity removes the order and re-enters it at the back; the re-entered order
  can trade if its new price crosses. See [0010](decisions/0010-modify-semantics.md).
- **Rejects** change nothing: unknown symbol, unknown order, zero quantity, price outside the
  symbol's range, duplicate or invalid (zero) order id, invalid enum values.

Every command produces events in a fixed order: `Accepted`/`Rejected`/`Modified`/`Cancelled`
first, then for each price level touched: its `Trade`s followed by one `LevelUpdate`; then the
remainder's `LevelUpdate` (if it rests) or `Cancelled` (if not); and finally `TopOfBook` if the
best bid or ask changed.

## Why integer prices

Prices are `int64_t` counts of ticks, never `double`. See [0002](decisions/0002-integer-prices.md).

- **Exactness:** binary floating point cannot represent most decimal prices. `0.1 + 0.2 != 0.3`
  in IEEE 754, so two orders at the "same" price might not compare equal.
- **Map keys and array indexes:** a price must be usable as a `std::map` key and as an array
  index (`price - min_price`). Integers make both exact and cheap.
- **Determinism:** integer arithmetic gives identical results on every compiler and CPU.
- Converting to a display price (ticks × tick size) happens only at the edges.

## Determinism

The matching core (`OrderBook`, `MatchingEngine`) does no I/O, starts no threads and never
reads a clock. **Time priority comes from arrival order**, not timestamps: the FIFO queue
order *is* the time order. As a result:

- The same command sequence always produces the same events. `replay` prints a checksum of
  all events to show this, and it is identical across all four book configurations.
- The core can be tested with plain function calls, and the differential fuzzer can compare
  it with a reference implementation event by event.

Timestamps, if needed, belong to the gateway (when a message arrived) and the publisher (when
it was sent), outside the core.

## Correctness strategy

1. **Unit tests** for each order type and edge case, run against all four configurations.
2. **Differential fuzzing** (`tests/fuzz_harness.hpp`): a slow, obviously correct
   `ReferenceBook` (sorted vectors, linear scans) runs the same seeded random command stream.
   Events and full book depth must match after every command. On a mismatch the harness
   prints the seed and step, so the failure reproduces exactly. 10 million events per
   configuration pass with no mismatch (`matchbook_fuzz --events 10000000`). The random
   generator is a custom xoshiro256** because `std::uniform_int_distribution` gives different
   results on different standard libraries, which would make seeds non-portable.
3. **Invariant checks** after every command in Debug builds (`MATCHBOOK_CHECK_INVARIANTS`):
   never crossed, levels non-empty and ordered, aggregate quantity and count equal the sum of
   their orders, every order in a level is in the index and the index holds nothing else.
4. **Sanitizers:** the whole suite runs under ASan+UBSan and TSan in CI.

## Threading model and memory ordering

### SPSC ring buffer

`SpscRing<T, N>` has exactly one producer thread and one consumer thread.

- The producer owns `tail_`; the consumer owns `head_`. Each index only increases, and the
  slot is `index & (N - 1)`, which is why N must be a power of two.
- **Push:** write the element into the slot, then `tail_.store(t + 1, release)`.
- **Pop:** `tail_.load(acquire)`, read the slot, then `head_.store(h + 1, release)`.
- **Why these orderings are enough:** a release store and an acquire load of the same atomic
  create a *happens-before* edge. Everything the producer wrote before the release (the
  element) is visible to the consumer after its acquire load sees the new tail. In the other
  direction, the producer's acquire load of `head_` guarantees the consumer has finished
  reading a slot before the producer overwrites it. Each thread reads its *own* index with
  `relaxed`, since no other thread writes it.
- No `seq_cst` is needed: there is no situation where both threads must agree on the order of
  writes to two *different* variables.
- **Cached indices:** the producer keeps a private copy of `head_` and re-reads the shared one
  only when the ring looks full; the consumer does the same with `tail_`. That makes the
  cross-core cache-line transfer happen about once per lap instead of on every operation.
- **False sharing:** `head_` (+ consumer cache) and `tail_` (+ producer cache) are on separate
  128-byte-aligned blocks, and the slots start on their own block. 128 bytes covers Apple
  Silicon's 128-byte cache lines and Intel's adjacent-line prefetcher.
- Verified by a two-thread test under TSan. As a check, changing the release/acquire pair to
  `relaxed` makes TSan report a data race in that test.

### Waking the gateway without a lost wake-up

The gateway thread blocks in `poll()` when it has nothing to do, so the matching thread must
wake it when replies are ready. It writes a byte to a pipe that the gateway polls, but only if
the gateway has announced it is going to sleep (a syscall per reply would be expensive). That
is the classic Dekker pattern, where each thread writes one variable and then reads the other:

```
gateway:  sleeping = true;   fence(seq_cst);  if (ring empty) poll(...)
matcher:  push to ring;      fence(seq_cst);  if (sleeping) write(pipe)
```

Without the `seq_cst` fences, each thread's read could be reordered before its own write
(store-load reordering, which x86 also allows). Then the gateway could see an empty ring *and*
the matcher could see `sleeping == false`, so nobody writes to the pipe and the reply waits.
With the fences, at least one of them must see the other's write. As a second line of defence
the poll timeout is 5 ms, so a missed wake-up could never hang a reply.

### Backpressure

If a ring is full, the producer spins (yielding the CPU) until there is room. The gateway keeps
draining the reply ring while it waits to push a command. Otherwise the matcher could be stuck
on a full reply ring while the gateway is stuck on a full command ring, and neither could move.

## Order ids and sessions

Clients pick their own 48-bit client order ids. The gateway builds the engine id as
`(session << 48) | client_order_id`. Different clients' ids never collide, and a reply is
routed to its session from the id alone, with no shared table between threads. See
[0007](decisions/0007-engine-order-ids.md).

## Market data

Level-2 incremental updates and trades go out over UDP (multicast on loopback by default),
batched up to 40 messages per datagram, each message with a sequence number. Snapshots of each
book are sent in the same sequenced stream every second, so a subscriber that joins late or
detects a gap resynchronizes at an exact point in the stream. See
[0009](decisions/0009-market-data-feed.md) and [PROTOCOL.md](PROTOCOL.md#market-data).

## Known limitations and future work

- **Self-trade prevention** is not implemented: a client's buy can match its own sell.
- **Cancel on disconnect** is not implemented: a disconnected client's orders stay on the book.
- **Event output** goes through `std::vector<Event>`, which the profile shows is now the single
  biggest cost in the matching path. A fixed-capacity buffer, or writing straight into the
  output ring, would remove it.
- **`poll()`** is O(connections) per call. `epoll` (Linux) or `kqueue` (macOS) behind the
  `Poller` interface would scale to thousands of clients.
- **No thread pinning or busy-polling** on dedicated cores, so tail latency depends on the OS
  scheduler (see the end-to-end table in PERFORMANCE.md).
- **No persistence or recovery:** a restart loses the book. A journal of input commands would
  allow rebuilding it, and determinism makes that replay exact.
- **No authentication or per-client limits** on the order entry port; it listens on loopback
  only by default.
- **The ladder needs a bounded price range per symbol**; a very wide range costs memory
  (40 bytes per tick per side).

## Build and tooling

- C++20, CMake 3.20+, with presets (CMake 3.25+) for one-command builds: `debug`, `release`,
  `asan` (ASan+UBSan), `tsan`.
- Dependencies: GoogleTest and Google Benchmark only, through `FetchContent`.
  See [0001](decisions/0001-build-system-and-dependencies.md).
- Strict warnings (`-Wall -Wextra -Wpedantic -Wconversion -Wshadow` and more) become errors
  in CI. clang-format and clang-tidy configs are checked in; CI enforces both on `src/`.
