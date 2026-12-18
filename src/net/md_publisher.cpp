#include "matchbook/md_publisher.hpp"

#include <chrono>
#include <cstdint>
#include <string>

namespace matchbook {

MdPublisher::MdPublisher(const std::string& group, std::uint16_t port,
                         std::chrono::milliseconds snapshot_interval)
    : fd_(net::udp_sender(group, port)), snapshot_interval_(snapshot_interval) {
  writer_.reset(next_seq_);
}

void MdPublisher::on_event(const Event& e) {
  md::Message m{};
  m.symbol = e.symbol;
  m.side = e.side;
  m.price = e.price;
  m.quantity = e.quantity;
  if (e.type == EventType::kLevelUpdate) {
    m.type = md::MsgType::kLevelUpdate;
    Book& b = books_[e.symbol];
    auto apply = [&](auto& side) {
      if (e.quantity == 0) {
        side.erase(e.price);
      } else {
        side[e.price] = e.quantity;
      }
    };
    if (e.side == Side::kBuy) {
      apply(b.bids);
    } else {
      apply(b.asks);
    }
  } else if (e.type == EventType::kTrade) {
    m.type = md::MsgType::kTrade;
  } else {
    return;
  }
  publish(m);
}

void MdPublisher::publish(const md::Message& m) {
  if (writer_.full()) {
    flush();
  }
  writer_.add(m);
  ++next_seq_;
  ++stats_.messages;
}

void MdPublisher::flush() {
  if (writer_.empty()) {
    return;
  }
  if (!net::send_datagram(fd_.get(), writer_.finish())) {
    ++stats_.send_errors;  // UDP is best effort; subscribers detect the gap
  }
  ++stats_.packets;
  writer_.reset(next_seq_);
  last_send_ = std::chrono::steady_clock::now();
}

void MdPublisher::send_snapshots() {
  for (const auto& [symbol, book] : books_) {
    publish({md::MsgType::kSnapshotBegin, Side::kBuy, symbol, 0,
             book.bids.size() + book.asks.size(), 0});
    for (const auto& [price, qty] : book.bids) {
      publish({md::MsgType::kSnapshotLevel, Side::kBuy, symbol, price, qty, 0});
    }
    for (const auto& [price, qty] : book.asks) {
      publish({md::MsgType::kSnapshotLevel, Side::kSell, symbol, price, qty, 0});
    }
    publish({md::MsgType::kSnapshotEnd, Side::kBuy, symbol, 0, 0, 0});
    ++stats_.snapshots;
  }
  flush();
}

void MdPublisher::tick(std::chrono::steady_clock::time_point now) {
  if (now - last_snapshot_ >= snapshot_interval_) {
    last_snapshot_ = now;
    if (books_.empty()) {
      publish({md::MsgType::kHeartbeat, Side::kBuy, 0, 0, 0, 0});
      flush();
    } else {
      send_snapshots();
    }
  } else if (now - last_send_ >= snapshot_interval_ / 4) {
    publish({md::MsgType::kHeartbeat, Side::kBuy, 0, 0, 0, 0});
    flush();
  }
}

}  // namespace matchbook
