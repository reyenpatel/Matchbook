#pragma once

// ReferenceBook: a deliberately simple, obviously correct order book used as the
// oracle in differential fuzz testing. It keeps each side as one vector of
// orders in priority order (index 0 trades first) and does everything with
// linear scans. Slow on purpose: the point is that it is easy to verify by reading.
//
// It must produce exactly the same events, in the same order, as OrderBook.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "matchbook/events.hpp"
#include "matchbook/types.hpp"

namespace matchbook::test {

class ReferenceBook {
 public:
  ReferenceBook(SymbolId symbol, SymbolConfig config) : symbol_(symbol), config_(config) {}

  void process(const Command& cmd, std::vector<Event>& out) {
    const auto before = top();
    switch (cmd.type) {
      case CommandType::kNew:
        add(cmd, out);
        break;
      case CommandType::kCancel:
        cancel(cmd, out);
        break;
      case CommandType::kModify:
        modify(cmd, out);
        break;
      default:
        out.push_back(events::rejected(symbol_, cmd.order_id, RejectReason::kInvalidCommand));
        break;
    }
    const auto after = top();
    if (after != before) {
      out.push_back(events::top_of_book(symbol_,
                                        {after[0], static_cast<std::uint64_t>(after[1]), 0},
                                        {after[2], static_cast<std::uint64_t>(after[3]), 0}));
    }
  }

  /// Aggregated levels, best first.
  [[nodiscard]] std::vector<LevelView> depth(Side side, std::size_t max_levels) const {
    std::vector<LevelView> result;
    for (const RefOrder& o : orders(side)) {
      if (!result.empty() && result.back().price == o.price) {
        result.back().quantity += o.qty;
        ++result.back().order_count;
      } else {
        if (result.size() == max_levels) {
          break;
        }
        result.push_back({o.price, o.qty, 1});
      }
    }
    return result;
  }

  [[nodiscard]] std::size_t order_count() const { return bids_.size() + asks_.size(); }

 private:
  struct RefOrder {
    OrderId id;
    Price price;
    Quantity qty;
  };

  std::vector<RefOrder>& orders(Side s) { return s == Side::kBuy ? bids_ : asks_; }
  [[nodiscard]] const std::vector<RefOrder>& orders(Side s) const {
    return s == Side::kBuy ? bids_ : asks_;
  }

  /// {bid price, bid qty, ask price, ask qty}, zeros for an empty side.
  [[nodiscard]] std::vector<std::int64_t> top() const {
    std::vector<std::int64_t> t(4, 0);
    auto b = depth(Side::kBuy, 1);
    auto a = depth(Side::kSell, 1);
    if (!b.empty()) {
      t[0] = b[0].price;
      t[1] = static_cast<std::int64_t>(b[0].quantity);
    }
    if (!a.empty()) {
      t[2] = a[0].price;
      t[3] = static_cast<std::int64_t>(a[0].quantity);
    }
    return t;
  }

  [[nodiscard]] std::uint64_t level_qty(Side s, Price p) const {
    std::uint64_t q = 0;
    for (const RefOrder& o : orders(s)) {
      if (o.price == p) {
        q += o.qty;
      }
    }
    return q;
  }

  /// Finds a live order: returns its side and index, or false.
  bool find(OrderId id, Side& side, std::size_t& idx) const {
    for (Side s : {Side::kBuy, Side::kSell}) {
      const auto& v = orders(s);
      for (std::size_t i = 0; i < v.size(); ++i) {
        if (v[i].id == id) {
          side = s;
          idx = i;
          return true;
        }
      }
    }
    return false;
  }

  [[nodiscard]] bool in_range(Price p) const {
    return p >= config_.min_price && p <= config_.max_price;
  }

  static bool crosses(Side taker, Price limit, Price resting) {
    return taker == Side::kBuy ? resting <= limit : resting >= limit;
  }

  void add(const Command& c, std::vector<Event>& out) {
    Side s{};
    std::size_t i = 0;
    RejectReason r = RejectReason::kNone;
    if (c.order_id == 0) {
      r = RejectReason::kInvalidOrderId;
    } else if (c.quantity == 0) {
      r = RejectReason::kZeroQuantity;
    } else if (static_cast<int>(c.side) > 1 || static_cast<int>(c.order_type) > 1 ||
               static_cast<int>(c.tif) > 2) {
      r = RejectReason::kInvalidCommand;
    } else if (c.order_type == OrderType::kLimit && !in_range(c.price)) {
      r = RejectReason::kPriceOutOfRange;
    } else if (find(c.order_id, s, i)) {
      r = RejectReason::kDuplicateOrderId;
    }
    if (r != RejectReason::kNone) {
      out.push_back(events::rejected(symbol_, c.order_id, r));
      return;
    }
    out.push_back(events::accepted(symbol_, c.order_id, c.side, c.price, c.quantity));
    execute(c.order_id, c.side, c.order_type == OrderType::kMarket, c.tif, c.price, c.quantity,
            out);
  }

