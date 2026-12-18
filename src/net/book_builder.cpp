#include "matchbook/book_builder.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "matchbook/market_data.hpp"

namespace matchbook {

bool BookBuilder::on_packet(std::span<const std::uint8_t> data) {
  md::PacketHeader h;
  std::array<md::Message, md::kMaxMessagesPerPacket> msgs{};
  if (md::decode_packet(data, h, msgs) != md::PacketStatus::kOk) {
    ++stats_.bad_packets;
    return false;
  }
  ++stats_.packets;
  if (expected_ != 0 && h.first_seq < expected_) {
    ++stats_.stale_packets;  // duplicate or reordered: already applied or skipped
    return true;
  }
  if (expected_ != 0 && h.first_seq > expected_) {
    ++stats_.gaps;
    stats_.lost_messages += h.first_seq - expected_;
    for (auto& [symbol, book] : books_) {
      book.synced = false;  // we missed updates: wait for the next snapshot
    }
  }
  expected_ = h.first_seq + h.count;
  for (std::size_t i = 0; i < h.count; ++i) {
    apply(msgs[i]);
  }
  stats_.messages += h.count;
  return true;
}

void BookBuilder::apply(const md::Message& m) {
  switch (m.type) {
    case md::MsgType::kLevelUpdate: {
      auto it = books_.find(m.symbol);
      if (it == books_.end() || !it->second.synced) {
        return;
      }
      auto set = [&](auto& side) {
        if (m.quantity == 0) {
          side.erase(m.price);
        } else {
          side[m.price] = m.quantity;
        }
      };
      if (m.side == Side::kBuy) {
        set(it->second.bids);
      } else {
        set(it->second.asks);
      }
      break;
    }
    case md::MsgType::kTrade: {
      SymbolBook& b = books_[m.symbol];
      b.last_trade_price = m.price;
      b.last_trade_qty = m.quantity;
      ++stats_.trades;
      break;
    }
    case md::MsgType::kSnapshotBegin: {
      SymbolBook& b = books_[m.symbol];
      b.synced = false;
      b.bids.clear();
      b.asks.clear();
      break;
    }
    case md::MsgType::kSnapshotLevel: {
      SymbolBook& b = books_[m.symbol];
      if (m.side == Side::kBuy) {
        b.bids[m.price] = m.quantity;
      } else {
        b.asks[m.price] = m.quantity;
      }
      break;
    }
    case md::MsgType::kSnapshotEnd:
      books_[m.symbol].synced = true;
      break;
    case md::MsgType::kHeartbeat:
      break;
  }
}

const BookBuilder::SymbolBook* BookBuilder::book(SymbolId symbol) const {
  auto it = books_.find(symbol);
  return it == books_.end() ? nullptr : &it->second;
}

std::vector<LevelView> BookBuilder::depth(SymbolId symbol, Side side, std::size_t n) const {
  std::vector<LevelView> out;
  const SymbolBook* b = book(symbol);
  if (b == nullptr) {
    return out;
  }
  auto collect = [&](const auto& levels) {
    for (const auto& [price, qty] : levels) {
      if (out.size() == n) {
        break;
      }
      out.push_back({price, qty, 0});
    }
  };
  if (side == Side::kBuy) {
    collect(b->bids);
  } else {
    collect(b->asks);
  }
  return out;
}

}  // namespace matchbook
