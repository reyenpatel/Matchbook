// Placeholder benchmark that proves Google Benchmark is wired up.
// Real order book benchmarks arrive in Milestone 6.
#include <benchmark/benchmark.h>

#include "matchbook/version.hpp"

namespace {

void BM_Version(benchmark::State& state) {
  for (auto _ : state) {
    benchmark::DoNotOptimize(matchbook::version());
  }
}
BENCHMARK(BM_Version);

}  // namespace
