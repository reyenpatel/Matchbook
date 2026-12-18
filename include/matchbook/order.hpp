#pragma once

// Order and PriceLevel: the intrusive FIFO queue at the heart of the book.
//
// Each Order carries its own prev/next pointers ("intrusive" linked list), so
// removing an order we already hold a pointer to is O(1): no search, no
// allocation. A PriceLevel is the FIFO queue of orders at one price plus the
// aggregate quantity, so level-2 queries never walk the queue.

#include <cstdint>

#include "matchbook/types.hpp"

namespace matchbook {

struct PriceLevel;

// 40 bytes. The price is not stored: it is level->price, which every path that
// needs it already has to touch. Dropping it shrank Order from 48 to 40 bytes.
struct Order {
  Order* prev = nullptr;
  Order* next = nullptr;
  PriceLevel* level = nullptr;  ///< The level this order rests in (and so its price).
  OrderId id = 0;
  Quantity remaining = 0;  ///< Open (unfilled) quantity.
  Side side = Side::kBuy;

  [[nodiscard]] Price price() const noexcept;
};

struct PriceLevel {
  Price price = 0;
  std::uint64_t total_quantity = 0;  ///< Sum of `remaining` over all orders in the queue.
  std::uint32_t order_count = 0;
  Order* head = nullptr;  ///< Oldest order: first to trade (time priority).
  Order* tail = nullptr;  ///< Newest order.

  [[nodiscard]] bool empty() const noexcept { return head == nullptr; }

  [[nodiscard]] LevelView view() const noexcept { return {price, total_quantity, order_count}; }

  /// Appends an order at the back of the queue. O(1).
  void push_back(Order* o) noexcept {
    o->level = this;
    o->prev = tail;
    o->next = nullptr;
    if (tail != nullptr) {
      tail->next = o;
    } else {
      head = o;
    }
    tail = o;
    total_quantity += o->remaining;
    ++order_count;
  }

  /// Unlinks an order from anywhere in the queue. O(1).
  void remove(Order* o) noexcept {
    if (o->prev != nullptr) {
      o->prev->next = o->next;
    } else {
      head = o->next;
    }
    if (o->next != nullptr) {
      o->next->prev = o->prev;
    } else {
      tail = o->prev;
    }
    total_quantity -= o->remaining;
    --order_count;
    o->prev = o->next = nullptr;
    o->level = nullptr;
  }

  /// Reduces an order's open quantity in place, keeping its queue position. O(1).
  void reduce(Order* o, Quantity by) noexcept {
    o->remaining -= by;
    total_quantity -= by;
  }
};

inline Price Order::price() const noexcept {
  return level->price;
}

static_assert(sizeof(Order) == 40);

}  // namespace matchbook
