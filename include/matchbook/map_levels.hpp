#pragma once

// Baseline price-level index: one std::map per side, ordered best price first.
//
//   best()          O(1)      (begin of the map)
//   get_or_create() O(log L)  L = number of price levels on this side
//   erase()         O(log L)
//
// std::map nodes never move, so PriceLevel pointers held by orders stay valid
// until that level is erased.

#include <cstddef>
#include <functional>
#include <map>
#include <type_traits>

#include "matchbook/order.hpp"
#include "matchbook/types.hpp"

namespace matchbook {

template <Side S>
class MapLevels {
 public:
  explicit MapLevels(const SymbolConfig& /*config*/) {}

  [[nodiscard]] bool empty() const noexcept { return levels_.empty(); }
  [[nodiscard]] std::size_t level_count() const noexcept { return levels_.size(); }

  /// Best level (highest bid / lowest ask), or nullptr if this side is empty.
  [[nodiscard]] PriceLevel* best() noexcept {
    return levels_.empty() ? nullptr : &levels_.begin()->second;
  }
  [[nodiscard]] const PriceLevel* best() const noexcept {
    return levels_.empty() ? nullptr : &levels_.begin()->second;
  }

  [[nodiscard]] PriceLevel& get_or_create(Price price) {
    auto [it, inserted] = levels_.try_emplace(price);
    if (inserted) {
      it->second.price = price;
    }
    return it->second;
  }

  /// Removes an empty level.
  void erase(PriceLevel& level) { levels_.erase(level.price); }

  /// Calls fn(const PriceLevel&) from best to worst until fn returns false.
  template <class Fn>
  void for_each(Fn fn) const {
    for (const auto& [price, level] : levels_) {
      if (!fn(level)) {
        return;
      }
    }
  }

 private:
  using Compare = std::conditional_t<S == Side::kBuy, std::greater<>, std::less<>>;
  std::map<Price, PriceLevel, Compare> levels_;
};

}  // namespace matchbook
