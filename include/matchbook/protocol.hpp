#pragma once

// Order entry wire protocol: fixed-size, little-endian binary messages over TCP.
// See docs/PROTOCOL.md for the byte layout of every message.
//
// Every message starts with an 8-byte header:
//   offset 0  u16 length    total message length in bytes, header included
//   offset 2  u8  type      MsgType
//   offset 3  u8  version   kProtocolVersion
//   offset 4  u32 seq       per-direction sequence number, starting at 1
//
// Fields are encoded byte by byte with shifts, so the code is correct on any
// host byte order and never relies on struct packing.

#include <cstddef>
#include <cstdint>
#include <span>
#include <variant>

#include "matchbook/types.hpp"

namespace matchbook::proto {

inline constexpr std::uint8_t kProtocolVersion = 1;
inline constexpr std::size_t kHeaderSize = 8;
inline constexpr std::size_t kMaxMessageSize = 64;
/// Client order ids must fit in 48 bits (the gateway packs the session id above them).
inline constexpr std::uint64_t kMaxClientOrderId = (std::uint64_t{1} << 48U) - 1;

enum class MsgType : std::uint8_t {
  // Client to server
  kNewOrder = 1,
  kCancel = 2,
  kModify = 3,
  // Server to client
  kAccepted = 101,
  kRejected = 102,
  kFill = 103,
  kCancelled = 104,
  kModified = 105,
};

enum class Liquidity : std::uint8_t { kTaker = 0, kMaker = 1 };

// ---- Client to server ------------------------------------------------------

struct NewOrderMsg {
  std::uint64_t client_order_id{};
  Price price{};
  SymbolId symbol{};
  Quantity quantity{};
  Side side{};
  OrderType order_type{};
  TimeInForce tif{};
  bool operator==(const NewOrderMsg&) const = default;
};

struct CancelMsg {
  std::uint64_t client_order_id{};
  SymbolId symbol{};
  bool operator==(const CancelMsg&) const = default;
};

struct ModifyMsg {
  std::uint64_t client_order_id{};
  Price price{};
  SymbolId symbol{};
  Quantity quantity{};
  bool operator==(const ModifyMsg&) const = default;
};

// ---- Server to client ------------------------------------------------------

struct AcceptedMsg {
  std::uint64_t client_order_id{};
  Price price{};
  SymbolId symbol{};
  Quantity quantity{};
  Side side{};
  bool operator==(const AcceptedMsg&) const = default;
};

struct RejectedMsg {
  std::uint64_t client_order_id{};
  SymbolId symbol{};
  RejectReason reason{};
  bool operator==(const RejectedMsg&) const = default;
};

struct FillMsg {
  std::uint64_t client_order_id{};
  Price price{};
  SymbolId symbol{};
  Quantity quantity{};
  Quantity leaves{};  ///< Quantity still open on this order after the fill.
  Side side{};
  Liquidity liquidity{};
  bool operator==(const FillMsg&) const = default;
};

struct CancelledMsg {
  std::uint64_t client_order_id{};
  SymbolId symbol{};
  Quantity quantity{};  ///< Quantity that was cancelled.
  CancelReason reason{};
  bool operator==(const CancelledMsg&) const = default;
};

struct ModifiedMsg {
  std::uint64_t client_order_id{};
  Price price{};
  SymbolId symbol{};
  Quantity quantity{};
  bool operator==(const ModifiedMsg&) const = default;
};

using ClientMessage = std::variant<NewOrderMsg, CancelMsg, ModifyMsg>;
using ServerMessage = std::variant<AcceptedMsg, RejectedMsg, FillMsg, CancelledMsg, ModifiedMsg>;

/// Wire size of each message type, header included. Zero for unknown types.
[[nodiscard]] std::size_t message_size(MsgType type) noexcept;

/// Encodes a message with the given sequence number into `out`, which must hold
/// at least kMaxMessageSize bytes. Returns the number of bytes written.
std::size_t encode(const ClientMessage& msg, std::uint32_t seq, std::span<std::uint8_t> out);
std::size_t encode(const ServerMessage& msg, std::uint32_t seq, std::span<std::uint8_t> out);

enum class DecodeStatus : std::uint8_t {
  kOk,          ///< One message decoded; `consumed` bytes were used.
  kNeedMore,    ///< Not enough bytes yet for a whole message.
  kBadVersion,  ///< Unsupported protocol version.
  kBadType,     ///< Unknown message type, or one not valid in this direction.
  kBadLength,   ///< Length field does not match the message type.
};

template <class Message>
struct DecodeResult {
  DecodeStatus status = DecodeStatus::kNeedMore;
  std::size_t consumed = 0;
  std::uint32_t seq = 0;
  Message message{};
};

/// Decodes one client-to-server message from the front of `in`.
[[nodiscard]] DecodeResult<ClientMessage> decode_client(std::span<const std::uint8_t> in) noexcept;
/// Decodes one server-to-client message from the front of `in`.
[[nodiscard]] DecodeResult<ServerMessage> decode_server(std::span<const std::uint8_t> in) noexcept;

}  // namespace matchbook::proto
