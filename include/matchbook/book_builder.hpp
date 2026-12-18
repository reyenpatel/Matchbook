#pragma once

// BookBuilder: the subscriber side of the market data feed. Rebuilds every
// symbol's level-2 book from the packets and detects sequence gaps.
//
// A symbol's book is "synced" once a full snapshot for it has been applied.
// Incremental updates are applied only to synced books. When a gap is
// detected, every book becomes unsynced (its state is unknown) until the next
// snapshot for that symbol arrives.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <span>
#include <unordered_map>
#include <vector>

#include "matchbook/market_data.hpp"
#include "matchbook/types.hpp"

namespace matchbook {

struct FeedStats {
  std::uint64_t packets = 0;
  std::uint64_t messages = 0;
  std::uint64_t gaps = 0;           ///< Number of times a sequence gap was seen.
  std::uint64_t lost_messages = 0;  ///< Total messages missing across all gaps.
  std::uint64_t stale_packets = 0;  ///< Duplicate or out-of-order packets ignored.
  std::uint64_t bad_packets = 0;
  std::uint64_t trades = 0;
};

class BookBuilder {
 public:
  struct SymbolBook {
    bool synced = false;
    std::map<Price, std::uint64_t, std::greater<>> bids;
    std::map<Price, std::uint64_t> asks;
    Price last_trade_price = 0;
    std::uint64_t last_trade_qty = 0;
  };

  /// Applies one datagram. Returns false if it was malformed.
  bool on_packet(std::span<const std::uint8_t> data);

  [[nodiscard]] const SymbolBook* book(SymbolId symbol) const;
  [[nodiscard]] std::vector<LevelView> depth(SymbolId symbol, Side side, std::size_t n) const;
  [[nodiscard]] const FeedStats& stats() const noexcept { return stats_; }
  [[nodiscard]] std::uint64_t next_expected_seq() const noexcept { return expected_; }

 private:
  void apply(const md::Message& m);

  std::unordered_map<SymbolId, SymbolBook> books_;
  std::uint64_t expected_ = 0;  ///< 0 until the first packet.
  FeedStats stats_;
};

}  // namespace matchbook
