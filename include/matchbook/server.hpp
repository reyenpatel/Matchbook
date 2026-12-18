#pragma once

// Server: wires the gateway, the matching engine and the market data publisher
// together, either on one thread or on three threads connected by SPSC ring buffers.

#include <cstdint>
#include <memory>
#include <string>

#include "matchbook/types.hpp"

namespace matchbook {

struct ServerOptions {
  std::uint16_t port = 9000;  ///< Order entry TCP port (0 = pick a free port).
  bool loopback_only = true;  ///< Listen on 127.0.0.1 only.
  std::uint32_t symbols = 4;  ///< Symbols 0..symbols-1 are created.
  SymbolConfig symbol_config{1, 100'000, 1U << 16U};
  /// true: gateway and matching engine on separate threads joined by ring buffers.
  /// false: everything on one thread (simpler; useful as a latency baseline).
  bool threaded = true;

  /// Market data feed. A multicast group (224.0.0.0/4) is sent on the loopback
  /// interface; any other address is plain UDP unicast (e.g. 127.0.0.1).
  bool market_data = true;
  std::string md_group = "239.255.0.1";
  std::uint16_t md_port = 30001;
  /// How often a full book snapshot is sent in the feed (for late joiners and gap recovery).
  std::uint32_t snapshot_interval_ms = 1000;
};

class Server {
 public:
  explicit Server(const ServerOptions& options);
  Server(const Server&) = delete;
  Server& operator=(const Server&) = delete;
  Server(Server&&) = delete;
  Server& operator=(Server&&) = delete;
  ~Server();

  /// The order entry port actually bound.
  [[nodiscard]] std::uint16_t port() const noexcept;

  /// Runs until stop() is called. Blocks the calling thread (it becomes the gateway thread).
  void run();

  /// Asks run() to return. Safe to call from any thread or a signal handler.
  void stop() noexcept;

  /// Human-readable counters (messages, connections, market data packets).
  /// Call after run() has returned.
  [[nodiscard]] std::string summary() const;

  struct Impl;

 private:
  std::unique_ptr<Impl> impl_;
};

}  // namespace matchbook
