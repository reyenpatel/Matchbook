#pragma once

// MdPublisher: turns engine events into the UDP market data feed.
//
// - Level updates and trades become feed messages with consecutive sequence numbers.
// - Messages are batched into packets (up to 40 per datagram); flush() sends a
//   partial packet at the end of a burst. Batching cuts syscalls per message.
// - It keeps its own level-2 view of every book (from the same updates it
//   publishes) and periodically sends a full snapshot per symbol in-band, so a
//   subscriber that joins late or detects a gap can resynchronize.
// - When idle it sends heartbeats, so a subscriber notices lost packets quickly.

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <unordered_map>

#include "matchbook/market_data.hpp"
#include "matchbook/net/socket.hpp"
#include "matchbook/types.hpp"

namespace matchbook {

struct MdStats {
  std::uint64_t messages = 0;
  std::uint64_t packets = 0;
  std::uint64_t send_errors = 0;
  std::uint64_t snapshots = 0;
};

class MdPublisher {
 public:
  MdPublisher(const std::string& group, std::uint16_t port,
              std::chrono::milliseconds snapshot_interval);

  /// Handles one engine event (non market-data events are ignored).
  void on_event(const Event& e);

  /// Sends any partially filled packet.
  void flush();

  /// Sends snapshots and heartbeats when due. Call regularly.
  void tick(std::chrono::steady_clock::time_point now);

  [[nodiscard]] const MdStats& stats() const noexcept { return stats_; }
  [[nodiscard]] std::uint64_t next_seq() const noexcept { return next_seq_; }

 private:
  struct Book {
    std::map<Price, std::uint64_t, std::greater<>> bids;
    std::map<Price, std::uint64_t> asks;
  };

  void publish(const md::Message& m);
  void send_snapshots();

  net::Fd fd_;
  md::PacketWriter writer_;
  std::uint64_t next_seq_ = 1;
  std::unordered_map<SymbolId, Book> books_;
  std::chrono::milliseconds snapshot_interval_;
  std::chrono::steady_clock::time_point last_snapshot_;
  std::chrono::steady_clock::time_point last_send_;
  MdStats stats_;
};

}  // namespace matchbook
