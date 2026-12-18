// End-to-end tests: a real server on a loopback port, real TCP clients.

#include <chrono>
#include <cstdint>
#include <thread>
#include <variant>
#include <vector>

#include <gtest/gtest.h>
#include <poll.h>

#include "matchbook/net/client.hpp"
#include "matchbook/protocol.hpp"
#include "matchbook/server.hpp"

namespace matchbook {
namespace {

using namespace std::chrono_literals;
using proto::ServerMessage;

class ServerFixture : public ::testing::TestWithParam<bool> {
 protected:
  void SetUp() override {
    ServerOptions o;
    o.port = 0;
    o.symbols = 2;
    o.symbol_config = SymbolConfig{1, 10'000, 1024};
    o.threaded = GetParam();
    o.market_data = false;
    server_ = std::make_unique<Server>(o);
    thread_ = std::thread([this] { server_->run(); });
  }
  void TearDown() override {
    server_->stop();
    thread_.join();
  }

  std::unique_ptr<net::OrderEntryClient> connect() {
    return std::make_unique<net::OrderEntryClient>("127.0.0.1", server_->port());
  }

  /// Reads until `count` messages arrived or the timeout passed.
  static std::vector<ServerMessage> read_n(net::OrderEntryClient& c, std::size_t count,
                                           std::chrono::milliseconds timeout = 2000ms) {
    std::vector<ServerMessage> got;
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (got.size() < count && std::chrono::steady_clock::now() < deadline) {
      pollfd p{c.fd(), POLLIN, 0};
      ::poll(&p, 1, 10);
      if (!c.receive(got)) {
        break;
      }
    }
    return got;
  }

  std::unique_ptr<Server> server_;
  std::thread thread_;
};

proto::NewOrderMsg new_limit(std::uint64_t id, Side side, Price px, Quantity qty,
                             SymbolId sym = 0) {
  return {id, px, sym, qty, side, OrderType::kLimit, TimeInForce::kGtc};
}

TEST_P(ServerFixture, OrderIsAcknowledged) {
  auto c = connect();
  c->send(new_limit(1, Side::kBuy, 100, 10));
  ASSERT_TRUE(c->flush());
  auto msgs = read_n(*c, 1);
  ASSERT_EQ(msgs.size(), 1U);
  EXPECT_EQ(std::get<proto::AcceptedMsg>(msgs[0]), (proto::AcceptedMsg{1, 100, 0, 10, Side::kBuy}));
}

TEST_P(ServerFixture, TwoClientsTradeAndBothGetFills) {
  auto maker = connect();
  auto taker = connect();
  maker->send(new_limit(7, Side::kSell, 100, 10));
  ASSERT_TRUE(maker->flush());
  ASSERT_EQ(read_n(*maker, 1).size(), 1U);  // accepted

  // Same client order id as the maker: ids are per session, so no clash.
  taker->send(new_limit(7, Side::kBuy, 101, 4));
  ASSERT_TRUE(taker->flush());
  auto t = read_n(*taker, 2);
  ASSERT_EQ(t.size(), 2U);
  EXPECT_TRUE(std::holds_alternative<proto::AcceptedMsg>(t[0]));
  EXPECT_EQ(std::get<proto::FillMsg>(t[1]),
            (proto::FillMsg{7, 100, 0, 4, 0, Side::kBuy, proto::Liquidity::kTaker}));

  auto m = read_n(*maker, 1);
  ASSERT_EQ(m.size(), 1U);
  EXPECT_EQ(std::get<proto::FillMsg>(m[0]),
            (proto::FillMsg{7, 100, 0, 4, 6, Side::kSell, proto::Liquidity::kMaker}));
}

TEST_P(ServerFixture, CancelModifyAndRejectsFlowBack) {
  auto c = connect();
  c->send(new_limit(1, Side::kBuy, 100, 10));
  c->send(proto::ModifyMsg{1, 100, 0, 5});
  c->send(proto::CancelMsg{1, 0});
  c->send(proto::CancelMsg{1, 0});                 // already cancelled
  c->send(new_limit(2, Side::kBuy, 100, 10, 99));  // unknown symbol
  c->send(new_limit(0, Side::kBuy, 100, 10));      // invalid client order id
  ASSERT_TRUE(c->flush());
  auto msgs = read_n(*c, 6);
  ASSERT_EQ(msgs.size(), 6U);
  EXPECT_TRUE(std::holds_alternative<proto::AcceptedMsg>(msgs[0]));
  EXPECT_EQ(std::get<proto::ModifiedMsg>(msgs[1]), (proto::ModifiedMsg{1, 100, 0, 5}));
  EXPECT_EQ(std::get<proto::CancelledMsg>(msgs[2]),
            (proto::CancelledMsg{1, 0, 5, CancelReason::kUser}));
  EXPECT_EQ(std::get<proto::RejectedMsg>(msgs[3]).reason, RejectReason::kUnknownOrder);
  EXPECT_EQ(std::get<proto::RejectedMsg>(msgs[4]).reason, RejectReason::kUnknownSymbol);
  EXPECT_EQ(std::get<proto::RejectedMsg>(msgs[5]).reason, RejectReason::kInvalidOrderId);
}

TEST_P(ServerFixture, MalformedInputDisconnectsOnlyThatClient) {
  auto good = connect();
  net::Fd bad = net::connect_tcp("127.0.0.1", server_->port());
  const std::vector<std::uint8_t> garbage(64, 0xFF);
  ASSERT_GT(net::write_some(bad.get(), garbage).bytes, 0U);

  // The server closes the bad connection...
  std::vector<std::uint8_t> buf(16);
  bool closed = false;
  for (int i = 0; i < 200 && !closed; ++i) {
    pollfd p{bad.get(), POLLIN, 0};
    ::poll(&p, 1, 10);
    closed = net::read_some(bad.get(), buf).closed;
  }
  EXPECT_TRUE(closed);

  // ...and keeps serving the good one.
  good->send(new_limit(1, Side::kSell, 100, 1));
  ASSERT_TRUE(good->flush());
  EXPECT_EQ(read_n(*good, 1).size(), 1U);
}

TEST_P(ServerFixture, ClientDisconnectMidStreamIsHandled) {
  {
    auto c = connect();
    c->send(new_limit(1, Side::kSell, 100, 5));
    ASSERT_TRUE(c->flush());
    ASSERT_EQ(read_n(*c, 1).size(), 1U);
  }  // connection closed; its resting order stays on the book
  auto c2 = connect();
  c2->send(new_limit(1, Side::kBuy, 100, 5));
  ASSERT_TRUE(c2->flush());
  auto msgs = read_n(*c2, 2);
  ASSERT_EQ(msgs.size(), 2U);  // fill against the departed client's order
  EXPECT_TRUE(std::holds_alternative<proto::FillMsg>(msgs[1]));
}

TEST_P(ServerFixture, ManyOrdersFromSeveralClientsAllAnswered) {
  constexpr int kClients = 4;
  constexpr std::uint64_t kOrders = 1000;
  std::vector<std::unique_ptr<net::OrderEntryClient>> clients;
  for (int i = 0; i < kClients; ++i) {
    clients.push_back(connect());
  }
  // Non-crossing orders: each gets exactly one Accepted.
  for (std::uint64_t id = 1; id <= kOrders; ++id) {
    for (int c = 0; c < kClients; ++c) {
      const Side side = c % 2 == 0 ? Side::kBuy : Side::kSell;
      clients[static_cast<std::size_t>(c)]->send(
          new_limit(id, side, side == Side::kBuy ? 100 : 200, 1, 1));
    }
  }
  for (auto& c : clients) {
    ASSERT_TRUE(c->flush());
  }
  for (auto& c : clients) {
    std::vector<proto::ServerMessage> got;
    const auto deadline = std::chrono::steady_clock::now() + 10s;
    while (got.size() < kOrders && std::chrono::steady_clock::now() < deadline) {
      c->flush();
      pollfd p{c->fd(), POLLIN, 0};
      ::poll(&p, 1, 10);
      ASSERT_TRUE(c->receive(got));
    }
    ASSERT_EQ(got.size(), kOrders);
    EXPECT_EQ(std::get<proto::AcceptedMsg>(got.back()).client_order_id, kOrders);
  }
}

INSTANTIATE_TEST_SUITE_P(Modes, ServerFixture, ::testing::Values(false, true),
                         [](const ::testing::TestParamInfo<bool>& p) {
                           return p.param ? "Threaded" : "SingleThread";
                         });

}  // namespace
}  // namespace matchbook
