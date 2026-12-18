#pragma once

// OrderBook: one symbol's limit order book.
//
// The book is a template over a Config that picks its three building blocks:
//   Config::Levels<Side>  price-level index per side (std::map or array ladder)
//   Config::Index         order-id -> Order* index (std::unordered_map or open addressing)
//   Config::Allocator     where Order objects come from (new/delete or a pool)
// This lets benchmarks and tests compare implementations with identical logic.
//
// The book does no I/O, uses no threads and never reads a clock. Time priority
// comes from arrival order alone, so the same commands always give the same events.

#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "matchbook/allocator.hpp"
#include "matchbook/events.hpp"
#include "matchbook/flat_order_index.hpp"
#include "matchbook/ladder_levels.hpp"
#include "matchbook/map_levels.hpp"
#include "matchbook/order.hpp"
#include "matchbook/order_index.hpp"
#include "matchbook/types.hpp"

namespace matchbook {

/// Baseline: std::map levels, std::unordered_map index, heap allocation.
struct BaselineConfig {
  template <Side S>
  using Levels = MapLevels<S>;
  using Index = StdOrderIndex;
  using Allocator = HeapAllocator;
};

/// Optimization 1: array price ladder instead of std::map.
struct LadderConfig {
  template <Side S>
  using Levels = LadderLevels<S>;
  using Index = StdOrderIndex;
  using Allocator = HeapAllocator;
};

/// Optimization 2: ladder plus a pooled Order allocator.
struct PooledConfig {
  template <Side S>
  using Levels = LadderLevels<S>;
  using Index = StdOrderIndex;
  using Allocator = PoolAllocator;
};

/// Optimization 3: ladder, pool and an open-addressing order index. The fastest
/// configuration, used by the server.
struct FastConfig {
  template <Side S>
  using Levels = LadderLevels<S>;
  using Index = FlatOrderIndex;
  using Allocator = PoolAllocator;
};

template <class Config>
class OrderBook {
 public:
  using Bids = typename Config::template Levels<Side::kBuy>;
  using Asks = typename Config::template Levels<Side::kSell>;
  using Index = typename Config::Index;
  using Allocator = typename Config::Allocator;

  OrderBook(SymbolId symbol, SymbolConfig config)
      : symbol_(symbol), config_(config), bids_(config), asks_(config) {
    // Pre-size containers that support it, so growth (rehashing, new pool
    // chunks) happens at startup instead of on the hot path.
    if (config.expected_orders != 0) {
      if constexpr (requires(Index& i) { i.reserve(config.expected_orders); }) {
        index_.reserve(config.expected_orders);
      }
      if constexpr (requires(Allocator& a) { a.reserve(config.expected_orders); }) {
        allocator_.reserve(config.expected_orders);
      }
    }
  }

  OrderBook(const OrderBook&) = delete;
  OrderBook& operator=(const OrderBook&) = delete;
  OrderBook(OrderBook&&) = delete;
  OrderBook& operator=(OrderBook&&) = delete;

  ~OrderBook() {
    index_.for_each([this](OrderId /*id*/, Order* o) { allocator_.deallocate(o); });
  }

  /// Applies one command and appends the resulting events to `out`.
  void process(const Command& cmd, std::vector<Event>& out) {
    const Top before = top();
    switch (cmd.type) {
      case CommandType::kNew:
        add_order(cmd, out);
        break;
      case CommandType::kCancel:
        cancel_order(cmd, out);
        break;
      case CommandType::kModify:
        modify_order(cmd, out);
        break;
      default:
        out.push_back(events::rejected(symbol_, cmd.order_id, RejectReason::kInvalidCommand));
        break;
    }
    emit_top_if_changed(before, out);
#ifdef MATCHBOOK_CHECK_INVARIANTS
    // Debug builds verify the whole book after every command.
    if (std::string why; !check_invariants(&why)) {
      (void)std::fputs("matchbook: order book invariant violated: ", stderr);
      (void)std::fputs(why.c_str(), stderr);
      (void)std::fputs("\n", stderr);
      std::abort();
    }
#endif
  }

  // ---- Queries -------------------------------------------------------------

  [[nodiscard]] SymbolId symbol() const noexcept { return symbol_; }
  [[nodiscard]] const SymbolConfig& config() const noexcept { return config_; }

