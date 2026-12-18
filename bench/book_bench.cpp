// Order book microbenchmarks.
//
// Each benchmark builds a fresh book (untimed), then times a batch of
// kBatch commands. Google Benchmark reports items_per_second; the
// "ns/op" counter is the average time per command.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <benchmark/benchmark.h>

#include "matchbook/order_book.hpp"
#include "matchbook/types.hpp"
#include "matchbook/util/order_flow.hpp"
#include "matchbook/util/random.hpp"

namespace matchbook {
namespace {

constexpr std::size_t kBatch = 1U << 14U;  // commands timed per iteration
constexpr SymbolConfig kBenchSymbol{1, 200'000, 1U << 15U};
constexpr Price kMid = 100'000;

Command limit(OrderId id, Side side, Price price, Quantity qty) {
  return Command{CommandType::kNew, side, OrderType::kLimit, TimeInForce::kGtc, 0, id, price, qty};
}

Command cancel(OrderId id) {
  Command c{};
  c.type = CommandType::kCancel;
  c.order_id = id;
  return c;
}

Command modify(OrderId id, Price price, Quantity qty) {
  Command c{};
  c.type = CommandType::kModify;
  c.order_id = id;
  c.price = price;
  c.quantity = qty;
  return c;
}

/// A benchmark scenario: commands to set the book up (untimed) and commands to time.
struct Scenario {
  std::vector<Command> setup;
  std::vector<Command> timed;
};

template <class Config>
void run(benchmark::State& state, const Scenario& sc) {
  std::vector<Event> out;
  out.reserve(1024);
  for (auto _ : state) {
    state.PauseTiming();
    auto book = std::make_unique<OrderBook<Config>>(0, kBenchSymbol);
    for (const Command& c : sc.setup) {
      out.clear();
      book->process(c, out);
    }
    state.ResumeTiming();
    for (const Command& c : sc.timed) {
      out.clear();
      book->process(c, out);
      benchmark::DoNotOptimize(out.data());
    }
    benchmark::ClobberMemory();
    state.PauseTiming();
    book.reset();  // destruction is not timed
    state.ResumeTiming();
  }
  const auto ops =
      static_cast<std::int64_t>(state.iterations()) * static_cast<std::int64_t>(sc.timed.size());
  state.SetItemsProcessed(ops);
  state.counters["ns/op"] = benchmark::Counter(
      static_cast<double>(ops), benchmark::Counter::kIsRate | benchmark::Counter::kInvert);
}

/// Passive buy orders spread over 1000 ticks below a resting ask wall: no matching.
Scenario add_no_match() {
  Scenario sc;
  util::Rng rng(1);
  sc.setup.push_back(limit(1, Side::kSell, kMid + 1, 1));
  for (std::size_t i = 0; i < kBatch; ++i) {
    sc.timed.push_back(limit(100 + i, Side::kBuy, kMid - rng.between(0, 999),
                             static_cast<Quantity>(1 + rng.below(100))));
  }
  return sc;
}

/// Each buy fully fills exactly one resting sell at a single deep price level.
Scenario match_one_level() {
  Scenario sc;
  for (std::size_t i = 0; i < kBatch; ++i) {
    sc.setup.push_back(limit(1 + i, Side::kSell, kMid, 10));
  }
  for (std::size_t i = 0; i < kBatch; ++i) {
    sc.timed.push_back(limit(1'000'000 + i, Side::kBuy, kMid, 10));
  }
  return sc;
}

/// Each buy sweeps 10 price levels (one order per level) and empties them.
Scenario sweep_levels() {
  constexpr std::size_t kSweeps = kBatch / 16;
  constexpr Price kLevels = 10;
  Scenario sc;
  OrderId id = 1;
  for (std::size_t i = 0; i < kSweeps; ++i) {
    for (Price l = 0; l < kLevels; ++l) {
      sc.setup.push_back(
          limit(id++, Side::kSell, kMid + (static_cast<Price>(i) * kLevels) + l, 10));
    }
  }
  for (std::size_t i = 0; i < kSweeps; ++i) {
    const Price top = kMid + (static_cast<Price>(i) * kLevels) + kLevels - 1;
    sc.timed.push_back(limit(id++, Side::kBuy, top, 10 * kLevels));
  }
  return sc;
}

/// Resting orders over 1000 ticks, cancelled in random order.
Scenario cancel_random() {
  Scenario sc;
  util::Rng rng(2);
  std::vector<OrderId> ids;
  for (std::size_t i = 0; i < kBatch; ++i) {
    const OrderId id = 1 + i;
    sc.setup.push_back(limit(id, Side::kBuy, kMid - rng.between(0, 999), 10));
    ids.push_back(id);
  }
  for (std::size_t i = ids.size(); i > 1; --i) {  // Fisher-Yates shuffle
    std::swap(ids[i - 1], ids[rng.below(i)]);
  }
  for (OrderId id : ids) {
    sc.timed.push_back(cancel(id));
  }
  return sc;
}

/// Quantity reductions at the same price: keeps queue position.
Scenario modify_reduce() {
  Scenario sc;
  util::Rng rng(3);
  std::vector<Price> prices;
  for (std::size_t i = 0; i < kBatch; ++i) {
    prices.push_back(kMid - rng.between(0, 999));
    sc.setup.push_back(limit(1 + i, Side::kBuy, prices.back(), 100));
  }
  for (std::size_t i = 0; i < kBatch; ++i) {
    sc.timed.push_back(modify(1 + i, prices[i], 50));
  }
  return sc;
}

/// Price changes: the order moves to a new level and loses priority.
Scenario modify_price() {
  Scenario sc;
  util::Rng rng(4);
  for (std::size_t i = 0; i < kBatch; ++i) {
    sc.setup.push_back(limit(1 + i, Side::kBuy, kMid - rng.between(0, 999), 100));
  }
  for (std::size_t i = 0; i < kBatch; ++i) {
    sc.timed.push_back(modify(1 + i, kMid - rng.between(0, 999), 100));
  }
  return sc;
}

/// Realistic mixed flow from util::OrderFlow (limits, markets, cancels, modifies,
/// some invalid input) after a warm-up that builds a populated book.
Scenario mixed_flow() {
  util::FlowParams p;
  p.min_price = kBenchSymbol.min_price;
  p.max_price = kBenchSymbol.max_price;
  p.start_mid = kMid;
  p.depth_ticks = 50;
  util::OrderFlow flow(5, p);
  Scenario sc;
  for (std::size_t i = 0; i < 4 * kBatch; ++i) {
    sc.setup.push_back(flow.next());
  }
  for (std::size_t i = 0; i < kBatch; ++i) {
    sc.timed.push_back(flow.next());
  }
  return sc;
}

template <class Config>
void register_all(const std::string& name) {
  struct Entry {
    const char* label;
    Scenario (*make)();
  };
  static const Entry entries[] = {
      {"AddNoMatch", add_no_match},       {"MatchOneLevel", match_one_level},
      {"SweepTenLevels", sweep_levels},   {"Cancel", cancel_random},
      {"ModifyReduceQty", modify_reduce}, {"ModifyPrice", modify_price},
      {"MixedFlow", mixed_flow},
  };
  for (const Entry& e : entries) {
    auto sc = std::make_shared<Scenario>(e.make());
    benchmark::RegisterBenchmark(std::string(e.label) + "/" + name, [sc](benchmark::State& st) {
      run<Config>(st, *sc);
    })->Unit(benchmark::kMicrosecond);
  }
}

}  // namespace
}  // namespace matchbook

int main(int argc, char** argv) {
  benchmark::AddCustomContext("compiler", MATCHBOOK_COMPILER);
  benchmark::AddCustomContext("build_type", MATCHBOOK_BUILD_TYPE);
  benchmark::AddCustomContext("cxx_flags", MATCHBOOK_CXX_FLAGS);
  matchbook::register_all<matchbook::BaselineConfig>("baseline");
  matchbook::register_all<matchbook::LadderConfig>("ladder");
  matchbook::register_all<matchbook::PooledConfig>("pooled");
  matchbook::register_all<matchbook::FastConfig>("fast");
  benchmark::Initialize(&argc, argv);
  if (benchmark::ReportUnrecognizedArguments(argc, argv)) {
    return 1;
  }
  benchmark::RunSpecifiedBenchmarks();
  benchmark::Shutdown();
  return 0;
}
