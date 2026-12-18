#pragma once

// Baseline order-id index: std::unordered_map<OrderId, Order*>.
// Average O(1) find, insert and erase; lets cancel and modify jump straight to an order.

#include <cstddef>
#include <unordered_map>

#include "matchbook/order.hpp"
#include "matchbook/types.hpp"

namespace matchbook {

class StdOrderIndex {
 public:
  [[nodiscard]] Order* find(OrderId id) const noexcept {
    auto it = map_.find(id);
    return it == map_.end() ? nullptr : it->second;
  }
  void insert(OrderId id, Order* order) { map_.emplace(id, order); }
  void erase(OrderId id) noexcept { map_.erase(id); }
  [[nodiscard]] std::size_t size() const noexcept { return map_.size(); }
  void reserve(std::size_t n) { map_.reserve(n); }

  template <class Fn>
  void for_each(Fn fn) const {
    for (const auto& [id, order] : map_) {
      fn(id, order);
    }
  }

 private:
  std::unordered_map<OrderId, Order*> map_;
};

}  // namespace matchbook
