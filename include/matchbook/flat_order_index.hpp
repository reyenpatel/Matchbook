#pragma once

// FlatOrderIndex: an open-addressing hash map from OrderId to Order*.
//
// Entries live in one flat array (no per-entry node allocation, unlike
// std::unordered_map), so a lookup is usually a single cache miss. Collisions
// use linear probing; deletion uses backward-shift so no tombstones build up.
//
//   - Capacity is a power of two, so "hash mod capacity" is a bit mask.
//   - Fibonacci hashing (multiply by 2^64 / golden ratio) spreads sequential ids.
//   - The table doubles when it is half full, keeping probe sequences short.
//   - OrderId 0 marks an empty slot, which is why the engine rejects id 0.

#include <bit>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "matchbook/order.hpp"
#include "matchbook/types.hpp"

namespace matchbook {

class FlatOrderIndex {
 public:
  explicit FlatOrderIndex(std::size_t initial_capacity = 1024) {
    rehash(std::bit_ceil(initial_capacity < 16 ? std::size_t{16} : initial_capacity));
  }

  [[nodiscard]] Order* find(OrderId id) const noexcept {
    for (std::size_t i = home(id);; i = (i + 1) & mask_) {
      const Slot& s = slots_[i];
      if (s.key == id) {
        return s.value;
      }
      if (s.key == kEmpty) {
        return nullptr;
      }
    }
  }

  /// Inserts a new key. The key must not already be present.
  void insert(OrderId id, Order* order) {
    if ((size_ + 1) * 2 > slots_.size()) {
      rehash(slots_.size() * 2);
    }
    place(id, order);
    ++size_;
  }

  void erase(OrderId id) noexcept {
    std::size_t i = home(id);
    while (slots_[i].key != id) {
      if (slots_[i].key == kEmpty) {
        return;  // not present
      }
      i = (i + 1) & mask_;
    }
    // Backward-shift deletion: pull later entries of the probe run back into the
    // hole when the hole lies between their home slot and where they sit now.
    for (std::size_t j = (i + 1) & mask_; slots_[j].key != kEmpty; j = (j + 1) & mask_) {
      const std::size_t h = home(slots_[j].key);
      if (((j - h) & mask_) >= ((j - i) & mask_)) {
        slots_[i] = slots_[j];
        i = j;
      }
    }
    slots_[i] = Slot{};
    --size_;
  }

  [[nodiscard]] std::size_t size() const noexcept { return size_; }

  /// Grows the table so `n` entries fit without rehashing.
  void reserve(std::size_t n) {
    const std::size_t want = std::bit_ceil(n * 2);
    if (want > slots_.size()) {
      rehash(want);
    }
  }

  template <class Fn>
  void for_each(Fn fn) const {
    for (const Slot& s : slots_) {
      if (s.key != kEmpty) {
        fn(s.key, s.value);
      }
    }
  }

 private:
  static constexpr OrderId kEmpty = 0;

  struct Slot {
    OrderId key = kEmpty;
    Order* value = nullptr;
  };

  [[nodiscard]] std::size_t home(OrderId id) const noexcept {
    return static_cast<std::size_t>((id * 0x9E3779B97F4A7C15ULL) >> shift_);
  }

  void place(OrderId id, Order* order) noexcept {
    std::size_t i = home(id);
    while (slots_[i].key != kEmpty) {
      i = (i + 1) & mask_;
    }
    slots_[i] = Slot{id, order};
  }

  void rehash(std::size_t capacity) {
    const std::vector<Slot> old = std::move(slots_);
    slots_.assign(capacity, Slot{});
    mask_ = capacity - 1;
    shift_ = 64U - static_cast<unsigned>(std::countr_zero(capacity));
    for (const Slot& s : old) {
      if (s.key != kEmpty) {
        place(s.key, s.value);
      }
    }
  }

  std::vector<Slot> slots_;
  std::size_t size_ = 0;
  std::size_t mask_ = 0;
  unsigned shift_ = 64;
};

}  // namespace matchbook
