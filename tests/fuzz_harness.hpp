#pragma once

// Differential fuzzing: run the same random command stream through OrderBook
// and ReferenceBook, and require identical events and identical book state
// after every command.

#include <cstdint>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "matchbook/order_book.hpp"
#include "matchbook/util/order_flow.hpp"
#include "matchbook/util/random.hpp"

#include "reference_book.hpp"

namespace matchbook::test {

inline std::string describe(const Command& c) {
  std::ostringstream s;
  s << "Command{type=" << int(c.type) << " side=" << int(c.side) << " ord=" << int(c.order_type)
    << " tif=" << int(c.tif) << " sym=" << c.symbol << " id=" << c.order_id << " px=" << c.price
    << " qty=" << c.quantity << "}";
  return s.str();
}

inline std::string describe(const Event& e) {
  std::ostringstream s;
  s << "Event{type=" << int(e.type) << " side=" << int(e.side) << " rej=" << int(e.reject_reason)
    << " cxl=" << int(e.cancel_reason) << " id=" << e.order_id << " maker=" << e.maker_order_id
    << " px=" << e.price << " qty=" << e.quantity << " ask_px=" << e.ask_price
    << " ask_qty=" << e.ask_quantity << " maker_rem=" << e.maker_remaining
    << " taker_rem=" << e.taker_remaining << "}";
  return s.str();
}

/// Picks flow parameters from the seed so different seeds explore different
/// regimes: tiny price ranges (lots of boundary hits), deep books, heavy cancels.
inline util::FlowParams params_for_seed(std::uint64_t seed) {
  util::Rng r(seed ^ 0xabcdefULL);
  util::FlowParams p;
  switch (r.below(3)) {
    case 0:  // narrow range: constant crossing and range rejects
      p.min_price = 1;
      p.max_price = 40;
      p.start_mid = 20;
      p.depth_ticks = 6;
      p.cross_ticks = 4;
      break;
    case 1:  // typical
      p.min_price = 1;
      p.max_price = 2000;
      p.start_mid = 1000;
      p.depth_ticks = 25;
      p.cross_ticks = 3;
      break;
    default:  // deep, passive book with small quantities
      p.min_price = 500;
      p.max_price = 1500;
      p.start_mid = 1000;
      p.depth_ticks = 60;
      p.cross_ticks = 1;
      p.max_qty = 10;
      p.pct_cancel = 15;
      break;
  }
  return p;
}

struct FuzzResult {
  std::uint64_t commands = 0;
  std::uint64_t events_checked = 0;
  std::optional<std::string> failure;
};

/// Runs up to `commands` random commands, stopping early once `max_events`
/// engine events have been compared (0 = no event limit). Full invariant checks
/// run every `invariant_every` commands (1 = after every command).
template <class Config>
FuzzResult run_differential(std::uint64_t seed, std::uint64_t commands,
                            std::uint64_t invariant_every = 1, std::uint64_t max_events = 0) {
  const util::FlowParams params = params_for_seed(seed);
  const SymbolConfig cfg{params.min_price, params.max_price};
  OrderBook<Config> book(params.symbol, cfg);
  ReferenceBook ref(params.symbol, cfg);
  util::OrderFlow flow(seed, params);
  std::vector<Event> got;
  std::vector<Event> want;
  FuzzResult result;

  auto fail = [&](std::uint64_t step, const Command& c, const std::string& what) {
    std::ostringstream s;
    s << "seed=" << seed << " step=" << step << " " << describe(c) << ": " << what;
    result.failure = s.str();
    return result;
  };

  for (std::uint64_t step = 0; step < commands; ++step) {
    if (max_events != 0 && result.events_checked >= max_events) {
      break;
    }
    const Command c = flow.next();
    got.clear();
    want.clear();
    book.process(c, got);
    ref.process(c, want);
    result.events_checked += got.size();
    ++result.commands;
    if (got != want) {
      std::ostringstream s;
      s << "event mismatch\n  got:\n";
      for (const auto& e : got) {
        s << "    " << describe(e) << "\n";
      }
      s << "  want:\n";
      for (const auto& e : want) {
        s << "    " << describe(e) << "\n";
      }
      return fail(step, c, s.str());
    }
    constexpr std::size_t kAll = 1U << 20U;
    if (book.depth(Side::kBuy, kAll) != ref.depth(Side::kBuy, kAll) ||
        book.depth(Side::kSell, kAll) != ref.depth(Side::kSell, kAll) ||
        book.order_count() != ref.order_count()) {
      return fail(step, c, "book state mismatch");
    }
    if (invariant_every != 0 && step % invariant_every == 0) {
      std::string why;
      if (!book.check_invariants(&why)) {
        return fail(step, c, "invariant violated: " + why);
      }
    }
  }
  std::string why;
  if (!book.check_invariants(&why)) {
    return fail(result.commands, Command{}, "invariant violated at end: " + why);
  }
  return result;
}

}  // namespace matchbook::test
