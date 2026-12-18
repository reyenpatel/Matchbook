#include "matchbook/server.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "matchbook/matching_engine.hpp"
#include "matchbook/md_publisher.hpp"
#include "matchbook/net/gateway.hpp"
#include "matchbook/net/socket.hpp"
#include "matchbook/order_book.hpp"
#include "matchbook/spsc_ring.hpp"

namespace matchbook {

using Engine = MatchingEngine<FastConfig>;

struct Server::Impl {
  Impl() = default;
  Impl(const Impl&) = delete;
  Impl& operator=(const Impl&) = delete;
  Impl(Impl&&) = delete;
  Impl& operator=(Impl&&) = delete;
  virtual ~Impl() = default;

  [[nodiscard]] virtual std::uint16_t port() const noexcept = 0;
  virtual void run() = 0;
  [[nodiscard]] virtual std::string summary() const = 0;

  std::atomic<bool> stop_requested{false};
};

namespace {

void add_symbols(Engine& engine, const ServerOptions& o) {
  for (SymbolId s = 0; s < o.symbols; ++s) {
    engine.add_symbol(s, o.symbol_config);
  }
}

std::unique_ptr<MdPublisher> make_publisher(const ServerOptions& o) {
  if (!o.market_data) {
    return nullptr;
  }
  return std::make_unique<MdPublisher>(o.md_group, o.md_port,
                                       std::chrono::milliseconds(o.snapshot_interval_ms));
}

std::string describe(const net::GatewayStats& g, const MdPublisher* p) {
  std::string s = "order entry: " + std::to_string(g.messages_in) + " messages in, " +
                  std::to_string(g.messages_out) + " out, " +
                  std::to_string(g.connections_accepted) + " connections, " +
                  std::to_string(g.protocol_errors) + " protocol errors";
  if (p != nullptr) {
    const MdStats& m = p->stats();
    const double per_packet =
        m.packets == 0 ? 0.0 : static_cast<double>(m.messages) / static_cast<double>(m.packets);
    s += "\nmarket data: " + std::to_string(m.messages) + " messages in " +
         std::to_string(m.packets) + " packets (" + std::to_string(per_packet).substr(0, 5) +
         " per packet), " + std::to_string(m.snapshots) + " snapshots, " +
         std::to_string(m.send_errors) + " send errors";
  }
  return s;
}

/// True for events that go on the market data feed.
bool is_market_data_event(const Event& e) {
  return e.type == EventType::kLevelUpdate || e.type == EventType::kTrade;
}

/// True for events that answer a specific order (sent back over order entry).
bool is_order_entry_event(const Event& e) {
  switch (e.type) {
    case EventType::kAccepted:
    case EventType::kRejected:
    case EventType::kTrade:  // fills for both sides
    case EventType::kCancelled:
    case EventType::kModified:
      return true;
    default:
      return false;
  }
}

// ---- Single-threaded ---------------------------------------------------------

// The gateway thread decodes a command, runs the engine inline, and routes the
// events straight back to clients.
class InlineServer final : public Server::Impl, public net::CommandSink {
 public:
  explicit InlineServer(const ServerOptions& o)
      : gateway_(o.port, o.loopback_only, *this), publisher_(make_publisher(o)) {
    add_symbols(engine_, o);
    events_.reserve(1024);
  }

  [[nodiscard]] std::uint16_t port() const noexcept override { return gateway_.port(); }
  [[nodiscard]] std::string summary() const override {
    return describe(gateway_.stats(), publisher_.get());
  }

  void on_command(const Command& cmd) override {
    if (cmd.type == net::kGatewayReject) {
      gateway_.deliver(net::gateway_reject_event(cmd));
      return;
    }
    events_.clear();
    engine_.process(cmd, events_);
    for (const Event& e : events_) {
      if (is_order_entry_event(e)) {
        gateway_.deliver(e);
      }
      if (publisher_ && is_market_data_event(e)) {
        publisher_->on_event(e);
      }
    }
  }

  void run() override {
    while (!stop_requested.load(std::memory_order_acquire)) {
      gateway_.poll_once(5);
      if (publisher_) {
        publisher_->flush();  // one datagram per poll iteration, not per event
        publisher_->tick(std::chrono::steady_clock::now());
      }
    }
  }

 private:
  Engine engine_;
  net::Gateway gateway_;
  std::unique_ptr<MdPublisher> publisher_;
  std::vector<Event> events_;
};

// ---- Multi-threaded ----------------------------------------------------------
//
//   gateway thread ──cmd ring──> matching thread ──response ring──> gateway thread
//                                       └──────market data ring──> publisher thread
//
// The gateway thread owns every TCP socket, so only it reads and writes them.
// The matching thread owns the engine. The publisher thread owns the UDP socket
// and its level-2 view. They share nothing except the SPSC rings and a
// "gateway is asleep" flag used to wake it through a pipe.
class ThreadedServer final : public Server::Impl, public net::CommandSink {
 public:
  explicit ThreadedServer(const ServerOptions& o)
      : gateway_(o.port, o.loopback_only, *this),
        wake_(net::make_pipe()),
        commands_(std::make_unique<CommandRing>()),
        responses_(std::make_unique<EventRing>()),
        md_events_(std::make_unique<EventRing>()),
        publisher_(make_publisher(o)) {
    add_symbols(engine_, o);
    gateway_.add_wakeup_fd(wake_.read_end.get());
  }

