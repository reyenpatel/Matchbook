#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "matchbook/events.hpp"
#include "matchbook/matching_engine.hpp"
#include "matchbook/order_book.hpp"

#include "book_test_util.hpp"

namespace matchbook {
namespace {

using test::cancel;
using test::kSym;
using test::limit;
using test::modify;
using test::only;

template <class Config>
class CancelModifyTest : public ::testing::Test {
 protected:
  OrderBook<Config> book{kSym, SymbolConfig{1, 10'000}};
  std::vector<Event> out;

  std::vector<Event> send(const Command& c) {
    out.clear();
    book.process(c, out);
    std::string why;
    EXPECT_TRUE(book.check_invariants(&why)) << why;
    return out;
  }
};

using Configs = ::testing::Types<BaselineConfig, LadderConfig, PooledConfig, FastConfig>;
TYPED_TEST_SUITE(CancelModifyTest, Configs);

TYPED_TEST(CancelModifyTest, CancelRemovesOrderAndEmptyLevel) {
  this->send(limit(1, Side::kBuy, 100, 10));
  auto evs = this->send(cancel(1));
  const std::vector<Event> expected = {
      events::cancelled(kSym, 1, Side::kBuy, 10, CancelReason::kUser),
      events::level_update(kSym, Side::kBuy, 100, 0),
      events::top_of_book(kSym, {0, 0, 0}, {0, 0, 0}),
  };
  EXPECT_EQ(evs, expected);
  EXPECT_EQ(this->book.order_count(), 0U);
  EXPECT_FALSE(this->book.best_bid().has_value());
}

TYPED_TEST(CancelModifyTest, CancelFromMiddleOfQueueKeepsOthersInOrder) {
  this->send(limit(1, Side::kSell, 100, 1));
  this->send(limit(2, Side::kSell, 100, 2));
  this->send(limit(3, Side::kSell, 100, 3));
  this->send(cancel(2));
  EXPECT_EQ(*this->book.best_ask(), (LevelView{100, 4, 2}));
  const Order* first = this->book.find(1);
  ASSERT_NE(first->next, nullptr);
  EXPECT_EQ(first->next->id, 3U);
}

TYPED_TEST(CancelModifyTest, CancelPartiallyFilledOrderCancelsRemainder) {
  this->send(limit(1, Side::kSell, 100, 10));
  this->send(limit(2, Side::kBuy, 100, 4));
  auto evs = this->send(cancel(1));
  EXPECT_EQ(evs[0], events::cancelled(kSym, 1, Side::kSell, 6, CancelReason::kUser));
}

TYPED_TEST(CancelModifyTest, CancelUnknownOrFilledOrderIsRejected) {
  EXPECT_EQ(this->send(cancel(42))[0], events::rejected(kSym, 42, RejectReason::kUnknownOrder));
  this->send(limit(1, Side::kSell, 100, 5));
  this->send(limit(2, Side::kBuy, 100, 5));  // fully fills order 1
  EXPECT_EQ(this->send(cancel(1))[0].reject_reason, RejectReason::kUnknownOrder);
  this->send(limit(3, Side::kBuy, 99, 5));
  this->send(cancel(3));
  EXPECT_EQ(this->send(cancel(3))[0].reject_reason, RejectReason::kUnknownOrder);
}

TYPED_TEST(CancelModifyTest, CancelledIdCanBeReused) {
  this->send(limit(1, Side::kBuy, 100, 5));
  this->send(cancel(1));
  EXPECT_EQ(this->send(limit(1, Side::kBuy, 100, 5))[0].type, EventType::kAccepted);
}

TYPED_TEST(CancelModifyTest, ReducingQuantityKeepsPriority) {
  this->send(limit(1, Side::kBuy, 100, 10));
  this->send(limit(2, Side::kBuy, 100, 10));
  auto evs = this->send(modify(1, 100, 4));
  const std::vector<Event> expected = {
      events::modified(kSym, 1, Side::kBuy, 100, 4),
      events::level_update(kSym, Side::kBuy, 100, 14),
      events::top_of_book(kSym, {100, 14, 0}, {0, 0, 0}),
  };
  EXPECT_EQ(evs, expected);
  auto trades = only(this->send(limit(3, Side::kSell, 100, 4)), EventType::kTrade);
  ASSERT_EQ(trades.size(), 1U);
  EXPECT_EQ(trades[0].maker_order_id, 1U);  // still first in line
}

TYPED_TEST(CancelModifyTest, IncreasingQuantityLosesPriority) {
  this->send(limit(1, Side::kBuy, 100, 10));
  this->send(limit(2, Side::kBuy, 100, 10));
  this->send(modify(1, 100, 11));
  EXPECT_EQ(*this->book.best_bid(), (LevelView{100, 21, 2}));
  auto trades = only(this->send(limit(3, Side::kSell, 100, 4)), EventType::kTrade);
  ASSERT_EQ(trades.size(), 1U);
  EXPECT_EQ(trades[0].maker_order_id, 2U);
}

TYPED_TEST(CancelModifyTest, ChangingPriceLosesPriorityAndMoves) {
  this->send(limit(1, Side::kBuy, 100, 10));
  this->send(limit(2, Side::kBuy, 101, 10));
  this->send(modify(1, 101, 10));
  EXPECT_EQ(this->book.depth(Side::kBuy, 5), (std::vector<LevelView>{{101, 20, 2}}));
  EXPECT_EQ(this->book.find(2)->next->id, 1U);
}

TYPED_TEST(CancelModifyTest, SameQuantityAndPriceIsANoOp) {
  this->send(limit(1, Side::kBuy, 100, 10));
  auto evs = this->send(modify(1, 100, 10));
  ASSERT_EQ(evs.size(), 1U);
  EXPECT_EQ(evs[0].type, EventType::kModified);
}

TYPED_TEST(CancelModifyTest, ModifyToCrossingPriceTrades) {
  this->send(limit(1, Side::kSell, 105, 5));
  this->send(limit(2, Side::kBuy, 100, 8));
  auto evs = this->send(modify(2, 105, 8));
  auto trades = only(evs, EventType::kTrade);
  ASSERT_EQ(trades.size(), 1U);
  EXPECT_EQ(trades[0], events::trade(kSym, 2, 1, Side::kBuy, 105, 5, 3, 0));
  EXPECT_EQ(*this->book.best_bid(), (LevelView{105, 3, 1}));
}

TYPED_TEST(CancelModifyTest, ModifyRejects) {
  this->send(limit(1, Side::kBuy, 100, 10));
  EXPECT_EQ(this->send(modify(9, 100, 5))[0].reject_reason, RejectReason::kUnknownOrder);
  EXPECT_EQ(this->send(modify(1, 100, 0))[0].reject_reason, RejectReason::kZeroQuantity);
  EXPECT_EQ(this->send(modify(1, 0, 5))[0].reject_reason, RejectReason::kPriceOutOfRange);
  EXPECT_EQ(this->book.find(1)->remaining, 10U);
}

// ---- Engine ---------------------------------------------------------------

TEST(MatchingEngineTest, RoutesBySymbolAndKeepsBooksIndependent) {
  MatchingEngine<BaselineConfig> engine;
  engine.add_symbol(1, {});
  engine.add_symbol(2, {});
  std::vector<Event> out;
  Command a = limit(1, Side::kSell, 100, 5);
  a.symbol = 1;
  Command b = limit(1, Side::kBuy, 100, 5);  // same id, other symbol, would cross
  b.symbol = 2;
  engine.process(a, out);
  engine.process(b, out);
  EXPECT_TRUE(only(out, EventType::kTrade).empty());
  EXPECT_EQ(engine.book(1)->order_count(), 1U);
  EXPECT_EQ(engine.book(2)->order_count(), 1U);
}

TEST(MatchingEngineTest, RejectsUnknownSymbol) {
  MatchingEngine<BaselineConfig> engine;
  engine.add_symbol(1, {});
  std::vector<Event> out;
  Command c = limit(1, Side::kBuy, 100, 5);
  c.symbol = 3;
  engine.process(c, out);
  ASSERT_EQ(out.size(), 1U);
  EXPECT_EQ(out[0], events::rejected(3, 1, RejectReason::kUnknownSymbol));
}

TEST(MatchingEngineTest, RejectsBadSymbolConfig) {
  MatchingEngine<BaselineConfig> engine;
  engine.add_symbol(1, {});
  EXPECT_THROW(engine.add_symbol(1, {}), std::invalid_argument);
  EXPECT_THROW(engine.add_symbol(2, {10, 5}), std::invalid_argument);
  EXPECT_THROW(engine.add_symbol(1U << 20U, {}), std::invalid_argument);
}

}  // namespace
}  // namespace matchbook
