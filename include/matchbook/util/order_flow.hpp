#pragma once

// OrderFlow: a seeded generator of realistic random commands for one symbol.
// Used by the fuzz tester, benchmarks, replay file generation and loadgen.
//
// Prices random-walk around a mid price. Most limit orders rest near the
// touch, some cross the spread and trade. Cancels and modifies target recently
// issued ids (some of which have already filled, which exercises rejects).

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "matchbook/types.hpp"
#include "matchbook/util/random.hpp"

namespace matchbook::util {

struct FlowParams {
  SymbolId symbol = 0;
  Price min_price = 1;
  Price max_price = 2000;
  Price start_mid = 1000;
  Price depth_ticks = 20;  ///< How far from mid passive orders are placed.
  Price cross_ticks = 3;   ///< How far through mid aggressive limit orders reach.
  Quantity max_qty = 100;
  // Command mix in percent; the remainder after these is invalid input.
  unsigned pct_limit = 55;
  unsigned pct_market = 5;
  unsigned pct_cancel = 25;
  unsigned pct_modify = 12;
  // Time in force mix for limit orders, in percent.
  unsigned pct_ioc = 5;
  unsigned pct_fok = 3;
  std::size_t recent_ids = 1024;  ///< How many recent ids cancels and modifies pick from.
};

class OrderFlow {
 public:
  OrderFlow(std::uint64_t seed, FlowParams params)
      : rng_(seed), p_(params), mid_(params.start_mid) {
    recent_.reserve(p_.recent_ids);
  }

  Command next() {
    if (rng_.chance(10)) {
      mid_ = std::clamp<Price>(mid_ + rng_.between(-1, 1), p_.min_price + p_.depth_ticks,
                               p_.max_price - p_.depth_ticks);
    }
    const auto roll = static_cast<unsigned>(rng_.below(100));
    const unsigned limit_edge = p_.pct_limit;
    const unsigned market_edge = limit_edge + p_.pct_market;
    const unsigned cancel_edge = market_edge + p_.pct_cancel;
    const unsigned modify_edge = cancel_edge + p_.pct_modify;
    if (roll < limit_edge) {
      return new_order(OrderType::kLimit);
    }
    if (roll < market_edge) {
      return new_order(OrderType::kMarket);
    }
    if (roll < cancel_edge && !recent_.empty()) {
      return cancel();
    }
    if (roll < modify_edge && !recent_.empty()) {
      return modify();
    }
    if (roll < modify_edge) {
      return new_order(OrderType::kLimit);  // nothing to cancel or modify yet
    }
    return invalid();
  }

  [[nodiscard]] OrderId last_id() const noexcept { return next_id_ - 1; }

 private:
  Quantity qty() { return static_cast<Quantity>(1 + rng_.below(p_.max_qty)); }

  Price limit_price(Side side) {
    const Price off = rng_.between(-p_.cross_ticks, p_.depth_ticks);
    const Price px = side == Side::kBuy ? mid_ - off : mid_ + off;
    return std::clamp(px, p_.min_price, p_.max_price);
  }

  void remember(OrderId id) {
    if (recent_.size() < p_.recent_ids) {
      recent_.push_back(id);
    } else {
      recent_[rng_.below(recent_.size())] = id;
    }
  }

  OrderId pick_recent(bool remove) {
    const std::size_t i = rng_.below(recent_.size());
    const OrderId id = recent_[i];
    if (remove) {
      recent_[i] = recent_.back();
      recent_.pop_back();
    }
    return id;
  }

  Command new_order(OrderType type) {
    Command c{};
    c.type = CommandType::kNew;
    c.symbol = p_.symbol;
    c.order_id = next_id_++;
    c.side = rng_.chance(50) ? Side::kBuy : Side::kSell;
    c.order_type = type;
    c.quantity = qty();
    if (type == OrderType::kLimit) {
      c.price = limit_price(c.side);
      const auto t = static_cast<unsigned>(rng_.below(100));
      c.tif = TimeInForce::kGtc;
      if (t < p_.pct_ioc) {
        c.tif = TimeInForce::kIoc;
      } else if (t < p_.pct_ioc + p_.pct_fok) {
        c.tif = TimeInForce::kFok;
      }
      if (c.tif == TimeInForce::kGtc) {
        remember(c.order_id);
      }
    } else {
      c.tif = rng_.chance(10) ? TimeInForce::kFok : TimeInForce::kIoc;
    }
    return c;
  }

  Command cancel() {
    Command c{};
    c.type = CommandType::kCancel;
    c.symbol = p_.symbol;
    c.order_id = pick_recent(true);
    return c;
  }

  Command modify() {
    Command c{};
    c.type = CommandType::kModify;
    c.symbol = p_.symbol;
    c.order_id = pick_recent(false);
    c.side = rng_.chance(50) ? Side::kBuy : Side::kSell;  // ignored by the engine
    c.quantity = qty();
    c.price = rng_.chance(50) ? limit_price(c.side) : mid_;
    return c;
  }

  Command invalid() {
    Command c = new_order(OrderType::kLimit);
    switch (rng_.below(6)) {
      case 0:
        c.quantity = 0;
        break;
      case 1:
        c.order_id = 0;
        break;
      case 2:
        c.price = p_.max_price + 1 + rng_.between(0, 5);
        break;
      case 3:
        c.price = p_.min_price - 1 - rng_.between(0, 5);
        break;
      case 4:
        if (!recent_.empty()) {
          c.order_id = pick_recent(false);  // duplicate id if still live
        }
        break;
      default:
        // Deliberately out of range, to exercise the engine's enum validation.
        c.tif = static_cast<TimeInForce>(
            3 + rng_.below(5));  // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange)
        break;
    }
    return c;
  }

  Rng rng_;
  FlowParams p_;
  Price mid_;
  OrderId next_id_ = 1;
  std::vector<OrderId> recent_;
};

}  // namespace matchbook::util
