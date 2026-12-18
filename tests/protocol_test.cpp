#include "matchbook/protocol.hpp"

#include <array>
#include <cstdint>
#include <variant>
#include <vector>

#include <gtest/gtest.h>

namespace matchbook::proto {
namespace {

using Buffer = std::array<std::uint8_t, kMaxMessageSize>;

TEST(ProtocolTest, ClientMessagesRoundTrip) {
  const std::vector<ClientMessage> msgs = {
      NewOrderMsg{42, -7, 3, 100, Side::kSell, OrderType::kLimit, TimeInForce::kIoc},
      NewOrderMsg{kMaxClientOrderId, INT64_MAX, UINT32_MAX, UINT32_MAX, Side::kBuy,
                  OrderType::kMarket, TimeInForce::kFok},
      CancelMsg{9, 1},
      ModifyMsg{10, 12345, 2, 77},
  };
  std::uint32_t seq = 1;
  for (const auto& m : msgs) {
    Buffer buf{};
    const std::size_t n = encode(m, seq, buf);
    const auto r = decode_client(std::span<const std::uint8_t>(buf.data(), n));
    ASSERT_EQ(r.status, DecodeStatus::kOk);
    EXPECT_EQ(r.consumed, n);
    EXPECT_EQ(r.seq, seq);
    EXPECT_EQ(r.message, m);
    ++seq;
  }
}

TEST(ProtocolTest, ServerMessagesRoundTrip) {
  const std::vector<ServerMessage> msgs = {
      AcceptedMsg{1, 100, 2, 3, Side::kBuy},
      RejectedMsg{2, 5, RejectReason::kPriceOutOfRange},
      FillMsg{3, 101, 1, 4, 6, Side::kSell, Liquidity::kMaker},
      CancelledMsg{4, 1, 9, CancelReason::kNoLiquidity},
      ModifiedMsg{5, 99, 1, 8},
  };
  for (const auto& m : msgs) {
    Buffer buf{};
    const std::size_t n = encode(m, 77, buf);
    const auto r = decode_server(std::span<const std::uint8_t>(buf.data(), n));
    ASSERT_EQ(r.status, DecodeStatus::kOk);
    EXPECT_EQ(r.message, m);
    EXPECT_EQ(r.seq, 77U);
  }
}

TEST(ProtocolTest, HeaderIsLittleEndianWithFixedLayout) {
  Buffer buf{};
  const std::size_t n =
      encode(ClientMessage{CancelMsg{0x0102030405060708ULL, 0xAABBCCDD}}, 0x11223344, buf);
  ASSERT_EQ(n, 24U);
  EXPECT_EQ(buf[0], 24);  // length, low byte first
  EXPECT_EQ(buf[1], 0);
  EXPECT_EQ(buf[2], static_cast<std::uint8_t>(MsgType::kCancel));
  EXPECT_EQ(buf[3], kProtocolVersion);
  EXPECT_EQ(buf[4], 0x44);  // seq
  EXPECT_EQ(buf[7], 0x11);
  EXPECT_EQ(buf[8], 0x08);  // client order id
  EXPECT_EQ(buf[15], 0x01);
  EXPECT_EQ(buf[16], 0xDD);  // symbol
}

TEST(ProtocolTest, TruncatedMessagesNeedMoreBytes) {
  Buffer buf{};
  const std::size_t n = encode(ClientMessage{NewOrderMsg{1, 2, 3, 4}}, 1, buf);
  for (std::size_t len = 0; len < n; ++len) {
    const auto r = decode_client(std::span<const std::uint8_t>(buf.data(), len));
    EXPECT_EQ(r.status, DecodeStatus::kNeedMore) << "len " << len;
    EXPECT_EQ(r.consumed, 0U);
  }
}

TEST(ProtocolTest, DecodesBackToBackMessagesOneAtATime) {
  std::vector<std::uint8_t> stream;
  Buffer buf{};
  for (std::uint32_t i = 1; i <= 3; ++i) {
    const std::size_t n = encode(ClientMessage{CancelMsg{i, 0}}, i, buf);
    stream.insert(stream.end(), buf.begin(), buf.begin() + static_cast<std::ptrdiff_t>(n));
  }
  std::span<const std::uint8_t> rest(stream);
  for (std::uint32_t i = 1; i <= 3; ++i) {
    const auto r = decode_client(rest);
    ASSERT_EQ(r.status, DecodeStatus::kOk);
    EXPECT_EQ(std::get<CancelMsg>(r.message).client_order_id, i);
    rest = rest.subspan(r.consumed);
  }
  EXPECT_TRUE(rest.empty());
}

TEST(ProtocolTest, RejectsMalformedHeaders) {
  Buffer good{};
  encode(ClientMessage{CancelMsg{1, 1}}, 1, good);

  Buffer bad_version = good;
  bad_version[3] = 9;
  EXPECT_EQ(decode_client(bad_version).status, DecodeStatus::kBadVersion);

  Buffer bad_type = good;
  bad_type[2] = 200;
  EXPECT_EQ(decode_client(bad_type).status, DecodeStatus::kBadType);

  Buffer bad_length = good;
  bad_length[0] = 25;
  EXPECT_EQ(decode_client(bad_length).status, DecodeStatus::kBadLength);

  Buffer zero_length = good;
  zero_length[0] = 0;
  EXPECT_EQ(decode_client(zero_length).status, DecodeStatus::kBadLength);

  // A server message type is not valid from a client, and vice versa.
  Buffer server_msg{};
  encode(ServerMessage{RejectedMsg{}}, 1, server_msg);
  EXPECT_EQ(decode_client(server_msg).status, DecodeStatus::kBadType);
  EXPECT_EQ(decode_server(good).status, DecodeStatus::kBadType);
}

TEST(ProtocolTest, RandomBytesNeverCrashTheDecoder) {
  std::uint64_t x = 12345;
  Buffer buf{};
  for (int i = 0; i < 100'000; ++i) {
    for (auto& b : buf) {
      x = x * 6364136223846793005ULL + 1442695040888963407ULL;
      b = static_cast<std::uint8_t>(x >> 56U);
    }
    const auto r = decode_client(std::span<const std::uint8_t>(buf.data(), x % buf.size()));
    if (r.status == DecodeStatus::kOk) {
      EXPECT_LE(r.consumed, buf.size());
    }
  }
}

}  // namespace
}  // namespace matchbook::proto
