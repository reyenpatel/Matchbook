#pragma once

// Gateway: the order-entry side of the server.
//
// Runs a poll() event loop over a listening socket and client connections.
// It decodes client messages into engine Commands and hands them to a
// CommandSink, and turns engine Events back into client messages.
//
// Order ids: clients pick their own 48-bit client order ids. The gateway packs
// the session id into the top 16 bits to form the engine order id:
//     engine_id = (session << 48) | client_order_id
// so ids from different clients never collide, and replies can be routed from
// the engine id alone without any shared lookup table.
//
// All methods must be called from one thread (the gateway thread).

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

#include "matchbook/net/poller.hpp"
#include "matchbook/net/socket.hpp"
#include "matchbook/protocol.hpp"
#include "matchbook/types.hpp"

namespace matchbook::net {

/// Receives decoded commands from the gateway.
class CommandSink {
 public:
  CommandSink() = default;
  CommandSink(const CommandSink&) = delete;
  CommandSink& operator=(const CommandSink&) = delete;
  CommandSink(CommandSink&&) = delete;
  CommandSink& operator=(CommandSink&&) = delete;
  virtual ~CommandSink() = default;
  virtual void on_command(const Command& cmd) = 0;
};

inline constexpr unsigned kSessionShift = 48;

[[nodiscard]] constexpr OrderId make_engine_id(std::uint32_t session,
                                               std::uint64_t client_order_id) noexcept {
  return (static_cast<OrderId>(session) << kSessionShift) | client_order_id;
}
[[nodiscard]] constexpr std::uint32_t session_of(OrderId id) noexcept {
  return static_cast<std::uint32_t>(id >> kSessionShift);
}
[[nodiscard]] constexpr std::uint64_t client_id_of(OrderId id) noexcept {
  return id & proto::kMaxClientOrderId;
}

/// A pseudo-command the gateway emits when it rejects a message itself (an
/// invalid client order id). It travels through the same pipeline as real
/// commands, so the reject reaches the client in order with replies to that
/// client's earlier messages. Servers answer it with a Rejected event and never
/// pass it to the engine.
inline constexpr auto kGatewayReject = static_cast<CommandType>(0xFF);

[[nodiscard]] constexpr Event gateway_reject_event(const Command& c) noexcept {
  Event e{};
  e.type = EventType::kRejected;
  e.symbol = c.symbol;
  e.order_id = c.order_id;
  e.reject_reason = RejectReason::kInvalidOrderId;
  return e;
}

struct GatewayStats {
  std::uint64_t messages_in = 0;
  std::uint64_t messages_out = 0;
  std::uint64_t protocol_errors = 0;
  std::uint64_t connections_accepted = 0;
  std::uint64_t disconnects = 0;
};

class Gateway {
 public:
  /// Listens on `port` (0 = pick a free port).
  Gateway(std::uint16_t port, bool loopback_only, CommandSink& sink);

  [[nodiscard]] std::uint16_t port() const noexcept { return port_; }

  /// Waits up to timeout_ms for socket activity, then accepts connections,
  /// reads and decodes input, and flushes pending output.
  void poll_once(int timeout_ms);

  /// Translates an engine event into client messages and queues them on the
  /// owning sessions' output buffers. Events for unknown sessions are dropped.
  void deliver(const Event& e);

  /// Tries to write all queued output without blocking.
  void flush();

  /// Adds an extra descriptor (e.g. a wake-up pipe) to the poll set. When it
  /// becomes readable, poll_once drains it and returns.
  void add_wakeup_fd(int fd);

  [[nodiscard]] std::size_t session_count() const noexcept { return sessions_.size(); }
  [[nodiscard]] const GatewayStats& stats() const noexcept { return stats_; }

  /// Largest number of queued output bytes before a slow client is disconnected.
  static constexpr std::size_t kMaxOutputBytes = std::size_t{8} << 20U;

 private:
  struct Session {
    Fd fd;
    std::uint32_t id = 0;
    std::vector<std::uint8_t> in;
    std::vector<std::uint8_t> out;
    std::size_t out_offset = 0;
    std::uint32_t next_in_seq = 1;
    std::uint32_t next_out_seq = 1;
    bool want_write = false;
  };

  void accept_all();
  void on_readable(Session& s);
  bool handle_message(Session& s, const proto::ClientMessage& msg);
  void send(Session& s, const proto::ServerMessage& msg);
  bool flush_session(Session& s);
  void close_session(std::uint32_t id);
  Session* find_session(std::uint32_t id);

  CommandSink& sink_;
  Fd listen_fd_;
  std::uint16_t port_ = 0;
  int wakeup_fd_ = -1;
  Poller poller_;
  std::unordered_map<std::uint32_t, Session> sessions_;
  std::unordered_map<int, std::uint32_t> session_by_fd_;
  std::vector<std::uint32_t> to_close_;
  std::vector<std::uint32_t> dirty_;  ///< Sessions with queued output.
  std::uint32_t next_session_ = 1;
  GatewayStats stats_;
};

}  // namespace matchbook::net
