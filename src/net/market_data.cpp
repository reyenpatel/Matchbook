#include "matchbook/market_data.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

namespace matchbook::md {
namespace {

template <class T>
void put(std::uint8_t* p, T value) noexcept {
  auto v = static_cast<std::uint64_t>(value);
  for (std::size_t i = 0; i < sizeof(T); ++i) {
    p[i] = static_cast<std::uint8_t>(
        v & 0xFFU);  // NOLINT(cppcoreguidelines-pro-bounds-pointer-arithmetic)
    v >>= 8U;
  }
}

template <class T>
T get(const std::uint8_t* p) noexcept {
  std::uint64_t v = 0;
  for (std::size_t i = sizeof(T); i-- > 0;) {
    v = (v << 8U) | p[i];  // NOLINT(cppcoreguidelines-pro-bounds-pointer-arithmetic)
  }
  return static_cast<T>(v);
}

}  // namespace

// Message layout (32 bytes):
//   0 u8 type | 1 u8 side | 2..3 padding | 4 u32 symbol | 8 i64 price | 16 u64 quantity | 24..31
//   padding
// Packet header (16 bytes):
//   0 u16 length | 2 u8 count | 3 u8 version | 4..7 padding | 8 u64 first_seq

void PacketWriter::reset(std::uint64_t first_seq) noexcept {
  count_ = 0;
  first_seq_ = first_seq;
}

bool PacketWriter::add(const Message& m) noexcept {
  if (full()) {
    return false;
  }
  std::uint8_t* p = &buf_[kPacketHeaderSize + (count_ * kMessageSize)];
  for (std::size_t i = 0; i < kMessageSize; ++i) {
    p[i] = 0;
  }
  put<std::uint8_t>(p, static_cast<std::uint8_t>(m.type));
  put<std::uint8_t>(p + 1, static_cast<std::uint8_t>(m.side));
  put<std::uint32_t>(p + 4, m.symbol);
  put<std::int64_t>(p + 8, m.price);
  put<std::uint64_t>(p + 16, m.quantity);
  ++count_;
  return true;
}

std::span<const std::uint8_t> PacketWriter::finish() noexcept {
  const std::size_t len = kPacketHeaderSize + (count_ * kMessageSize);
  for (std::size_t i = 0; i < kPacketHeaderSize; ++i) {
    buf_[i] = 0;
  }
  put<std::uint16_t>(buf_.data(), static_cast<std::uint16_t>(len));
  put<std::uint8_t>(&buf_[2], static_cast<std::uint8_t>(count_));
  put<std::uint8_t>(&buf_[3], kVersion);
  put<std::uint64_t>(&buf_[8], first_seq_);
  return std::span<const std::uint8_t>(buf_).first(len);
}

PacketStatus decode_packet(std::span<const std::uint8_t> data, PacketHeader& header,
                           std::span<Message, kMaxMessagesPerPacket> out) noexcept {
  if (data.size() < kPacketHeaderSize) {
    return PacketStatus::kTooShort;
  }
  const std::uint8_t* p = data.data();
  header.length = get<std::uint16_t>(p);
  header.count = get<std::uint8_t>(p + 2);
  header.version = get<std::uint8_t>(p + 3);
  header.first_seq = get<std::uint64_t>(p + 8);
  if (header.version != kVersion) {
    return PacketStatus::kBadVersion;
  }
  if (header.count > kMaxMessagesPerPacket || header.length != data.size() ||
      header.length != kPacketHeaderSize + (header.count * kMessageSize)) {
    return PacketStatus::kBadLength;
  }
  for (std::size_t i = 0; i < header.count; ++i) {
    const std::uint8_t* m = p + kPacketHeaderSize + (i * kMessageSize);
    const auto type = get<std::uint8_t>(m);
    if (type < static_cast<std::uint8_t>(MsgType::kLevelUpdate) ||
        type > static_cast<std::uint8_t>(MsgType::kHeartbeat)) {
      return PacketStatus::kBadType;
    }
    Message& msg = out[i];
    msg.type = static_cast<MsgType>(type);
    msg.side = static_cast<Side>(get<std::uint8_t>(m + 1));
    msg.symbol = get<std::uint32_t>(m + 4);
    msg.price = get<std::int64_t>(m + 8);
    msg.quantity = get<std::uint64_t>(m + 16);
    msg.seq = header.first_seq + i;
  }
  return PacketStatus::kOk;
}

}  // namespace matchbook::md
