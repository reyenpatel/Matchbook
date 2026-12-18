#pragma once

// Baseline order allocator: plain new/delete on every order.

#include "matchbook/order.hpp"

namespace matchbook {

// Instance methods (not static) so every allocator has the same interface as the pool.
// NOLINTBEGIN(readability-convert-member-functions-to-static)
class HeapAllocator {
 public:
  [[nodiscard]] Order* allocate() { return new Order{}; }
  void deallocate(Order* order) noexcept { delete order; }
};
// NOLINTEND(readability-convert-member-functions-to-static)

}  // namespace matchbook