  [[nodiscard]] std::optional<LevelView> best_bid() const noexcept {
    const PriceLevel* l = bids_.best();
    return l == nullptr ? std::nullopt : std::optional<LevelView>(l->view());
  }
  [[nodiscard]] std::optional<LevelView> best_ask() const noexcept {
    const PriceLevel* l = asks_.best();
    return l == nullptr ? std::nullopt : std::optional<LevelView>(l->view());
  }

  /// Up to `max_levels` aggregated levels on one side, best first.
  [[nodiscard]] std::vector<LevelView> depth(Side side, std::size_t max_levels) const {
    std::vector<LevelView> result;
    auto collect = [&](const PriceLevel& l) {
      if (result.size() >= max_levels) {
        return false;
      }
      result.push_back(l.view());
      return true;
    };
    if (side == Side::kBuy) {
      bids_.for_each(collect);
    } else {
      asks_.for_each(collect);
    }
    return result;
  }

  [[nodiscard]] std::size_t order_count() const noexcept { return index_.size(); }
  [[nodiscard]] const Order* find(OrderId id) const noexcept { return index_.find(id); }

  /// Checks the book's structural invariants. Slow: for tests and debug builds.
  /// Returns false and describes the first violation in `why` if one is found.
  ///   - the book is not crossed (best bid < best ask)
  ///   - levels are non-empty and strictly ordered best to worst
  ///   - each level's aggregate quantity and count equal the sum over its orders
  ///   - every order in a level is in the index, and the index holds nothing else
  [[nodiscard]] bool check_invariants(std::string* why = nullptr) const {
    std::string err;
    const PriceLevel* bb = bids_.best();
    const PriceLevel* ba = asks_.best();
    std::size_t orders_seen = 0;
    if (bb != nullptr && ba != nullptr && bb->price >= ba->price) {
      err = "book is crossed: bid " + std::to_string(bb->price) + " >= ask " +
            std::to_string(ba->price);
    } else if (check_side(bids_, Side::kBuy, orders_seen, err) &&
               check_side(asks_, Side::kSell, orders_seen, err) && orders_seen != index_.size()) {
      err = "index has " + std::to_string(index_.size()) + " orders but levels hold " +
            std::to_string(orders_seen);
    }
    if (err.empty()) {
      return true;
    }
    if (why != nullptr) {
      *why = std::move(err);
    }
    return false;
  }

 private:
  struct Top {
    Price bid_price = 0;
    std::uint64_t bid_qty = 0;
    Price ask_price = 0;
    std::uint64_t ask_qty = 0;
    bool operator==(const Top&) const = default;
  };

  template <class Levels>
  bool check_side(const Levels& levels, Side side, std::size_t& orders_seen,
                  std::string& err) const {
    std::optional<Price> prev;
    levels.for_each([&](const PriceLevel& l) {
      if (prev && (side == Side::kBuy ? l.price >= *prev : l.price <= *prev)) {
        err = "levels out of order at " + std::to_string(l.price);
        return false;
      }
      prev = l.price;
      return check_level(l, side, orders_seen, err);
    });
    return err.empty();
  }

  bool check_level(const PriceLevel& l, Side side, std::size_t& orders_seen,
                   std::string& err) const {
    if (l.empty()) {
      err = "empty level at " + std::to_string(l.price);
      return false;
    }
    std::uint64_t sum = 0;
    std::uint32_t count = 0;
    const Order* last = nullptr;
    for (const Order* o = l.head; o != nullptr; o = o->next) {
      if (o->prev != last || o->level != &l || o->price != l.price || o->side != side ||
          o->remaining == 0 || index_.find(o->id) != o) {
        err = "bad order " + std::to_string(o->id) + " at level " + std::to_string(l.price);
        return false;
      }
      sum += o->remaining;
      ++count;
      last = o;
    }
    if (last != l.tail || sum != l.total_quantity || count != l.order_count) {
      err = "level aggregate mismatch at " + std::to_string(l.price);
      return false;
    }
    orders_seen += count;
    return true;
  }

  [[nodiscard]] Top top() const noexcept {
    Top t;
    if (const PriceLevel* b = bids_.best(); b != nullptr) {
      t.bid_price = b->price;
      t.bid_qty = b->total_quantity;
    }
    if (const PriceLevel* a = asks_.best(); a != nullptr) {
      t.ask_price = a->price;
      t.ask_qty = a->total_quantity;
    }
    return t;
  }

