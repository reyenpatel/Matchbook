# matchbook

A limit order book and matching engine in C++20. It matches orders with
price-time priority, accepts orders from clients over TCP using a compact binary
protocol, and publishes level-2 market data over UDP multicast with sequence
numbers and gap recovery. The matching core is deterministic and has no I/O.
It is checked against a reference implementation by a differential fuzzer
(10 million events per configuration, no mismatches) and benchmarked at each
optimization step.

![Demo: server, loadgen and book_viewer](docs/media/demo.gif)

<sub>Rendered frame by frame from the real terminal output of `matchbook_server`, `book_viewer`
and `loadgen` on the cloud machine below.</sub>

## Headline numbers

Measured on a shared cloud VM (Intel Xeon @ 2.10GHz, 4 vCPUs, Linux, GCC 13 `-O3`). See
[docs/PERFORMANCE.md](docs/PERFORMANCE.md) for the method, raw results and every intermediate step.

| What | Result |
|------|--------|
| Matching core, realistic mixed order flow | **48.9 ns per command** (≈20M commands/s on one core), down from 116.0 ns for the `std::map` baseline |
| Cancel | 84.1 → 40.5 ns |
| Sweep 10 price levels | 681 → 288 ns |
| End to end over TCP, 4 clients, threaded server | **3.38M requests/s** peak; at 10k requests/s, p50 send-to-ack latency **12.3 µs** |
| Differential fuzzing | 10,000,000 events × 4 book configurations, 0 mismatches |

## Features

- **Order types:** limit, market, cancel, modify (cancel-replace), with GTC, IOC and FOK.
- **Price-time priority**, partial fills, trades at the resting price, multiple symbols.
- **Rejects** with reason codes: unknown symbol or order, zero quantity, price out of range,
  duplicate or invalid order id, invalid field values.
- **Binary TCP order entry:** fixed-size little-endian messages with sequence numbers,
  a non-blocking `poll()` event loop, and malformed input or a slow client disconnects only that client.
- **Market data:** sequenced level-2 updates and trades over UDP multicast, batched up to 40
  per datagram, with in-band snapshots so subscribers recover from gaps.
- **Three-thread server:** gateway, matching and publisher threads joined by lock-free SPSC
  ring buffers; also a single-threaded mode for comparison.
- **Tools:** `loadgen` (rate-controlled load with latency histograms), `replay` (reproducible
  runs from CSV, with an event checksum), `book_viewer` (live terminal view of the feed).

## Architecture

```mermaid
flowchart LR
  C[TCP clients] -->|orders| GW["Gateway thread<br/>poll() loop, decode"]
  GW -->|SPSC ring| ME["Matching thread<br/>one OrderBook per symbol"]
  ME -->|SPSC ring: acks, fills| GW
  GW -->|replies| C
  ME -->|SPSC ring: L2 updates, trades| PUB["Publisher thread<br/>batch, sequence, snapshot"]
  PUB -->|UDP multicast| S[book_viewer / subscribers]
```

## Design highlights

- **O(1) cancel:** orders form an intrusive doubly linked FIFO per price level, and a hash
  index maps order id → `Order*`, so a cancel is one lookup and four pointer writes.
- **Array price ladder** instead of `std::map`: a price maps to its level with one subtraction.
  A bitmap of non-empty levels finds the next best price 64 ticks per instruction.
- **No allocation on the hot path:** orders come from a free-list object pool, and the order
  index is an open-addressing table (linear probing, backward-shift delete) pre-sized at startup.
- **Deterministic core:** no clock, threads or I/O. Time priority is arrival order, so
  `replay` produces the same event checksum on every run and every book configuration.
- **One template, four configurations** (`baseline`, `ladder`, `pooled`, `fast`): the same
  matching code over different data structures, so each optimization is measured in isolation
  and fuzzed against the same reference book.
- **Lock-free SPSC rings** with acquire/release publication, cached opposite indices and
  128-byte padding against false sharing. A `seq_cst` fence handshake wakes a sleeping gateway
  without lost wake-ups.
- **Integer prices** (`int64_t` ticks): exact, comparable, usable as array indexes.

The details, complexity table and memory-ordering argument are in
[docs/DESIGN.md](docs/DESIGN.md). Decisions are recorded in [docs/decisions/](docs/decisions/).

## Building

Requirements: a C++20 compiler (Clang 16+, GCC 13+ or AppleClang) and CMake 3.25+.
GoogleTest and Google Benchmark are downloaded automatically at configure time. On macOS:
`brew install cmake`.

Each preset configures, builds and runs the tests in one command:

```sh
cmake --workflow --preset debug     # Debug build + tests (invariants checked after every command)
cmake --workflow --preset release   # Release build + tests + benchmarks
cmake --workflow --preset asan      # AddressSanitizer + UndefinedBehaviorSanitizer
cmake --workflow --preset tsan      # ThreadSanitizer
```

## Running

```sh
# Terminal 1: the server (order entry on TCP 9000, market data on 239.255.0.1:30001)
./build/release/src/app/matchbook_server

# Terminal 2: live view of symbol 0's book from the market data feed
./build/release/tools/book_viewer --symbol 0

# Terminal 3: 50,000 orders per second for 10 seconds, with a latency report
./build/release/tools/loadgen --rate 50000 --duration 10
```

If multicast does not work on your machine, run the server with `--md-group 127.0.0.1` and the
viewer with `--group 127.0.0.1` to use plain UDP instead.

Reproducible runs without the network:

```sh
./build/release/tools/replay --generate 2000000 --seed 1 --out orders.csv
./build/release/tools/replay orders.csv --config fast       # prints throughput and an event checksum
./build/release/tools/replay orders.csv --config baseline   # same checksum
```

## Testing

- `ctest --preset debug`: about 180 tests. They cover every order type and edge case, the
  protocol codecs, the ring buffer under two threads, market data gap recovery, and end-to-end
  runs of the real server over TCP in both threading modes.
- `./build/release/tests/matchbook_fuzz --events 10000000`: the differential fuzzer. It prints
  the seed and step of any mismatch so it can be reproduced.
- CI (GitHub Actions) builds with GCC and Clang in Debug and Release, runs ASan+UBSan and TSan
  builds, builds on macOS, and checks clang-format and clang-tidy.

## Benchmarking

```sh
scripts/bench.sh                # microbenchmarks, 5 repetitions, JSON saved to bench/results/
scripts/e2e_bench.sh threaded   # server + loadgen at several rates
scripts/e2e_bench.sh single     # same, single-threaded server
```

## Repository layout

```
include/matchbook/   public headers: order book, data structures, protocol, server
src/core/            matching engine library (no I/O, no threads)
src/net/             protocol codecs, sockets, poll() loop, gateway, market data
src/app/             server wiring (threads, rings) and matchbook_server main
tools/               loadgen, replay, book_viewer
tests/               unit, fuzz, protocol, concurrency and end-to-end tests
bench/               Google Benchmark microbenchmarks and saved results
docs/                DESIGN, PROTOCOL, PERFORMANCE, decision records
```

## Limitations

No self-trade prevention, no cancel-on-disconnect, no persistence, and `poll()` rather than
`epoll`/`kqueue`. See [Known limitations](docs/DESIGN.md#known-limitations-and-future-work).
