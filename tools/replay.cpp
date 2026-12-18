// replay: feeds orders from a CSV file straight into the matching engine (no
// network) for reproducible runs, and prints throughput plus a checksum of every
// event produced. The same file always gives the same checksum, on any machine
// and with any book configuration, which demonstrates determinism.
//
//   replay --generate N [--seed S] [--symbols K] --out orders.csv
//   replay orders.csv [--config fast|baseline|ladder|pooled] [--repeat R] [--print-events]
//
// CSV columns (header line required):
//   type,symbol,order_id,side,order_type,tif,price,quantity
//   type: N (new), C (cancel), M (modify); side: B/S; order_type: L/M; tif: GTC/IOC/FOK

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "matchbook/matching_engine.hpp"
#include "matchbook/order_book.hpp"
#include "matchbook/util/order_flow.hpp"

namespace {

using namespace matchbook;

constexpr SymbolConfig kSymbol{1, 100'000, 1U << 16U};

std::string to_csv(const Command& c) {
  std::ostringstream s;
  const char* type = c.type == CommandType::kNew ? "N" : c.type == CommandType::kCancel ? "C" : "M";
  const char* tif = c.tif == TimeInForce::kIoc ? "IOC" : c.tif == TimeInForce::kFok ? "FOK" : "GTC";
  s << type << ',' << c.symbol << ',' << c.order_id << ',' << (c.side == Side::kBuy ? 'B' : 'S')
    << ',' << (c.order_type == OrderType::kLimit ? 'L' : 'M') << ',' << tif << ',' << c.price << ','
    << c.quantity;
  return s.str();
}

bool from_csv(const std::string& line, Command& c) {
  std::stringstream s(line);
  std::string f[8];  // NOLINT(modernize-avoid-c-arrays,cppcoreguidelines-avoid-c-arrays)
  for (auto& field : f) {
    if (!std::getline(s, field, ',')) {
      return false;
    }
  }
  c = Command{};
  c.type = f[0] == "N"   ? CommandType::kNew
           : f[0] == "C" ? CommandType::kCancel
                         : CommandType::kModify;
  c.symbol = static_cast<SymbolId>(std::stoul(f[1]));
  c.order_id = std::stoull(f[2]);
  c.side = f[3] == "S" ? Side::kSell : Side::kBuy;
  c.order_type = f[4] == "M" ? OrderType::kMarket : OrderType::kLimit;
  c.tif = f[5] == "IOC" ? TimeInForce::kIoc : f[5] == "FOK" ? TimeInForce::kFok : TimeInForce::kGtc;
  c.price = std::stoll(f[6]);
  c.quantity = static_cast<Quantity>(std::stoul(f[7]));
  return true;
}

int generate(std::uint64_t n, std::uint64_t seed, std::uint32_t symbols, const std::string& out) {
  std::ofstream f(out);
  if (!f) {
    std::cerr << "replay: cannot write " << out << "\n";
    return 1;
  }
  f << "type,symbol,order_id,side,order_type,tif,price,quantity\n";
  std::vector<util::OrderFlow> flows;
  for (std::uint32_t s = 0; s < symbols; ++s) {
    util::FlowParams p;
    p.symbol = s;
    p.min_price = kSymbol.min_price;
    p.max_price = kSymbol.max_price;
    p.start_mid = 50'000;
    p.depth_ticks = 50;
    flows.emplace_back(seed * 7919 + s, p);
  }
  util::Rng pick(seed);
  for (std::uint64_t i = 0; i < n; ++i) {
    f << to_csv(flows[pick.below(symbols)].next()) << '\n';
  }
  std::cout << "replay: wrote " << n << " commands for " << symbols << " symbols to " << out
            << "\n";
  return 0;
}

/// FNV-1a over every field of every event.
struct Checksum {
  std::uint64_t h = 1469598103934665603ULL;
  void add(std::uint64_t v) {
    for (int i = 0; i < 8; ++i) {
      h = (h ^ ((v >> (8 * i)) & 0xFFU)) * 1099511628211ULL;
    }
  }
  void add(const Event& e) {
    add(static_cast<std::uint64_t>(e.type) | (static_cast<std::uint64_t>(e.side) << 8U) |
        (static_cast<std::uint64_t>(e.reject_reason) << 16U) |
        (static_cast<std::uint64_t>(e.cancel_reason) << 24U) |
        (static_cast<std::uint64_t>(e.symbol) << 32U));
    add(e.order_id);
    add(e.maker_order_id);
    add(static_cast<std::uint64_t>(e.price));
    add(static_cast<std::uint64_t>(e.ask_price));
    add(e.quantity);
    add(e.ask_quantity);
    add((static_cast<std::uint64_t>(e.maker_remaining) << 32U) | e.taker_remaining);
  }
};

template <class Config>
MatchingEngine<Config> make_engine(const std::vector<Command>& cmds) {
  std::uint32_t max_symbol = 0;
  for (const auto& c : cmds) {
    max_symbol = std::max(max_symbol, c.symbol);
  }
  MatchingEngine<Config> engine;
  for (SymbolId s = 0; s <= max_symbol; ++s) {
    engine.add_symbol(s, kSymbol);
  }
  return engine;
}

template <class Config>
int run(const std::vector<Command>& cmds, int repeat, bool print) {
  std::vector<Event> out;
  out.reserve(1024);

  // Pass 1 (untimed): checksum every event, optionally print them.
  std::uint64_t events = 0;
  std::uint64_t trades = 0;
  Checksum sum;
  {
    auto engine = make_engine<Config>(cmds);
    for (const Command& c : cmds) {
      out.clear();
      engine.process(c, out);
      for (const Event& e : out) {
        sum.add(e);
        trades += e.type == EventType::kTrade ? 1 : 0;
        if (print) {
          std::printf("event type=%d sym=%u id=%llu px=%lld qty=%llu\n", static_cast<int>(e.type),
                      e.symbol, static_cast<unsigned long long>(e.order_id),
                      static_cast<long long>(e.price), static_cast<unsigned long long>(e.quantity));
        }
      }
      events += out.size();
    }
  }

  // Timed passes: the engine only, on a fresh engine each time.
  double best = 1e300;
  for (int r = 0; r < repeat; ++r) {
    auto engine = make_engine<Config>(cmds);
    const auto start = std::chrono::steady_clock::now();
    for (const Command& c : cmds) {
      out.clear();
      engine.process(c, out);
    }
    const double secs =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    best = std::min(best, secs);
  }
  std::printf("replay: %zu commands -> %llu events (%llu trades)\n", cmds.size(),
              static_cast<unsigned long long>(events), static_cast<unsigned long long>(trades));
  std::printf("replay: best of %d: %.3f s, %.2f M commands/s, %.1f ns/command\n", repeat, best,
              static_cast<double>(cmds.size()) / best / 1e6,
              best * 1e9 / static_cast<double>(cmds.size()));
  std::printf("replay: event checksum %016llx\n", static_cast<unsigned long long>(sum.h));
  return 0;
}

void usage() {
  std::cerr << "usage: replay --generate N [--seed S] [--symbols K] --out FILE\n"
               "       replay FILE [--config fast|baseline|ladder|pooled] [--repeat R] "
               "[--print-events]\n";
}

}  // namespace

int main(int argc, char** argv) {
  std::string file;
  std::string out;
  std::string config = "fast";
  std::uint64_t generate_n = 0;
  std::uint64_t seed = 1;
  std::uint32_t symbols = 4;
  int repeat = 3;
  bool print = false;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    auto next = [&]() -> std::string {
      if (i + 1 >= argc) {
        usage();
        std::exit(2);
      }
      return argv[++i];
    };
    if (a == "--generate") {
      generate_n = std::stoull(next());
    } else if (a == "--seed") {
      seed = std::stoull(next());
    } else if (a == "--symbols") {
      symbols = static_cast<std::uint32_t>(std::stoul(next()));
    } else if (a == "--out") {
      out = next();
    } else if (a == "--config") {
      config = next();
    } else if (a == "--repeat") {
      repeat = std::stoi(next());
    } else if (a == "--print-events") {
      print = true;
    } else if (!a.empty() && a[0] != '-') {
      file = a;
    } else {
      usage();
      return 2;
    }
  }
  if (generate_n != 0) {
    if (out.empty() || symbols == 0) {
      usage();
      return 2;
    }
    return generate(generate_n, seed, symbols, out);
  }
  if (file.empty()) {
    usage();
    return 2;
  }
  std::ifstream in(file);
  if (!in) {
    std::cerr << "replay: cannot read " << file << "\n";
    return 1;
  }
  std::vector<Command> cmds;
  std::string line;
  std::getline(in, line);  // header
  std::size_t line_no = 1;
  while (std::getline(in, line)) {
    ++line_no;
    Command c;
    if (line.empty()) {
      continue;
    }
    if (!from_csv(line, c)) {
      std::cerr << "replay: bad line " << line_no << ": " << line << "\n";
      return 1;
    }
    cmds.push_back(c);
  }
  if (config == "fast") {
    return run<FastConfig>(cmds, repeat, print);
  }
  if (config == "baseline") {
    return run<BaselineConfig>(cmds, repeat, print);
  }
  if (config == "ladder") {
    return run<LadderConfig>(cmds, repeat, print);
  }
  if (config == "pooled") {
    return run<PooledConfig>(cmds, repeat, print);
  }
  usage();
  return 2;
}
