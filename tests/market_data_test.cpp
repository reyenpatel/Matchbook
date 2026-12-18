#include "matchbook/market_data.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <thread>
#include <vector>

#include <gtest/gtest.h>
#include <poll.h>

#include "matchbook/book_builder.hpp"
#include "matchbook/events.hpp"
#include "matchbook/md_publisher.hpp"
#include "matchbook/net/client.hpp"
#include "matchbook/net/socket.hpp"
#include "matchbook/server.hpp"

namespace matchbook {
namespace {

using namespace std::chrono_literals;

std::vector<std::uint8_t> packet(std::uint64_t first_seq, const std::vector<md::Message>& msgs) {
  md::PacketWriter w;
  w.reset(first_seq);
  for (const auto& m : msgs) {
    EXPECT_TRUE(w.add(m));
  }
  auto bytes = w.finish();
  return {bytes.begin(), bytes.end()};
}

md::Message level(SymbolId sym, Side side, Price px, std::uint64_t qty) {
  return {md::MsgType::kLevelUpdate, side, sym, px, qty, 0};
}

std::vector<md::Message> snapshot(SymbolId sym, const std::vector<md::Message>& levels) {
  std::vector<md::Message> v{{md::MsgType::kSnapshotBegin, Side::kBuy, sym, 0, levels.size(), 0}};
  for (auto m : levels) {
    m.type = md::MsgType::kSnapshotLevel;
    v.push_back(m);
  }
  v.push_back({md::MsgType::kSnapshotEnd, Side::kBuy, sym, 0, 0, 0});
  return v;
}

TEST(MarketDataCodecTest, PacketRoundTrip) {
  const std::vector<md::Message> msgs = {level(1, Side::kBuy, 100, 5),
                                         {md::MsgType::kTrade, Side::kSell, 2, -3, 7, 0}};
  const auto bytes = packet(41, msgs);
  EXPECT_EQ(bytes.size(), md::kPacketHeaderSize + (2 * md::kMessageSize));
  md::PacketHeader h;
  std::array<md::Message, md::kMaxMessagesPerPacket> out{};
  ASSERT_EQ(md::decode_packet(bytes, h, out), md::PacketStatus::kOk);
  EXPECT_EQ(h.count, 2);
  EXPECT_EQ(h.first_seq, 41U);
  EXPECT_EQ(out[0].seq, 41U);
  EXPECT_EQ(out[1].seq, 42U);
  EXPECT_EQ(out[1].price, -3);
  EXPECT_EQ(out[1].quantity, 7U);
}

TEST(MarketDataCodecTest, WriterRefusesWhenFullAndDecoderRejectsBadPackets) {
  md::PacketWriter w;
  w.reset(1);
  for (std::size_t i = 0; i < md::kMaxMessagesPerPacket; ++i) {
    ASSERT_TRUE(w.add(level(0, Side::kBuy, 1, 1)));
  }
  EXPECT_FALSE(w.add(level(0, Side::kBuy, 1, 1)));
  auto bytes = packet(1, {level(0, Side::kBuy, 1, 1)});
  md::PacketHeader h;
  std::array<md::Message, md::kMaxMessagesPerPacket> out{};
  auto truncated = bytes;
  truncated.pop_back();
  EXPECT_EQ(md::decode_packet(truncated, h, out), md::PacketStatus::kBadLength);
  auto bad_type = bytes;
  bad_type[md::kPacketHeaderSize] = 99;
  EXPECT_EQ(md::decode_packet(bad_type, h, out), md::PacketStatus::kBadType);
  EXPECT_EQ(md::decode_packet(std::span(bytes).first(4), h, out), md::PacketStatus::kTooShort);
}

TEST(BookBuilderTest, IgnoresIncrementalsUntilSnapshotThenApplies) {
  BookBuilder b;
  b.on_packet(packet(1, {level(1, Side::kBuy, 100, 5)}));
  EXPECT_EQ(b.book(1), nullptr);  // not synced: update ignored
  b.on_packet(
      packet(2, snapshot(1, {level(1, Side::kBuy, 100, 5), level(1, Side::kSell, 105, 2)})));
  ASSERT_NE(b.book(1), nullptr);
  EXPECT_TRUE(b.book(1)->synced);
  b.on_packet(packet(6, {level(1, Side::kBuy, 101, 3), level(1, Side::kSell, 105, 0)}));
  EXPECT_EQ(b.depth(1, Side::kBuy, 5), (std::vector<LevelView>{{101, 3, 0}, {100, 5, 0}}));
  EXPECT_TRUE(b.depth(1, Side::kSell, 5).empty());
  EXPECT_EQ(b.stats().gaps, 0U);
}

TEST(BookBuilderTest, DetectsGapAndResyncsOnNextSnapshot) {
  BookBuilder b;
  b.on_packet(packet(1, snapshot(1, {level(1, Side::kBuy, 100, 5)})));
  ASSERT_TRUE(b.book(1)->synced);
  // Seq 4 is lost; 5 arrives.
  b.on_packet(packet(5, {level(1, Side::kBuy, 99, 1)}));
  EXPECT_EQ(b.stats().gaps, 1U);
  EXPECT_EQ(b.stats().lost_messages, 1U);
  EXPECT_FALSE(b.book(1)->synced);
  // A duplicate of an old packet is ignored.
  b.on_packet(packet(1, snapshot(1, {})));
  EXPECT_EQ(b.stats().stale_packets, 1U);
  // The next snapshot restores the book.
  b.on_packet(packet(6, snapshot(1, {level(1, Side::kBuy, 99, 1), level(1, Side::kBuy, 100, 5)})));
  EXPECT_TRUE(b.book(1)->synced);
  EXPECT_EQ(b.depth(1, Side::kBuy, 1), (std::vector<LevelView>{{100, 5, 0}}));
}

// Publisher → real UDP socket → BookBuilder.
TEST(MdPublisherTest, PublishesBatchedUpdatesAndSnapshotsOverUdp) {
  net::Fd rx = net::udp_receiver("127.0.0.1", 0);
  const std::uint16_t port = net::local_port(rx.get());
  MdPublisher pub("127.0.0.1", port, 1h);
  pub.on_event(events::level_update(3, Side::kBuy, 100, 10));
  pub.on_event(events::level_update(3, Side::kSell, 102, 4));
  pub.on_event(events::accepted(3, 1, Side::kBuy, 100, 10));  // not market data: ignored
  pub.flush();
  pub.tick(std::chrono::steady_clock::now() + 2h);  // forces a snapshot
  EXPECT_EQ(pub.stats().packets, 2U);  // two updates batched into one datagram + snapshot

  BookBuilder b;
  std::array<std::uint8_t, 2048> buf{};
  for (int i = 0; i < 200 && b.stats().packets < 2; ++i) {
    pollfd p{rx.get(), POLLIN, 0};
    ::poll(&p, 1, 10);
    const auto r = net::read_some(rx.get(), buf);
    if (r.bytes > 0) {
      EXPECT_TRUE(b.on_packet(std::span(buf).first(r.bytes)));
    }
  }
  ASSERT_NE(b.book(3), nullptr);
  EXPECT_TRUE(b.book(3)->synced);
  EXPECT_EQ(b.depth(3, Side::kBuy, 5), (std::vector<LevelView>{{100, 10, 0}}));
  EXPECT_EQ(b.depth(3, Side::kSell, 5), (std::vector<LevelView>{{102, 4, 0}}));
}

// Full system: orders over TCP, book rebuilt from the UDP feed.
class FeedEndToEnd : public ::testing::TestWithParam<bool> {};

TEST_P(FeedEndToEnd, SubscriberBookMatchesOrdersSent) {
  net::Fd rx = net::udp_receiver("127.0.0.1", 0);
  ServerOptions o;
  o.port = 0;
  o.symbols = 1;
  o.symbol_config = SymbolConfig{1, 10'000, 1024};
  o.threaded = GetParam();
  o.md_group = "127.0.0.1";
  o.md_port = net::local_port(rx.get());
  o.snapshot_interval_ms = 20;
  Server server(o);
  std::thread t([&] { server.run(); });

  net::OrderEntryClient c("127.0.0.1", server.port());
  c.send(proto::NewOrderMsg{1, 100, 0, 10, Side::kBuy, OrderType::kLimit, TimeInForce::kGtc});
  c.send(proto::NewOrderMsg{2, 99, 0, 7, Side::kBuy, OrderType::kLimit, TimeInForce::kGtc});
  c.send(proto::NewOrderMsg{3, 103, 0, 5, Side::kSell, OrderType::kLimit, TimeInForce::kGtc});
  c.send(proto::NewOrderMsg{4, 100, 0, 4, Side::kSell, OrderType::kLimit, TimeInForce::kGtc});
  ASSERT_TRUE(c.flush());

  BookBuilder b;
  std::array<std::uint8_t, 2048> buf{};
  const std::vector<LevelView> want_bids = {{100, 6, 0}, {99, 7, 0}};
  const std::vector<LevelView> want_asks = {{103, 5, 0}};
  const auto deadline = std::chrono::steady_clock::now() + 3s;
  while (std::chrono::steady_clock::now() < deadline) {
    pollfd p{rx.get(), POLLIN, 0};
    ::poll(&p, 1, 10);
    for (auto r = net::read_some(rx.get(), buf); r.bytes > 0; r = net::read_some(rx.get(), buf)) {
      b.on_packet(std::span(buf).first(r.bytes));
    }
    if (b.book(0) != nullptr && b.book(0)->synced && b.depth(0, Side::kBuy, 5) == want_bids &&
        b.depth(0, Side::kSell, 5) == want_asks) {
      break;
    }
  }
  server.stop();
  t.join();
  ASSERT_NE(b.book(0), nullptr);
  EXPECT_EQ(b.depth(0, Side::kBuy, 5), want_bids);
  EXPECT_EQ(b.depth(0, Side::kSell, 5), want_asks);
  EXPECT_EQ(b.book(0)->last_trade_price, 100);
  EXPECT_EQ(b.book(0)->last_trade_qty, 4U);
  EXPECT_EQ(b.stats().gaps, 0U);
}

INSTANTIATE_TEST_SUITE_P(Modes, FeedEndToEnd, ::testing::Values(false, true),
                         [](const ::testing::TestParamInfo<bool>& p) {
                           return p.param ? "Threaded" : "SingleThread";
                         });

}  // namespace
}  // namespace matchbook
