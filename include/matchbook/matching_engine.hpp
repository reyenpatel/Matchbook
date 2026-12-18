#pragma once

// MatchingEngine: routes commands to one OrderBook per symbol.

#include <cstddef>
#include <memory>
#include <stdexcept>
#include <vector>

#include "matchbook/events.hpp"
#include "matchbook/order_book.hpp"
#include "matchbook/types.hpp"

namespace matchbook {

template <class Config>
class MatchingEngine {
 public:
  using Book = OrderBook<Config>;

  /// Symbol ids index a vector directly, so keep them small and dense.
  static constexpr SymbolId kMaxSymbols = 1U << 16U;

  /// Adds a book for `symbol`. Throws if the id is too large or already used.
  void add_symbol(SymbolId symbol, SymbolConfig config) {
    if (symbol >= kMaxSymbols) {
      throw std::invalid_argument("symbol id too large");
    }
    if (config.min_price > config.max_price) {
      throw std::invalid_argument("min_price > max_price");
    }
    if (symbol >= books_.size()) {
      books_.resize(static_cast<std::size_t>(symbol) + 1);
    }
    if (books_[symbol]) {
      throw std::invalid_argument("symbol already exists");
    }
    books_[symbol] = std::make_unique<Book>(symbol, config);
  }

  /// Applies one command and appends the resulting events to `out`.
  void process(const Command& cmd, std::vector<Event>& out) {
    Book* b = book(cmd.symbol);
    if (b == nullptr) {
      out.push_back(events::rejected(cmd.symbol, cmd.order_id, RejectReason::kUnknownSymbol));
      return;
    }
    b->process(cmd, out);
  }

  [[nodiscard]] Book* book(SymbolId symbol) noexcept {
    return symbol < books_.size() ? books_[symbol].get() : nullptr;
  }
  [[nodiscard]] const Book* book(SymbolId symbol) const noexcept {
    return symbol < books_.size() ? books_[symbol].get() : nullptr;
  }

  /// Calls fn(const Book&) for every configured symbol.
  template <class Fn>
  void for_each_book(Fn fn) const {
    for (const auto& b : books_) {
      if (b) {
        fn(*b);
      }
    }
  }

 private:
  std::vector<std::unique_ptr<Book>> books_;
};

}  // namespace matchbook
