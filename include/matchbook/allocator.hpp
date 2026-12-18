#pragma once

// Order allocators.
//   HeapAllocator: baseline, plain new/delete for every order.
//   PoolAllocator: free-list pool, no system allocator call on the hot path.

#include "matchbook/object_pool.hpp"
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

class PoolAllocator {
 public:
  [[nodiscard]] Order* allocate() { return pool_.allocate(); }
  void deallocate(Order* order) noexcept { pool_.deallocate(order); }

 private:
  ObjectPool<Order> pool_;
};

}  // namespace matchbook
