#include "matchbook/server.hpp"

#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

#include "matchbook/matching_engine.hpp"
#include "matchbook/net/gateway.hpp"
#include "matchbook/order_book.hpp"

namespace matchbook {

// Single-threaded server: the gateway thread decodes a command and runs the
// engine inline, then routes the resulting events straight back to clients.
struct Server::Impl final : net::CommandSink {
  explicit Impl(const ServerOptions& o) : gateway(o.port, o.loopback_only, *this) {
    for (SymbolId s = 0; s < o.symbols; ++s) {
      engine.add_symbol(s, o.symbol_config);
    }
    events.reserve(1024);
  }

  void on_command(const Command& cmd) override {
    events.clear();
    engine.process(cmd, events);
    for (const Event& e : events) {
      gateway.deliver(e);
    }
  }

  void run() {
    while (!stop_requested.load(std::memory_order_acquire)) {
      gateway.poll_once(5);
    }
  }

  MatchingEngine<FastConfig> engine;
  net::Gateway gateway;
  std::vector<Event> events;
  std::atomic<bool> stop_requested{false};
};

Server::Server(const ServerOptions& options) : impl_(std::make_unique<Impl>(options)) {}
Server::~Server() = default;

std::uint16_t Server::port() const noexcept {
  return impl_->gateway.port();
}

void Server::run() {
  impl_->run();
}

void Server::stop() noexcept {
  impl_->stop_requested.store(true, std::memory_order_release);
}

}  // namespace matchbook
