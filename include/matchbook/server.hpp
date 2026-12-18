#pragma once

// Server: wires the gateway, the matching engine and (from Milestone 10) the
// market data publisher together, either on one thread or on separate threads
// connected by SPSC ring buffers.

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

  struct Impl;

 private:
  std::unique_ptr<Impl> impl_;
};

}  // namespace matchbook
