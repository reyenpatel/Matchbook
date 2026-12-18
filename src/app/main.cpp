// matchbook_server: the order book server.
//
//   matchbook_server [--port 9000] [--symbols 4] [--min-price 1] [--max-price 100000]
//                    [--any-interface] [--single-thread]
//                    [--md-group 239.255.0.1] [--md-port 30001] [--snapshot-ms 1000]
//                    [--no-market-data]

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <string>

#include "matchbook/net/socket.hpp"
#include "matchbook/server.hpp"

namespace {

// A signal handler can only reach the server through a global.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
matchbook::Server* g_server = nullptr;

extern "C" void on_signal(int /*sig*/) {
  if (g_server != nullptr) {
    g_server->stop();
  }
}

void usage() {
  std::fputs(
      "usage: matchbook_server [--port N] [--symbols N] [--min-price P] [--max-price P]\n"
      "                        [--any-interface] [--single-thread]\n"
      "                        [--md-group ADDR] [--md-port N] [--snapshot-ms N] "
      "[--no-market-data]\n",
      stderr);
}

}  // namespace

int main(int argc, char** argv) {
  matchbook::ServerOptions opt;
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    auto value = [&]() -> long long {
      if (i + 1 >= argc) {
        usage();
        std::exit(2);
      }
      return std::strtoll(argv[++i], nullptr, 10);
    };
    if (arg == "--port") {
      opt.port = static_cast<std::uint16_t>(value());
    } else if (arg == "--symbols") {
      opt.symbols = static_cast<std::uint32_t>(value());
    } else if (arg == "--min-price") {
      opt.symbol_config.min_price = value();
    } else if (arg == "--max-price") {
      opt.symbol_config.max_price = value();
    } else if (arg == "--any-interface") {
      opt.loopback_only = false;
    } else if (arg == "--single-thread") {
      opt.threaded = false;
    } else if (arg == "--md-group" && i + 1 < argc) {
      opt.md_group = argv[++i];
    } else if (arg == "--md-port") {
      opt.md_port = static_cast<std::uint16_t>(value());
    } else if (arg == "--no-market-data") {
      opt.market_data = false;
    } else if (arg == "--snapshot-ms") {
      opt.snapshot_interval_ms = static_cast<std::uint32_t>(value());
    } else {
      usage();
      return 2;
    }
  }
  try {
    matchbook::net::ignore_sigpipe();
    matchbook::Server server(opt);
    g_server = &server;
    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);
    std::printf("matchbook_server: order entry on port %u, %u symbols, prices %lld..%lld, %s\n",
                server.port(), opt.symbols, static_cast<long long>(opt.symbol_config.min_price),
                static_cast<long long>(opt.symbol_config.max_price),
                opt.threaded ? "threaded" : "single-threaded");
    if (opt.market_data) {
      std::printf("matchbook_server: market data on %s:%u\n", opt.md_group.c_str(), opt.md_port);
    }
    std::fflush(stdout);
    server.run();
    g_server = nullptr;
    std::printf("matchbook_server: stopped\n%s\n", server.summary().c_str());
  } catch (const std::exception& e) {
    std::fprintf(stderr, "matchbook_server: %s\n", e.what());
    return 1;
  }
  return 0;
}