  void execute(OrderId id, Side side, bool market, TimeInForce tif, Price price, Quantity qty,
               std::vector<Event>& out) {
    auto& opp = orders(opposite(side));
    if (tif == TimeInForce::kFok) {
      std::uint64_t avail = 0;
      for (const RefOrder& o : opp) {
        if (market || crosses(side, price, o.price)) {
          avail += o.qty;
        }
      }
      if (avail < qty) {
        out.push_back(events::cancelled(symbol_, id, side, qty, CancelReason::kFillOrKill));
        return;
      }
    }
    Quantity left = qty;
    while (left > 0 && !opp.empty() && (market || crosses(side, price, opp.front().price))) {
      const Price p = opp.front().price;
      while (left > 0 && !opp.empty() && opp.front().price == p) {
        RefOrder& m = opp.front();
        const Quantity fill = std::min(left, m.qty);
        left -= fill;
        m.qty -= fill;
        out.push_back(events::trade(symbol_, id, m.id, side, p, fill, left, m.qty));
        if (m.qty == 0) {
          opp.erase(opp.begin());
        }
      }
      out.push_back(events::level_update(symbol_, opposite(side), p, level_qty(opposite(side), p)));
    }
    if (left == 0) {
      return;
    }
    if (!market && tif == TimeInForce::kGtc) {
      insert(side, {id, price, left});
      out.push_back(events::level_update(symbol_, side, price, level_qty(side, price)));
    } else {
      out.push_back(events::cancelled(symbol_, id, side, left, CancelReason::kNoLiquidity));
    }
  }

  /// Inserts after every order with a better or equal price (time priority).
  void insert(Side side, RefOrder o) {
    auto& v = orders(side);
    auto pos = std::find_if(v.begin(), v.end(), [&](const RefOrder& x) {
      return side == Side::kBuy ? x.price < o.price : x.price > o.price;
    });
    v.insert(pos, o);
  }

  void cancel(const Command& c, std::vector<Event>& out) {
    Side s{};
    std::size_t i = 0;
    if (!find(c.order_id, s, i)) {
      out.push_back(events::rejected(symbol_, c.order_id, RejectReason::kUnknownOrder));
      return;
    }
    auto& v = orders(s);
    const RefOrder o = v[i];
    out.push_back(events::cancelled(symbol_, o.id, s, o.qty, CancelReason::kUser));
    v.erase(v.begin() + static_cast<std::ptrdiff_t>(i));
    out.push_back(events::level_update(symbol_, s, o.price, level_qty(s, o.price)));
  }

  void modify(const Command& c, std::vector<Event>& out) {
    Side s{};
    std::size_t i = 0;
    RejectReason r = RejectReason::kNone;
    if (!find(c.order_id, s, i)) {
      r = RejectReason::kUnknownOrder;
    } else if (c.quantity == 0) {
      r = RejectReason::kZeroQuantity;
    } else if (!in_range(c.price)) {
      r = RejectReason::kPriceOutOfRange;
    }
    if (r != RejectReason::kNone) {
      out.push_back(events::rejected(symbol_, c.order_id, r));
      return;
    }
    auto& v = orders(s);
    out.push_back(events::modified(symbol_, c.order_id, s, c.price, c.quantity));
    if (c.price == v[i].price && c.quantity <= v[i].qty) {
      if (c.quantity < v[i].qty) {
        v[i].qty = c.quantity;
        out.push_back(events::level_update(symbol_, s, c.price, level_qty(s, c.price)));
      }
      return;
    }
    const RefOrder old = v[i];
    v.erase(v.begin() + static_cast<std::ptrdiff_t>(i));
    out.push_back(events::level_update(symbol_, s, old.price, level_qty(s, old.price)));
    execute(old.id, s, false, TimeInForce::kGtc, c.price, c.quantity, out);
  }

  SymbolId symbol_;
  SymbolConfig config_;
  std::vector<RefOrder> bids_;
  std::vector<RefOrder> asks_;
};

}  // namespace matchbook::test
