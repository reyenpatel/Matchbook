#pragma once

// Shared helpers for order book tests.

#include <vector>

#include "matchbook/types.hpp"

namespace matchbook::test {

inline constexpr SymbolId kSym = 7;

inline Command limit(OrderId id, Side side, Price price, Quantity qty,
                     TimeInForce tif = TimeInForce::kGtc) {
  return Command{CommandType::kNew, side, OrderType::kLimit, tif, kSym, id, price, qty};
}

inline Command market(OrderId id, Side side, Quantity qty, TimeInForce tif = TimeInForce::kIoc) {
  return Command{CommandType::kNew, side, OrderType::kMarket, tif, kSym, id, 0, qty};
}

inline Command cancel(OrderId id) {
  Command c{};
  c.type = CommandType::kCancel;
  c.symbol = kSym;
  c.order_id = id;
  return c;
}

inline Command modify(OrderId id, Price price, Quantity qty) {
  Command c{};
  c.type = CommandType::kModify;
  c.symbol = kSym;
  c.order_id = id;
  c.price = price;
  c.quantity = qty;
  return c;
}

/// Returns only the events of one type.
inline std::vector<Event> only(const std::vector<Event>& evs, EventType type) {
  std::vector<Event> out;
  for (const Event& e : evs) {
    if (e.type == type) {
      out.push_back(e);
    }
  }
  return out;
}

}  // namespace matchbook::test
