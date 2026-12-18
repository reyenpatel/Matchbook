# matchbook

A limit order book and matching engine in modern C++20. It matches orders with
price-time priority, takes orders over TCP using a compact binary protocol, and
publishes market data to subscribers.

> **Status:** early development (Milestone 1 of 12: project setup).
> Features and benchmark numbers will be listed here as they land.

## Building

Requirements: a C++20 compiler (Clang 16+ or GCC 13+, AppleClang on macOS) and
CMake 3.25+ (needed for presets; the project itself needs 3.20+).
GoogleTest and Google Benchmark are downloaded automatically at configure time.

Each preset configures, builds and tests in one command:

```sh
cmake --workflow --preset debug     # Debug build + tests
cmake --workflow --preset release   # Release build + tests + benchmarks
cmake --workflow --preset asan      # AddressSanitizer + UndefinedBehaviorSanitizer
cmake --workflow --preset tsan      # ThreadSanitizer
```

Build output goes to `build/<preset>/`. To run the benchmarks after a release build:

```sh
./build/release/bench/matchbook_bench
```

## Code style

```sh
git ls-files '*.cpp' '*.hpp' | xargs clang-format -i   # format
run-clang-tidy -p build/debug "$PWD/src/"               # static analysis
```

## Repository layout

```
include/matchbook/   public headers
src/core/            order book and matching (no I/O, no threads)
tests/               unit tests (GoogleTest)
bench/               microbenchmarks (Google Benchmark)
cmake/               build helpers: warnings, sanitizers, dependencies
docs/                design notes and decision records
```

## Documentation

- [Design](docs/DESIGN.md)
- [Decision records](docs/decisions/)
