#pragma once

// Core value types shared by every part of matchbook: prices, quantities, the
// commands the engine accepts, and the events it produces.

#include <cstddef>
#include <cstdint>

namespace matchbook {

/// Price in integer ticks. Never floating point: see docs/DESIGN.md.
using Price = std::int64_t;
/// Order quantity in lots.
using Quantity = std::uint32_t;
/// Order identifier, unique per symbol among live orders. Zero is reserved.
using OrderId = std::uint64_t;
/// Symbol (instrument) identifier, used to route commands to a book.
using SymbolId = std::uint32_t;

enum class Side : std::uint8_t { kBuy = 0, kSell = 1 };

[[nodiscard]] constexpr Side opposite(Side s) noexcept {
  return s == Side::kBuy ? Side::kSell : Side::kBuy;
}

enum class OrderType : std::uint8_t {
  kLimit = 0,   ///< Executes at the limit price or better; the remainder may rest.
  kMarket = 1,  ///< Executes at any price; the remainder never rests.
};

enum class TimeInForce : std::uint8_t {
  kGtc = 0,  ///< Good till cancel: an unfilled limit remainder rests in the book.
  kIoc = 1,  ///< Immediate or cancel: fill what is possible now, cancel the rest.
  kFok = 2,  ///< Fill or kill: fill the whole quantity now or do nothing.
};

enum class CommandType : std::uint8_t { kNew = 0, kCancel = 1, kModify = 2 };

/// A request to the matching engine.
///
/// - kNew: all fields are used.
/// - kCancel: symbol and order_id.
/// - kModify: symbol, order_id, price (new limit price) and quantity (new open quantity).
struct Command {
  CommandType type{};
  Side side{};
  OrderType order_type{};
  TimeInForce tif{};
  SymbolId symbol{};
  OrderId order_id{};
  Price price{};
  Quantity quantity{};

  bool operator==(const Command&) const = default;
};

enum class RejectReason : std::uint8_t {
  kNone = 0,
  kUnknownSymbol = 1,
  kUnknownOrder = 2,
  kZeroQuantity = 3,
  kPriceOutOfRange = 4,
  kDuplicateOrderId = 5,
  kInvalidOrderId = 6,
  kInvalidCommand = 7,
};

enum class CancelReason : std::uint8_t {
  kNone = 0,
  kUser = 1,         ///< Cancelled by a cancel command.
  kNoLiquidity = 2,  ///< Market or IOC remainder that could not be filled.
  kFillOrKill = 3,   ///< FOK order that could not be filled completely.
};

enum class EventType : std::uint8_t {
  kAccepted = 0,     ///< A new order passed validation.
  kRejected = 1,     ///< A command failed validation; nothing changed.
  kTrade = 2,        ///< A taker order executed against a resting maker order.
  kCancelled = 3,    ///< An order (or its unfilled remainder) left the book.
  kModified = 4,     ///< A modify command was applied.
  kLevelUpdate = 5,  ///< Level 2: the aggregate quantity at a price level changed.
  kTopOfBook = 6,    ///< The best bid or best ask (price or quantity) changed.
};

/// An output of the matching engine. A flat, trivially copyable 64-byte struct
/// so it can be copied through ring buffers and compared field by field.
/// Fields that a given event type does not use are zero.
struct Event {
  EventType type{};
  Side side{};  ///< Order side; the taker side for trades; the level side for level updates.
  RejectReason reject_reason{};
  CancelReason cancel_reason{};
  SymbolId symbol{};
  OrderId order_id{};            ///< The order the event is about. For trades: the taker.
  OrderId maker_order_id{};      ///< Trades only: the resting order.
  Price price{};                 ///< Trade, modify, or level price. Top of book: best bid price.
  Price ask_price{};             ///< Top of book only: best ask price.
  std::uint64_t quantity{};      ///< Trade, cancel, modify or level quantity. Top of book: bid qty.
  std::uint64_t ask_quantity{};  ///< Top of book only: best ask quantity.
  Quantity maker_remaining{};    ///< Trades only: maker quantity left after this fill.
  Quantity taker_remaining{};    ///< Trades only: taker quantity left after this fill.

  bool operator==(const Event&) const = default;
};

static_assert(sizeof(Event) == 64, "Event should fill exactly one 64-byte cache line");

/// Configuration for one symbol's book.
struct SymbolConfig {
  Price min_price = 1;        ///< Lowest valid limit price, in ticks.
  Price max_price = 100'000;  ///< Highest valid limit price, in ticks.
  /// Live orders to pre-size the order index and pool for at startup (0 = grow on demand).
  std::size_t expected_orders = 0;
};

/// A read-only view of one aggregated price level.
struct LevelView {
  Price price{};
  std::uint64_t quantity{};
  std::uint32_t order_count{};

  bool operator==(const LevelView&) const = default;
};

}  // namespace matchbook
