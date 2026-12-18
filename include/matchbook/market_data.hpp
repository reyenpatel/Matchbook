#pragma once

// Market data feed wire format (UDP). See docs/PROTOCOL.md, "Market data".
//
// Each datagram is a packet: a 16-byte header followed by up to
// kMaxMessagesPerPacket fixed 32-byte messages. Every message has a sequence
// number: the header carries the first one, and message i has first_seq + i.
// A subscriber that sees first_seq jump past the next expected number knows
// it lost packets.

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "matchbook/types.hpp"

namespace matchbook::md {

inline constexpr std::uint8_t kVersion = 1;
inline constexpr std::size_t kPacketHeaderSize = 16;
inline constexpr std::size_t kMessageSize = 32;
/// 16 + 40 * 32 = 1296 bytes: fits in one Ethernet frame without IP fragmentation.
inline constexpr std::size_t kMaxMessagesPerPacket = 40;
inline constexpr std::size_t kMaxPacketSize =
    kPacketHeaderSize + (kMaxMessagesPerPacket * kMessageSize);

enum class MsgType : std::uint8_t {
  kLevelUpdate = 1,    ///< New aggregate quantity at a price level (0 = level removed).
  kTrade = 2,          ///< A trade (anonymous: no order ids).
  kSnapshotBegin = 3,  ///< Start of a full book snapshot for one symbol.
  kSnapshotLevel = 4,  ///< One level of a snapshot.
  kSnapshotEnd = 5,    ///< End of a snapshot; the book is now complete as of this sequence.
  kHeartbeat = 6,      ///< Keeps the sequence moving when idle, so gaps are noticed.
};

/// One decoded market data message. Fields not used by a type are zero.
struct Message {
  MsgType type{};
  Side side{};  ///< Level side, or the aggressor side for trades.
  SymbolId symbol{};
  Price price{};
  std::uint64_t quantity{};
  std::uint64_t seq{};  ///< Filled in by decode_packet.
  bool operator==(const Message&) const = default;
};

struct PacketHeader {
  std::uint16_t length = 0;  ///< Total datagram size.
  std::uint8_t count = 0;    ///< Number of messages.
  std::uint8_t version = kVersion;
  std::uint64_t first_seq = 0;
};

/// Builds packets message by message.
class PacketWriter {
 public:
  /// Starts a new packet whose first message will have sequence `first_seq`.
  void reset(std::uint64_t first_seq) noexcept;
  /// Appends a message. Returns false if the packet is full.
  bool add(const Message& m) noexcept;
  [[nodiscard]] std::size_t count() const noexcept { return count_; }
  [[nodiscard]] bool empty() const noexcept { return count_ == 0; }
  [[nodiscard]] bool full() const noexcept { return count_ == kMaxMessagesPerPacket; }
  /// Finalizes the header and returns the bytes to send.
  [[nodiscard]] std::span<const std::uint8_t> finish() noexcept;

 private:
  std::array<std::uint8_t, kMaxPacketSize> buf_{};
  std::size_t count_ = 0;
  std::uint64_t first_seq_ = 0;
};

enum class PacketStatus : std::uint8_t { kOk, kTooShort, kBadVersion, kBadLength, kBadType };

/// Decodes a datagram. On kOk, `header` is set and `out` receives `header.count`
/// messages with their sequence numbers.
PacketStatus decode_packet(std::span<const std::uint8_t> data, PacketHeader& header,
                           std::span<Message, kMaxMessagesPerPacket> out) noexcept;

}  // namespace matchbook::md
