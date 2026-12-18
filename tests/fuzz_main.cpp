// matchbook_fuzz: long-running differential fuzzer.
//
//   matchbook_fuzz [--events N] [--seed S] [--seeds K] [--check-every M]
//
// Runs K seeds starting at S, each until it has produced N/K engine events
// (each event is compared against the reference book), for every book
// configuration. Prints the seed and step on the first mismatch.

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "matchbook/order_book.hpp"

#include "fuzz_harness.hpp"

namespace {

struct Options {
  std::uint64_t events = 10'000'000;
  std::uint64_t seed = 1;
  std::uint64_t seeds = 20;
  std::uint64_t check_every = 1000;
};

template <class Config>
bool run_config(const char* name, const Options& opt) {
  const auto start = std::chrono::steady_clock::now();
  std::uint64_t total_events = 0;
  std::uint64_t total_commands = 0;
  const std::uint64_t per_seed = opt.events / opt.seeds;
  for (std::uint64_t s = opt.seed; s < opt.seed + opt.seeds; ++s) {
    const auto r =
        matchbook::test::run_differential<Config>(s, UINT64_MAX, opt.check_every, per_seed);
    total_events += r.events_checked;
    total_commands += r.commands;
    if (r.failure) {
      std::fprintf(stderr, "[%s] MISMATCH %s\n", name, r.failure->c_str());
      return false;
    }
  }
  const double secs =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  std::printf("[%s] OK: %llu commands, %llu events, seeds %llu..%llu, %.1f s\n", name,
              static_cast<unsigned long long>(total_commands),
              static_cast<unsigned long long>(total_events),
              static_cast<unsigned long long>(opt.seed),
              static_cast<unsigned long long>(opt.seed + opt.seeds - 1), secs);
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  Options opt;
  for (int i = 1; i + 1 < argc; i += 2) {
    const std::uint64_t v = std::strtoull(argv[i + 1], nullptr, 10);
    if (std::strcmp(argv[i], "--events") == 0) {
      opt.events = v;
    } else if (std::strcmp(argv[i], "--seed") == 0) {
      opt.seed = v;
    } else if (std::strcmp(argv[i], "--seeds") == 0) {
      opt.seeds = v == 0 ? 1 : v;
    } else if (std::strcmp(argv[i], "--check-every") == 0) {
      opt.check_every = v;
    } else {
      std::fprintf(stderr, "unknown option %s\n", argv[i]);
      return 2;
    }
  }
  bool ok = run_config<matchbook::BaselineConfig>("baseline", opt);
  ok = ok && run_config<matchbook::LadderConfig>("ladder", opt);
  ok = ok && run_config<matchbook::PooledConfig>("pooled", opt);
  ok = ok && run_config<matchbook::FastConfig>("fast", opt);
  return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
