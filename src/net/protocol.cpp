#include "matchbook/protocol.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>
#include <variant>

namespace matchbook::proto {
namespace {

// ---- Little-endian field access -------------------------------------------

template <class T>
void put(std::span<std::uint8_t> buf, std::size_t off, T value) noexcept {
  using U = std::make_unsigned_t<T>;
  auto v = static_cast<U>(value);
  for (std::size_t i = 0; i < sizeof(T); ++i) {
    buf[off + i] = static_cast<std::uint8_t>(v & 0xFFU);
    if constexpr (sizeof(T) > 1) {
      v = static_cast<U>(v >> 8U);
    }
  }
}

template <class T>
T get(std::span<const std::uint8_t> buf, std::size_t off) noexcept {
  using U = std::make_unsigned_t<T>;
  U v = 0;
  for (std::size_t i = sizeof(T); i-- > 0;) {
    if constexpr (sizeof(T) > 1) {
      v = static_cast<U>(v << 8U);
    }
    v = static_cast<U>(v | buf[off + i]);
  }
  return static_cast<T>(v);
}

template <class E>
void put_enum(std::span<std::uint8_t> buf, std::size_t off, E e) noexcept {
  put<std::uint8_t>(buf, off, static_cast<std::uint8_t>(e));
}

template <class E>
E get_enum(std::span<const std::uint8_t> buf, std::size_t off) noexcept {
  return static_cast<E>(get<std::uint8_t>(buf, off));
}

std::size_t header(std::span<std::uint8_t> out, MsgType type, std::uint32_t seq) noexcept {
  const std::size_t len = message_size(type);
  put<std::uint16_t>(out, 0, static_cast<std::uint16_t>(len));
  put_enum(out, 2, type);
  put<std::uint8_t>(out, 3, kProtocolVersion);
  put<std::uint32_t>(out, 4, seq);
  // Zero the body so padding bytes are deterministic.
  for (std::size_t i = kHeaderSize; i < len; ++i) {
    out[i] = 0;
  }
  return len;
}

// ---- Per-message body layouts (offsets are from the start of the message) --

std::size_t write(const NewOrderMsg& m, std::uint32_t seq, std::span<std::uint8_t> o) noexcept {
  const std::size_t n = header(o, MsgType::kNewOrder, seq);
  put<std::uint64_t>(o, 8, m.client_order_id);
  put<std::int64_t>(o, 16, m.price);
  put<std::uint32_t>(o, 24, m.symbol);
  put<std::uint32_t>(o, 28, m.quantity);
  put_enum(o, 32, m.side);
  put_enum(o, 33, m.order_type);
  put_enum(o, 34, m.tif);
  return n;
}

std::size_t write(const CancelMsg& m, std::uint32_t seq, std::span<std::uint8_t> o) noexcept {
  const std::size_t n = header(o, MsgType::kCancel, seq);
  put<std::uint64_t>(o, 8, m.client_order_id);
  put<std::uint32_t>(o, 16, m.symbol);
  return n;
}

std::size_t write(const ModifyMsg& m, std::uint32_t seq, std::span<std::uint8_t> o) noexcept {
  const std::size_t n = header(o, MsgType::kModify, seq);
  put<std::uint64_t>(o, 8, m.client_order_id);
  put<std::int64_t>(o, 16, m.price);
  put<std::uint32_t>(o, 24, m.symbol);
  put<std::uint32_t>(o, 28, m.quantity);
  return n;
}

std::size_t write(const AcceptedMsg& m, std::uint32_t seq, std::span<std::uint8_t> o) noexcept {
  const std::size_t n = header(o, MsgType::kAccepted, seq);
  put<std::uint64_t>(o, 8, m.client_order_id);
  put<std::int64_t>(o, 16, m.price);
  put<std::uint32_t>(o, 24, m.symbol);
  put<std::uint32_t>(o, 28, m.quantity);
  put_enum(o, 32, m.side);
  return n;
}

std::size_t write(const RejectedMsg& m, std::uint32_t seq, std::span<std::uint8_t> o) noexcept {
  const std::size_t n = header(o, MsgType::kRejected, seq);
  put<std::uint64_t>(o, 8, m.client_order_id);
  put<std::uint32_t>(o, 16, m.symbol);
  put_enum(o, 20, m.reason);
  return n;
}

std::size_t write(const FillMsg& m, std::uint32_t seq, std::span<std::uint8_t> o) noexcept {
  const std::size_t n = header(o, MsgType::kFill, seq);
  put<std::uint64_t>(o, 8, m.client_order_id);
  put<std::int64_t>(o, 16, m.price);
  put<std::uint32_t>(o, 24, m.symbol);
  put<std::uint32_t>(o, 28, m.quantity);
  put<std::uint32_t>(o, 32, m.leaves);
  put_enum(o, 36, m.side);
  put_enum(o, 37, m.liquidity);
  return n;
}

std::size_t write(const CancelledMsg& m, std::uint32_t seq, std::span<std::uint8_t> o) noexcept {
  const std::size_t n = header(o, MsgType::kCancelled, seq);
  put<std::uint64_t>(o, 8, m.client_order_id);
  put<std::uint32_t>(o, 16, m.symbol);
  put<std::uint32_t>(o, 20, m.quantity);
  put_enum(o, 24, m.reason);
  return n;
}

std::size_t write(const ModifiedMsg& m, std::uint32_t seq, std::span<std::uint8_t> o) noexcept {
  const std::size_t n = header(o, MsgType::kModified, seq);
  put<std::uint64_t>(o, 8, m.client_order_id);
  put<std::int64_t>(o, 16, m.price);
  put<std::uint32_t>(o, 24, m.symbol);
  put<std::uint32_t>(o, 28, m.quantity);
  return n;
}

/// Validates the header at the front of `in`. On kOk, `type` and `len` are set.
DecodeStatus check_header(std::span<const std::uint8_t> in, MsgType& type, std::size_t& len) {
  if (in.size() < kHeaderSize) {
    return DecodeStatus::kNeedMore;
  }
  len = get<std::uint16_t>(in, 0);
  type = get_enum<MsgType>(in, 2);
  if (get<std::uint8_t>(in, 3) != kProtocolVersion) {
    return DecodeStatus::kBadVersion;
  }
  const std::size_t expected = message_size(type);
  if (expected == 0) {
    return DecodeStatus::kBadType;
  }
  if (len != expected) {
    return DecodeStatus::kBadLength;
  }
  if (in.size() < len) {
    return DecodeStatus::kNeedMore;
  }
  return DecodeStatus::kOk;
}

bool is_client_type(MsgType t) {
  return t == MsgType::kNewOrder || t == MsgType::kCancel || t == MsgType::kModify;
}

}  // namespace

std::size_t message_size(MsgType type) noexcept {
  switch (type) {
    case MsgType::kNewOrder:
      return 36;
    case MsgType::kCancel:
      return 24;
    case MsgType::kModify:
      return 32;
    case MsgType::kAccepted:
      return 36;
    case MsgType::kRejected:
      return 24;
    case MsgType::kFill:
      return 40;
    case MsgType::kCancelled:
      return 28;
    case MsgType::kModified:
      return 32;
  }
  return 0;
}

std::size_t encode(const ClientMessage& msg, std::uint32_t seq, std::span<std::uint8_t> out) {
  return std::visit([&](const auto& m) { return write(m, seq, out); }, msg);
}

std::size_t encode(const ServerMessage& msg, std::uint32_t seq, std::span<std::uint8_t> out) {
  return std::visit([&](const auto& m) { return write(m, seq, out); }, msg);
}

DecodeResult<ClientMessage> decode_client(std::span<const std::uint8_t> in) noexcept {
  DecodeResult<ClientMessage> r;
  MsgType type{};
  std::size_t len = 0;
  r.status = check_header(in, type, len);
  if (r.status == DecodeStatus::kOk && !is_client_type(type)) {
    r.status = DecodeStatus::kBadType;
  }
  if (r.status != DecodeStatus::kOk) {
    return r;
  }
  r.consumed = len;
  r.seq = get<std::uint32_t>(in, 4);
  switch (type) {
    case MsgType::kNewOrder:
      r.message = NewOrderMsg{get<std::uint64_t>(in, 8),    get<std::int64_t>(in, 16),
                              get<std::uint32_t>(in, 24),   get<std::uint32_t>(in, 28),
                              get_enum<Side>(in, 32),       get_enum<OrderType>(in, 33),
                              get_enum<TimeInForce>(in, 34)};
      break;
    case MsgType::kCancel:
      r.message = CancelMsg{get<std::uint64_t>(in, 8), get<std::uint32_t>(in, 16)};
      break;
    default:
      r.message = ModifyMsg{get<std::uint64_t>(in, 8), get<std::int64_t>(in, 16),
                            get<std::uint32_t>(in, 24), get<std::uint32_t>(in, 28)};
      break;
  }
  return r;
}

DecodeResult<ServerMessage> decode_server(std::span<const std::uint8_t> in) noexcept {
  DecodeResult<ServerMessage> r;
  MsgType type{};
  std::size_t len = 0;
  r.status = check_header(in, type, len);
  if (r.status == DecodeStatus::kOk && is_client_type(type)) {
    r.status = DecodeStatus::kBadType;
  }
  if (r.status != DecodeStatus::kOk) {
    return r;
  }
  r.consumed = len;
  r.seq = get<std::uint32_t>(in, 4);
  switch (type) {
    case MsgType::kAccepted:
      r.message = AcceptedMsg{get<std::uint64_t>(in, 8), get<std::int64_t>(in, 16),
                              get<std::uint32_t>(in, 24), get<std::uint32_t>(in, 28),
                              get_enum<Side>(in, 32)};
      break;
    case MsgType::kRejected:
      r.message = RejectedMsg{get<std::uint64_t>(in, 8), get<std::uint32_t>(in, 16),
                              get_enum<RejectReason>(in, 20)};
      break;
    case MsgType::kFill:
      r.message = FillMsg{get<std::uint64_t>(in, 8),  get<std::int64_t>(in, 16),
                          get<std::uint32_t>(in, 24), get<std::uint32_t>(in, 28),
                          get<std::uint32_t>(in, 32), get_enum<Side>(in, 36),
                          get_enum<Liquidity>(in, 37)};
      break;
    case MsgType::kCancelled:
      r.message = CancelledMsg{get<std::uint64_t>(in, 8), get<std::uint32_t>(in, 16),
                               get<std::uint32_t>(in, 20), get_enum<CancelReason>(in, 24)};
      break;
    default:
      r.message = ModifiedMsg{get<std::uint64_t>(in, 8), get<std::int64_t>(in, 16),
                              get<std::uint32_t>(in, 24), get<std::uint32_t>(in, 28)};
      break;
  }
  return r;
}

}  // namespace matchbook::proto