  [[nodiscard]] std::uint16_t port() const noexcept override { return gateway_.port(); }
  [[nodiscard]] std::string summary() const override {
    return describe(gateway_.stats(), publisher_.get());
  }

  // Gateway thread: hand a decoded command to the matching thread.
  void on_command(const Command& cmd) override {
    while (!commands_->try_push(cmd)) {
      // Backpressure. Keep draining responses while we wait, otherwise the matching
      // thread could block on a full response ring and neither side would progress.
      drain_responses();
      std::this_thread::yield();
    }
  }

  void run() override {
    std::thread matcher([this] { matching_loop(); });
    std::thread publisher;
    if (publisher_) {
      publisher = std::thread([this] { publisher_loop(); });
    }
    while (!stop_requested.load(std::memory_order_acquire)) {
      const bool worked = drain_responses() > 0;
      gateway_.flush();
      int timeout_ms = 0;
      if (!worked) {
        // About to block in poll(). Announce it, then re-check the ring. The
        // seq_cst fences here and in wake_gateway() guarantee that either we
        // see the matcher's new response, or the matcher sees our flag and
        // writes to the wake pipe. Without them, both could miss each other.
        gateway_sleeping_.store(true, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_seq_cst);
        if (responses_->empty()) {
          timeout_ms = 5;  // also bounds latency if a wake-up were ever missed
        }
      }
      gateway_.poll_once(timeout_ms);
      gateway_sleeping_.store(false, std::memory_order_relaxed);
    }
    matcher.join();
    if (publisher.joinable()) {
      publisher.join();
    }
    drain_responses();
    gateway_.flush();
  }

 private:
  using CommandRing = SpscRing<Command, 1U << 16U>;
  using EventRing = SpscRing<Event, 1U << 16U>;

  std::size_t drain_responses() {
    std::size_t n = 0;
    Event e{};
    while (responses_->try_pop(e)) {
      gateway_.deliver(e);
      ++n;
    }
    return n;
  }

  // Matching thread: pop commands, run the engine, push order-entry events back.
  void matching_loop() {
    std::vector<Event> out;
    out.reserve(1024);
    Command cmd{};
    unsigned idle_spins = 0;
    while (!stop_requested.load(std::memory_order_acquire)) {
      if (!commands_->try_pop(cmd)) {
        // Spin briefly for low latency, then yield so an idle server does not
        // monopolize a core on a laptop.
        if (++idle_spins > 256) {
          std::this_thread::yield();
        }
        continue;
      }
      idle_spins = 0;
      out.clear();
      if (cmd.type == net::kGatewayReject) {
        out.push_back(net::gateway_reject_event(cmd));
      } else {
        engine_.process(cmd, out);
      }
      for (const Event& e : out) {
        if (is_order_entry_event(e)) {
          push_response(e);
        }
        if (publisher_ && is_market_data_event(e)) {
          // Publisher is behind: apply backpressure (but never block shutdown).
          while (!md_events_->try_push(e) && !stop_requested.load(std::memory_order_acquire)) {
            std::this_thread::yield();
          }
        }
      }
      wake_gateway();
    }
  }

  // Publisher thread: drain market data events, batch them into datagrams, and
  // send a packet whenever the ring runs dry (end of a burst) or a packet fills.
  void publisher_loop() {
    Event e{};
    unsigned idle_spins = 0;
    while (!stop_requested.load(std::memory_order_acquire)) {
      if (md_events_->try_pop(e)) {
        idle_spins = 0;
        publisher_->on_event(e);
        continue;
      }
      publisher_->flush();
      publisher_->tick(std::chrono::steady_clock::now());
      if (++idle_spins > 256) {
        std::this_thread::sleep_for(std::chrono::microseconds(50));
      }
    }
    while (md_events_->try_pop(e)) {
      publisher_->on_event(e);
    }
    publisher_->flush();
  }

  void push_response(const Event& e) {
    while (!responses_->try_push(e) && !stop_requested.load(std::memory_order_acquire)) {
      wake_gateway();
      std::this_thread::yield();
    }
  }

  void wake_gateway() {
    std::atomic_thread_fence(std::memory_order_seq_cst);
    if (gateway_sleeping_.load(std::memory_order_relaxed)) {
      net::notify(wake_.write_end.get());
    }
  }

  Engine engine_;  // touched only by the matching thread after construction
  net::Gateway gateway_;
  net::Pipe wake_;
  std::unique_ptr<CommandRing> commands_;
  std::unique_ptr<EventRing> responses_;
  std::unique_ptr<EventRing> md_events_;
  std::unique_ptr<MdPublisher> publisher_;  // touched only by the publisher thread
  alignas(kCacheLineSize) std::atomic<bool> gateway_sleeping_{false};
};

}  // namespace

Server::Server(const ServerOptions& options) {
  if (options.threaded) {
    impl_ = std::make_unique<ThreadedServer>(options);
  } else {
    impl_ = std::make_unique<InlineServer>(options);
  }
}

Server::~Server() = default;

std::uint16_t Server::port() const noexcept {
  return impl_->port();
}

void Server::run() {
  impl_->run();
}

std::string Server::summary() const {
  return impl_->summary();
}

void Server::stop() noexcept {
  impl_->stop_requested.store(true, std::memory_order_release);
}

}  // namespace matchbook
