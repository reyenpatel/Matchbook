#pragma once

// Helpers that build Event values, so every producer fills fields the same way.

#include "matchbook/types.hpp"

namespace matchbook::events {

[[nodiscard]] constexpr Event accepted(SymbolId sym, OrderId id, Side side, Price price,
                                       Quantity qty) noexcept {
  Event e{};
  e.type = EventType::kAccepted;
  e.symbol = sym;
  e.order_id = id;
  e.side = side;
  e.price = price;
  e.quantity = qty;
  return e;
}

[[nodiscard]] constexpr Event rejected(SymbolId sym, OrderId id, RejectReason reason) noexcept {
  Event e{};
  e.type = EventType::kRejected;
  e.symbol = sym;
  e.order_id = id;
  e.reject_reason = reason;
  return e;
}

[[nodiscard]] constexpr Event trade(SymbolId sym, OrderId taker, OrderId maker, Side taker_side,
                                    Price price, Quantity qty, Quantity taker_remaining,
                                    Quantity maker_remaining) noexcept {
  Event e{};
  e.type = EventType::kTrade;
  e.symbol = sym;
  e.order_id = taker;
  e.maker_order_id = maker;
  e.side = taker_side;
  e.price = price;
  e.quantity = qty;
  e.taker_remaining = taker_remaining;
  e.maker_remaining = maker_remaining;
  return e;
}

[[nodiscard]] constexpr Event cancelled(SymbolId sym, OrderId id, Side side, Quantity qty,
                                        CancelReason reason) noexcept {
  Event e{};
  e.type = EventType::kCancelled;
  e.symbol = sym;
  e.order_id = id;
  e.side = side;
  e.quantity = qty;
  e.cancel_reason = reason;
  return e;
}

[[nodiscard]] constexpr Event modified(SymbolId sym, OrderId id, Side side, Price price,
                                       Quantity qty) noexcept {
  Event e{};
  e.type = EventType::kModified;
  e.symbol = sym;
  e.order_id = id;
  e.side = side;
  e.price = price;
  e.quantity = qty;
  return e;
}

[[nodiscard]] constexpr Event level_update(SymbolId sym, Side side, Price price,
                                           std::uint64_t qty) noexcept {
  Event e{};
  e.type = EventType::kLevelUpdate;
  e.symbol = sym;
  e.side = side;
  e.price = price;
  e.quantity = qty;
  return e;
}

[[nodiscard]] constexpr Event top_of_book(SymbolId sym, LevelView bid, LevelView ask) noexcept {
  Event e{};
  e.type = EventType::kTopOfBook;
  e.symbol = sym;
  e.price = bid.price;
  e.quantity = bid.quantity;
  e.ask_price = ask.price;
  e.ask_quantity = ask.quantity;
  return e;
}

}  // namespace matchbook::events