  void emit_top_if_changed(const Top& before, std::vector<Event>& out) const {
    const Top after = top();
    if (after != before) {
      out.push_back(events::top_of_book(symbol_, {after.bid_price, after.bid_qty, 0},
                                        {after.ask_price, after.ask_qty, 0}));
    }
  }

  [[nodiscard]] bool price_in_range(Price p) const noexcept {
    return p >= config_.min_price && p <= config_.max_price;
  }

  /// Validation shared by new orders. Returns kNone if the command is valid.
  [[nodiscard]] RejectReason validate_new(const Command& cmd) const noexcept {
    if (cmd.order_id == 0) {
      return RejectReason::kInvalidOrderId;
    }
    if (cmd.quantity == 0) {
      return RejectReason::kZeroQuantity;
    }
    if (cmd.side != Side::kBuy && cmd.side != Side::kSell) {
      return RejectReason::kInvalidCommand;
    }
    if (cmd.order_type != OrderType::kLimit && cmd.order_type != OrderType::kMarket) {
      return RejectReason::kInvalidCommand;
    }
    if (cmd.tif != TimeInForce::kGtc && cmd.tif != TimeInForce::kIoc &&
        cmd.tif != TimeInForce::kFok) {
      return RejectReason::kInvalidCommand;
    }
    if (cmd.order_type == OrderType::kLimit && !price_in_range(cmd.price)) {
      return RejectReason::kPriceOutOfRange;
    }
    if (index_.find(cmd.order_id) != nullptr) {
      return RejectReason::kDuplicateOrderId;
    }
    return RejectReason::kNone;
  }

  void add_order(const Command& cmd, std::vector<Event>& out) {
    if (const RejectReason r = validate_new(cmd); r != RejectReason::kNone) {
      out.push_back(events::rejected(symbol_, cmd.order_id, r));
      return;
    }
    out.push_back(events::accepted(symbol_, cmd.order_id, cmd.side, cmd.price, cmd.quantity));
    execute(cmd.order_id, cmd.side, cmd.order_type, cmd.tif, cmd.price, cmd.quantity, out);
  }

  /// Matches an incoming order against the opposite side, then rests or cancels
  /// whatever is left. Shared by new orders and price-changing modifies.
  void execute(OrderId id, Side side, OrderType type, TimeInForce tif, Price price, Quantity qty,
               std::vector<Event>& out) {
    const bool is_market = type == OrderType::kMarket;
    if (tif == TimeInForce::kFok && !can_fill(side, is_market, price, qty)) {
      out.push_back(events::cancelled(symbol_, id, side, qty, CancelReason::kFillOrKill));
      return;
    }
    const Quantity left = side == Side::kBuy ? match(asks_, id, side, is_market, price, qty, out)
                                             : match(bids_, id, side, is_market, price, qty, out);
    if (left == 0) {
      return;
    }
    if (!is_market && tif == TimeInForce::kGtc) {
      rest(id, side, price, left, out);
    } else {
      out.push_back(events::cancelled(symbol_, id, side, left, CancelReason::kNoLiquidity));
    }
  }

  /// True if a resting order at `resting` is marketable for a taker limit of `limit`.
  [[nodiscard]] static bool crosses(Side taker, Price limit, Price resting) noexcept {
    return taker == Side::kBuy ? resting <= limit : resting >= limit;
  }

  /// Price-time matching: walk the opposite side from the best price, and within
  /// each level from the oldest order, until the taker is filled or no longer crosses.
  /// Trades execute at the resting (maker) price. Returns the taker's unfilled quantity.
  template <class Levels>
  Quantity match(Levels& levels, OrderId taker_id, Side taker_side, bool is_market, Price limit,
                 Quantity remaining, std::vector<Event>& out) {
    while (remaining > 0) {
      PriceLevel* level = levels.best();
      if (level == nullptr || !(is_market || crosses(taker_side, limit, level->price))) {
        break;
      }
      while (remaining > 0 && !level->empty()) {
        Order* maker = level->head;
        const Quantity fill = remaining < maker->remaining ? remaining : maker->remaining;
        remaining -= fill;
        level->reduce(maker, fill);
        out.push_back(events::trade(symbol_, taker_id, maker->id, taker_side, level->price, fill,
                                    remaining, maker->remaining));
        if (maker->remaining == 0) {
          level->remove(maker);
          index_.erase(maker->id);
          allocator_.deallocate(maker);
        }
      }
      out.push_back(
          events::level_update(symbol_, opposite(taker_side), level->price, level->total_quantity));
      if (level->empty()) {
        levels.erase(*level);
      }
    }
    return remaining;
  }

