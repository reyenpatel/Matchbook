// loadgen: sends realistic random order flow to matchbook_server and reports
// throughput and send-to-acknowledgment latency.
//
//   loadgen [--host 127.0.0.1] [--port 9000] [--rate 100000] [--duration 10]
//           [--connections 4] [--symbols 4] [--seed 1] [--window 50000]
//
// --rate is the total target rate in orders per second across all
// connections (0 = as fast as the in-flight window allows).
//
// Latency is measured from each order's *intended* send time on the rate
// schedule, not from when it was actually written. If the server (or loadgen
// itself) stalls, the orders that should have been sent during the stall are
// charged for the wait. Measuring from the actual send time instead would hide
// stalls ("coordinated omission").
//
// Each request gets exactly one primary reply (Accepted or Rejected for a new
// order, Cancelled or Rejected for a cancel, Modified or Rejected for a modify),
// and replies arrive in request order per connection, so a FIFO of send times
// per connection matches replies to requests.

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <exception>
#include <memory>
#include <string>
#include <variant>
#include <vector>

#include <poll.h>

#include "matchbook/net/client.hpp"
#include "matchbook/protocol.hpp"
#include "matchbook/util/histogram.hpp"
#include "matchbook/util/order_flow.hpp"

namespace {

using Clock = std::chrono::steady_clock;
using matchbook::Command;
using matchbook::CommandType;
namespace proto = matchbook::proto;

struct Options {
  std::string host = "127.0.0.1";
  std::uint16_t port = 9000;
  double rate = 100'000;
  double duration_s = 10;
  std::size_t connections = 4;
  std::uint32_t symbols = 4;
  std::uint64_t seed = 1;
  std::size_t window = 50'000;  ///< Max requests in flight per connection.
  matchbook::Price min_price = 1;
  matchbook::Price max_price = 100'000;
};

struct Conn {
  std::unique_ptr<matchbook::net::OrderEntryClient> client;
  std::unique_ptr<matchbook::util::OrderFlow> flow;
  std::deque<Clock::time_point> in_flight;  // intended send times, in request order
  std::vector<proto::ServerMessage> inbox;
};

struct Totals {
  std::uint64_t sent = 0;
  std::uint64_t acked = 0;
  std::uint64_t accepted = 0;
  std::uint64_t rejected = 0;
  std::uint64_t fills = 0;
  std::uint64_t cancels = 0;
};

proto::ClientMessage to_message(const Command& c) {
  switch (c.type) {
    case CommandType::kNew:
      return proto::NewOrderMsg{c.order_id, c.price,      c.symbol, c.quantity,
                                c.side,     c.order_type, c.tif};
    case CommandType::kCancel:
      return proto::CancelMsg{c.order_id, c.symbol};
    default:
      return proto::ModifyMsg{c.order_id, c.price, c.symbol, c.quantity};
  }
}

bool is_primary(const proto::ServerMessage& m) {
  if (const auto* c = std::get_if<proto::CancelledMsg>(&m)) {
    return c->reason == matchbook::CancelReason::kUser;
  }
  return !std::holds_alternative<proto::FillMsg>(m);
}

void usage() {
  std::fputs(
      "usage: loadgen [--host H] [--port P] [--rate ORDERS_PER_SEC] [--duration SEC]\n"
      "               [--connections N] [--symbols N] [--seed S] [--window N]\n"
      "               [--min-price P] [--max-price P]\n",
      stderr);
}

Options parse(int argc, char** argv) {
  Options o;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    if (i + 1 >= argc) {
      usage();
      std::exit(2);
    }
    const char* v = argv[++i];
    if (a == "--host") {
      o.host = v;
    } else if (a == "--port") {
      o.port = static_cast<std::uint16_t>(std::strtoul(v, nullptr, 10));
    } else if (a == "--rate") {
      o.rate = std::strtod(v, nullptr);
    } else if (a == "--duration") {
      o.duration_s = std::strtod(v, nullptr);
    } else if (a == "--connections") {
      o.connections = std::strtoul(v, nullptr, 10);
    } else if (a == "--symbols") {
      o.symbols = static_cast<std::uint32_t>(std::strtoul(v, nullptr, 10));
    } else if (a == "--seed") {
      o.seed = std::strtoull(v, nullptr, 10);
    } else if (a == "--window") {
      o.window = std::strtoul(v, nullptr, 10);
    } else if (a == "--min-price") {
      o.min_price = std::strtoll(v, nullptr, 10);
    } else if (a == "--max-price") {
      o.max_price = std::strtoll(v, nullptr, 10);
    } else {
      usage();
      std::exit(2);
    }
  }
  if (o.connections == 0 || o.symbols == 0) {
    usage();
    std::exit(2);
  }
  return o;
}

double us(std::uint64_t ns) {
  return static_cast<double>(ns) / 1000.0;
}

}  // namespace

