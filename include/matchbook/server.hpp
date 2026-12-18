#pragma once

// Server: wires the gateway and the matching engine together.

#include <atomic>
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

  /// Runs until stop() is called.
  void run();

  /// Asks run() to return. Safe to call from any thread or a signal handler.
  void stop() noexcept;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace matchbook
