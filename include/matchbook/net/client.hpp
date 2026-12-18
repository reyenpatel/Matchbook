#pragma once

// OrderEntryClient: a small non-blocking client for the order entry protocol.
// Used by loadgen and the end-to-end tests.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "matchbook/net/socket.hpp"
#include "matchbook/protocol.hpp"

namespace matchbook::net {

class OrderEntryClient {
 public:
  OrderEntryClient(const std::string& host, std::uint16_t port);

  /// Queues a message; it is written by flush() (or the next send once the
  /// queue grows past a batch threshold).
  void send(const proto::ClientMessage& msg);

  /// Writes queued bytes without blocking. Returns false if the connection failed.
  bool flush();

  /// Reads available bytes without blocking and appends decoded messages to
  /// `out`. Returns false if the connection closed or sent malformed data.
  bool receive(std::vector<proto::ServerMessage>& out);

  [[nodiscard]] int fd() const noexcept { return fd_.get(); }
  [[nodiscard]] bool has_pending_output() const noexcept { return out_offset_ < out_.size(); }

 private:
  Fd fd_;
  std::vector<std::uint8_t> out_;
  std::size_t out_offset_ = 0;
  std::vector<std::uint8_t> in_;
  std::uint32_t next_out_seq_ = 1;
  std::uint32_t next_in_seq_ = 1;
};

}  // namespace matchbook::net
