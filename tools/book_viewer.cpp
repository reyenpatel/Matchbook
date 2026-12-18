// book_viewer: shows the top N price levels of one symbol, live, from the
// market data feed. Also shows the feed's sequence number and any gaps.
//
//   book_viewer [--group 239.255.0.1] [--port 30001] [--symbol 0] [--levels 10]

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <span>
#include <string>
#include <vector>

#include <poll.h>

#include "matchbook/book_builder.hpp"
#include "matchbook/net/socket.hpp"

namespace {

void draw(const matchbook::BookBuilder& b, matchbook::SymbolId symbol, std::size_t levels) {
  using matchbook::Side;
  const auto* book = b.book(symbol);
  const auto& st = b.stats();
  std::printf("\x1b[H\x1b[2J");  // cursor home, clear screen
  const char* status = "waiting for data";
  if (book != nullptr) {
    status = book->synced ? "SYNCED" : "STALE (waiting for snapshot)";
  }
  std::printf("matchbook book_viewer  symbol %u  %s\n", symbol, status);
  std::printf(
      "seq %llu  packets %llu  messages %llu  gaps %llu (lost %llu)  trades %llu\n\n",
      static_cast<unsigned long long>(b.next_expected_seq()),
      static_cast<unsigned long long>(st.packets), static_cast<unsigned long long>(st.messages),
      static_cast<unsigned long long>(st.gaps), static_cast<unsigned long long>(st.lost_messages),
      static_cast<unsigned long long>(st.trades));
  const auto bids = b.depth(symbol, Side::kBuy, levels);
  const auto asks = b.depth(symbol, Side::kSell, levels);
  std::printf("  %12s %10s | %-10s %-12s\n", "BID QTY", "BID", "ASK", "ASK QTY");
  std::printf("  ------------------------+-------------------------\n");
  for (std::size_t i = 0; i < levels; ++i) {
    std::string left(25, ' ');
    std::string right;
    std::array<char, 64> tmp{};
    if (i < bids.size()) {
      std::snprintf(tmp.data(), tmp.size(), "%12llu %10lld ",
                    static_cast<unsigned long long>(bids[i].quantity),
                    static_cast<long long>(bids[i].price));
      left = tmp.data();
    }
    if (i < asks.size()) {
      std::snprintf(tmp.data(), tmp.size(), " %-10lld %-12llu",
                    static_cast<long long>(asks[i].price),
                    static_cast<unsigned long long>(asks[i].quantity));
      right = tmp.data();
    }
    std::printf("  %s|%s\n", left.c_str(), right.c_str());
  }
  if (book != nullptr && book->last_trade_qty != 0) {
    std::printf("\n  last trade: %llu @ %lld\n",
                static_cast<unsigned long long>(book->last_trade_qty),
                static_cast<long long>(book->last_trade_price));
  }
  std::fflush(stdout);
}

}  // namespace

int main(int argc, char** argv) {
  std::string group = "239.255.0.1";
  std::uint16_t port = 30001;
  matchbook::SymbolId symbol = 0;
  std::size_t levels = 10;
  for (int i = 1; i + 1 < argc; i += 2) {
    const std::string arg = argv[i];
    const char* v = argv[i + 1];
    if (arg == "--group") {
      group = v;
    } else if (arg == "--port") {
      port = static_cast<std::uint16_t>(std::strtoul(v, nullptr, 10));
    } else if (arg == "--symbol") {
      symbol = static_cast<matchbook::SymbolId>(std::strtoul(v, nullptr, 10));
    } else if (arg == "--levels") {
      levels = std::strtoul(v, nullptr, 10);
    } else {
      std::fprintf(stderr, "usage: book_viewer [--group G] [--port P] [--symbol S] [--levels N]\n");
      return 2;
    }
  }
  try {
    const matchbook::net::Fd rx = matchbook::net::udp_receiver(group, port);
    matchbook::BookBuilder builder;
    std::array<std::uint8_t, 2048> buf{};
    auto last_draw = std::chrono::steady_clock::now();
    draw(builder, symbol, levels);
    while (true) {
      pollfd p{rx.get(), POLLIN, 0};
      ::poll(&p, 1, 50);
      for (auto r = matchbook::net::read_some(rx.get(), buf); r.bytes > 0;
           r = matchbook::net::read_some(rx.get(), buf)) {
        builder.on_packet(std::span(buf).first(r.bytes));
      }
      const auto now = std::chrono::steady_clock::now();
      if (now - last_draw >= std::chrono::milliseconds(100)) {
        draw(builder, symbol, levels);
        last_draw = now;
      }
    }
  } catch (const std::exception& e) {
    std::fprintf(stderr, "book_viewer: %s\n", e.what());
    return 1;
  }
}
