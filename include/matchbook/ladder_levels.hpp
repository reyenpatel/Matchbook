#pragma once

// Optimized price-level index: a "price ladder". One PriceLevel slot per tick
// in the symbol's [min_price, max_price] range, so a price maps straight to its
// level with one subtraction. A bitmap marks which levels are non-empty, so
// finding the next best level after the best one empties skips 64 empty ticks
// per instruction (count-leading/trailing-zeros).
//
//   best()          O(1)
//   get_or_create() O(1)
//   erase()         O(1), plus a bitmap scan only when the best level empties
//
// Trade-off: memory is proportional to the price range (40 bytes per tick per
// side), not to the number of live levels. Prices must be bounded per symbol.

#include <bit>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <vector>

#include "matchbook/order.hpp"
#include "matchbook/types.hpp"

namespace matchbook {

template <Side S>
class LadderLevels {
 public:
  explicit LadderLevels(const SymbolConfig& config) : min_price_(config.min_price) {
    if (config.max_price < config.min_price) {
      throw std::invalid_argument("max_price < min_price");
    }
    const auto n = static_cast<std::size_t>(config.max_price - config.min_price) + 1;
    levels_.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
      levels_[i].price = min_price_ + static_cast<Price>(i);
    }
    bits_.assign((n + 63) / 64, 0);
  }

  [[nodiscard]] bool empty() const noexcept { return count_ == 0; }
  [[nodiscard]] std::size_t level_count() const noexcept { return count_; }

  [[nodiscard]] PriceLevel* best() noexcept { return count_ == 0 ? nullptr : &levels_[best_]; }
  [[nodiscard]] const PriceLevel* best() const noexcept {
    return count_ == 0 ? nullptr : &levels_[best_];
  }

  /// The caller must add an order to the returned level before calling anything else.
  [[nodiscard]] PriceLevel& get_or_create(Price price) noexcept {
    const auto i = static_cast<std::size_t>(price - min_price_);
    PriceLevel& level = levels_[i];
    if (level.empty()) {
      set_bit(i);
      if (count_ == 0 || better(i, best_)) {
        best_ = i;
      }
      ++count_;
    }
    return level;
  }

  /// Removes an empty level. If it was the best, finds the next best by bitmap scan.
  void erase(PriceLevel& level) noexcept {
    const auto i = static_cast<std::size_t>(level.price - min_price_);
    clear_bit(i);
    --count_;
    if (count_ != 0 && i == best_) {
      best_ = next_from(i);
    }
  }

  /// Calls fn(const PriceLevel&) from best to worst until fn returns false.
  template <class Fn>
  void for_each(Fn fn) const {
    if (count_ == 0) {
      return;
    }
    std::size_t i = best_;
    for (std::size_t seen = 0; seen < count_; ++seen) {
      if (!fn(levels_[i])) {
        return;
      }
      if (seen + 1 < count_) {
        i = next_from(i);
      }
    }
  }

 private:
  static constexpr std::size_t kNone = SIZE_MAX;

  /// Bids: a higher index (price) is better. Asks: a lower index is better.
  static bool better(std::size_t a, std::size_t b) noexcept {
    return S == Side::kBuy ? a > b : a < b;
  }

  void set_bit(std::size_t i) noexcept { bits_[i / 64] |= (std::uint64_t{1} << (i % 64)); }
  void clear_bit(std::size_t i) noexcept { bits_[i / 64] &= ~(std::uint64_t{1} << (i % 64)); }

  /// The next non-empty level strictly worse than index i. Requires one to exist.
  [[nodiscard]] std::size_t next_from(std::size_t i) const noexcept {
    if constexpr (S == Side::kBuy) {
      // Search downward (lower prices).
      if (i == 0) {
        return kNone;
      }
      const std::size_t pos = i - 1;
      std::size_t w = pos / 64;
      std::uint64_t word = bits_[w] & (~std::uint64_t{0} >> (63 - (pos % 64)));
      while (word == 0) {
        if (w == 0) {
          return kNone;
        }
        word = bits_[--w];
      }
      return (w * 64) + 63 - static_cast<std::size_t>(std::countl_zero(word));
    } else {
      // Search upward (higher prices).
      const std::size_t pos = i + 1;
      if (pos >= levels_.size()) {
        return kNone;
      }
      std::size_t w = pos / 64;
      std::uint64_t word = bits_[w] & (~std::uint64_t{0} << (pos % 64));
      while (word == 0) {
        if (++w == bits_.size()) {
          return kNone;
        }
        word = bits_[w];
      }
      return (w * 64) + static_cast<std::size_t>(std::countr_zero(word));
    }
  }

  Price min_price_;
  std::vector<PriceLevel> levels_;
  std::vector<std::uint64_t> bits_;  ///< Bit i set <=> levels_[i] is non-empty.
  std::size_t best_ = 0;
  std::size_t count_ = 0;
};

}  // namespace matchbook