int main(int argc, char** argv) {
  const Options opt = parse(argc, argv);
  std::vector<Conn> conns(opt.connections);
  try {
    for (std::size_t i = 0; i < conns.size(); ++i) {
      matchbook::util::FlowParams p;
      p.symbol = static_cast<matchbook::SymbolId>(i % opt.symbols);
      p.min_price = opt.min_price;
      p.max_price = opt.max_price;
      p.start_mid = (opt.min_price + opt.max_price) / 2;
      p.depth_ticks = 50;
      p.pct_limit = 58;  // no deliberately invalid input in load tests
      conns[i].client = std::make_unique<matchbook::net::OrderEntryClient>(opt.host, opt.port);
      conns[i].flow = std::make_unique<matchbook::util::OrderFlow>(opt.seed * 1000 + i, p);
    }
  } catch (const std::exception& e) {
    std::fprintf(stderr, "loadgen: cannot connect to %s:%u: %s\n", opt.host.c_str(), opt.port,
                 e.what());
    return 1;
  }

  matchbook::util::LatencyHistogram hist;
  Totals t;
  const auto start = Clock::now();
  const auto send_until = start + std::chrono::duration_cast<Clock::duration>(
                                      std::chrono::duration<double>(opt.duration_s));
  const auto give_up = send_until + std::chrono::seconds(10);
  const bool unlimited = opt.rate <= 0;
  const auto interval = std::chrono::duration_cast<Clock::duration>(
      std::chrono::duration<double>(unlimited ? 0.0 : 1.0 / opt.rate));
  auto next_send = start;
  std::size_t rr = 0;
  std::vector<pollfd> pfds(conns.size());
  bool failed = false;

  auto in_flight_total = [&] {
    std::size_t n = 0;
    for (const auto& c : conns) {
      n += c.in_flight.size();
    }
    return n;
  };

  while (!failed) {
    auto now = Clock::now();
    if (now >= give_up || (now >= send_until && in_flight_total() == 0)) {
      break;
    }
    // Send everything that is due (or fill the window when unlimited).
    std::size_t burst = 0;
    while (now < send_until && (unlimited || next_send <= now) && burst < 4096) {
      Conn& c = conns[rr];
      if (c.in_flight.size() >= opt.window) {
        break;  // window full: the delay still counts, since latency uses next_send
      }
      c.client->send(to_message(c.flow->next()));
      c.in_flight.push_back(unlimited ? now : next_send);
      next_send += interval;
      ++t.sent;
      ++burst;
      rr = (rr + 1) % conns.size();
    }
    for (std::size_t i = 0; i < conns.size(); ++i) {
      if (!conns[i].client->flush()) {
        std::fprintf(stderr, "loadgen: connection %zu failed while sending\n", i);
        failed = true;
      }
      pfds[i] = pollfd{conns[i].client->fd(), POLLIN, 0};
    }
    // While sending, busy-poll: poll() only has millisecond resolution, and
    // sleeping even 1 ms would delay sends that are due every few microseconds.
    // Once sending is done, block briefly while the last replies arrive.
    const int timeout_ms = now < send_until ? 0 : 1;
    ::poll(pfds.data(), static_cast<nfds_t>(pfds.size()), timeout_ms);
    now = Clock::now();
    for (std::size_t i = 0; i < conns.size(); ++i) {
      Conn& c = conns[i];
      c.inbox.clear();
      if (!c.client->receive(c.inbox)) {
        std::fprintf(stderr, "loadgen: connection %zu closed by server\n", i);
        failed = true;
      }
      for (const auto& m : c.inbox) {
        if (std::holds_alternative<proto::FillMsg>(m)) {
          ++t.fills;
        } else if (std::holds_alternative<proto::CancelledMsg>(m)) {
          ++t.cancels;
        }
        if (!is_primary(m) || c.in_flight.empty()) {
          continue;
        }
        const auto sent_at = c.in_flight.front();
        c.in_flight.pop_front();
        hist.record(static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(now - sent_at).count()));
        ++t.acked;
        if (std::holds_alternative<proto::AcceptedMsg>(m)) {
          ++t.accepted;
        } else if (std::holds_alternative<proto::RejectedMsg>(m)) {
          ++t.rejected;
        }
      }
    }
  }

  const double elapsed = std::chrono::duration<double>(Clock::now() - start).count();
  const double send_window = std::min(elapsed, opt.duration_s);
  std::printf(
      "loadgen: %zu connections, %u symbols, target %s, %.1f s\n", conns.size(), opt.symbols,
      unlimited ? "unlimited" : (std::to_string(static_cast<long long>(opt.rate)) + "/s").c_str(),
      opt.duration_s);
  std::printf("  requests sent      %llu\n", static_cast<unsigned long long>(t.sent));
  std::printf("  replies received   %llu (accepted %llu, rejected %llu)\n",
              static_cast<unsigned long long>(t.acked), static_cast<unsigned long long>(t.accepted),
              static_cast<unsigned long long>(t.rejected));
  std::printf("  fills / cancels    %llu / %llu\n", static_cast<unsigned long long>(t.fills),
              static_cast<unsigned long long>(t.cancels));
  std::printf("  throughput         %.0f requests/s\n", static_cast<double>(t.acked) / send_window);
  std::printf(
      "  latency (us)       p50 %.1f  p90 %.1f  p99 %.1f  p99.9 %.1f  max %.1f  mean %.1f\n",
      us(hist.percentile(50)), us(hist.percentile(90)), us(hist.percentile(99)),
      us(hist.percentile(99.9)), us(hist.max()), hist.mean() / 1000.0);
  if (t.acked != t.sent) {
    std::printf("  WARNING: %llu requests got no reply\n",
                static_cast<unsigned long long>(t.sent - t.acked));
  }
  return failed || t.acked != t.sent ? 1 : 0;
}