  /// Fill-or-kill pre-check: is there at least `qty` available at crossing prices?
  [[nodiscard]] bool can_fill(Side side, bool is_market, Price limit, Quantity qty) const {
    std::uint64_t available = 0;
    auto add = [&](const PriceLevel& l) {
      if (!is_market && !crosses(side, limit, l.price)) {
        return false;
      }
      available += l.total_quantity;
      return available < qty;
    };
    if (side == Side::kBuy) {
      asks_.for_each(add);
    } else {
      bids_.for_each(add);
    }
    return available >= qty;
  }

  /// Cancel: O(1) lookup through the order-id index, O(1) unlink from the level queue.
  void cancel_order(const Command& cmd, std::vector<Event>& out) {
    Order* o = index_.find(cmd.order_id);
    if (o == nullptr) {
      out.push_back(events::rejected(symbol_, cmd.order_id, RejectReason::kUnknownOrder));
      return;
    }
    out.push_back(events::cancelled(symbol_, o->id, o->side, o->remaining, CancelReason::kUser));
    remove_order(o, out);
  }

  /// Modify (cancel-replace). `quantity` is the new open quantity.
  /// - Same price and lower quantity: reduced in place, keeps time priority.
  /// - Same price and same quantity: no change.
  /// - New price or higher quantity: loses priority. The order is removed and
  ///   re-entered as a new limit order, which may trade if the new price crosses.
  void modify_order(const Command& cmd, std::vector<Event>& out) {
    Order* o = index_.find(cmd.order_id);
    RejectReason reason = RejectReason::kNone;
    if (o == nullptr) {
      reason = RejectReason::kUnknownOrder;
    } else if (cmd.quantity == 0) {
      reason = RejectReason::kZeroQuantity;
    } else if (!price_in_range(cmd.price)) {
      reason = RejectReason::kPriceOutOfRange;
    }
    if (reason != RejectReason::kNone) {
      out.push_back(events::rejected(symbol_, cmd.order_id, reason));
      return;
    }
    const Side side = o->side;
    out.push_back(events::modified(symbol_, o->id, side, cmd.price, cmd.quantity));
    if (cmd.price == o->price && cmd.quantity <= o->remaining) {
      if (cmd.quantity < o->remaining) {
        PriceLevel& level = *o->level;
        level.reduce(o, o->remaining - cmd.quantity);
        out.push_back(events::level_update(symbol_, side, level.price, level.total_quantity));
      }
      return;
    }
    const OrderId id = o->id;
    remove_order(o, out);
    execute(id, side, OrderType::kLimit, TimeInForce::kGtc, cmd.price, cmd.quantity, out);
  }

  /// Unlinks and frees a resting order, emitting the level update.
  void remove_order(Order* o, std::vector<Event>& out) {
    PriceLevel& level = *o->level;
    const Side side = o->side;
    level.remove(o);
    index_.erase(o->id);
    allocator_.deallocate(o);
    out.push_back(events::level_update(symbol_, side, level.price, level.total_quantity));
    if (level.empty()) {
      if (side == Side::kBuy) {
        bids_.erase(level);
      } else {
        asks_.erase(level);
      }
    }
  }

  /// Places a (remaining) limit order at the back of its price level.
  void rest(OrderId id, Side side, Price price, Quantity qty, std::vector<Event>& out) {
    Order* o = allocator_.allocate();
    o->id = id;
    o->side = side;
    o->price = price;
    o->remaining = qty;
    PriceLevel& level =
        side == Side::kBuy ? bids_.get_or_create(price) : asks_.get_or_create(price);
    level.push_back(o);
    index_.insert(id, o);
    out.push_back(events::level_update(symbol_, side, price, level.total_quantity));
  }

  SymbolId symbol_;
  SymbolConfig config_;
  Bids bids_;
  Asks asks_;
  Index index_;
  Allocator allocator_;
};

}  // namespace matchbook
