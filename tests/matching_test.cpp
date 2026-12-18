#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "matchbook/events.hpp"
#include "matchbook/order_book.hpp"

#include "book_test_util.hpp"

namespace matchbook {
namespace {

using test::kSym;
using test::limit;
using test::market;
using test::only;

template <class Config>
class MatchingTest : public ::testing::Test {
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
TYPED_TEST_SUITE(MatchingTest, Configs);

TYPED_TEST(MatchingTest, ExactFillRemovesBothOrders) {
  this->send(limit(1, Side::kSell, 100, 10));
  auto evs = this->send(limit(2, Side::kBuy, 100, 10));
  ASSERT_EQ(evs.size(), 4U);
  EXPECT_EQ(evs[0], events::accepted(kSym, 2, Side::kBuy, 100, 10));
  EXPECT_EQ(evs[1], events::trade(kSym, 2, 1, Side::kBuy, 100, 10, 0, 0));
  EXPECT_EQ(evs[2], events::level_update(kSym, Side::kSell, 100, 0));
  EXPECT_EQ(evs[3], events::top_of_book(kSym, {0, 0, 0}, {0, 0, 0}));
  EXPECT_EQ(this->book.order_count(), 0U);
}

TYPED_TEST(MatchingTest, TradesAtRestingPrice) {
  this->send(limit(1, Side::kSell, 100, 10));
  auto trades = only(this->send(limit(2, Side::kBuy, 105, 10)), EventType::kTrade);
  ASSERT_EQ(trades.size(), 1U);
  EXPECT_EQ(trades[0].price, 100);  // the buyer gets price improvement
}

TYPED_TEST(MatchingTest, NonCrossingLimitRests) {
  this->send(limit(1, Side::kSell, 101, 10));
  auto evs = this->send(limit(2, Side::kBuy, 100, 10));
  EXPECT_TRUE(only(evs, EventType::kTrade).empty());
  EXPECT_EQ(this->book.order_count(), 2U);
}

TYPED_TEST(MatchingTest, PartialFillOfMakerKeepsQueuePosition) {
  this->send(limit(1, Side::kSell, 100, 10));
  this->send(limit(2, Side::kSell, 100, 10));
  auto evs = this->send(limit(3, Side::kBuy, 100, 4));
  auto trades = only(evs, EventType::kTrade);
  ASSERT_EQ(trades.size(), 1U);
  EXPECT_EQ(trades[0], events::trade(kSym, 3, 1, Side::kBuy, 100, 4, 0, 6));
  EXPECT_EQ(this->book.best_ask()->quantity, 16U);
  // Order 1 is still first in the queue with 6 left.
  const Order* first = this->book.find(1);
  ASSERT_NE(first, nullptr);
  EXPECT_EQ(first->remaining, 6U);
  EXPECT_EQ(first->prev, nullptr);
  // The next buy hits order 1 again before order 2.
  trades = only(this->send(limit(4, Side::kBuy, 100, 8)), EventType::kTrade);
  ASSERT_EQ(trades.size(), 2U);
  EXPECT_EQ(trades[0].maker_order_id, 1U);
  EXPECT_EQ(trades[0].quantity, 6U);
  EXPECT_EQ(trades[1].maker_order_id, 2U);
  EXPECT_EQ(trades[1].quantity, 2U);
}

TYPED_TEST(MatchingTest, PartialFillOfTakerRestsRemainder) {
  this->send(limit(1, Side::kSell, 100, 3));
  auto evs = this->send(limit(2, Side::kBuy, 101, 10));
  EXPECT_EQ(only(evs, EventType::kTrade).size(), 1U);
  EXPECT_EQ(*this->book.best_bid(), (LevelView{101, 7, 1}));
  EXPECT_FALSE(this->book.best_ask().has_value());
  EXPECT_EQ(evs.back(), events::top_of_book(kSym, {101, 7, 0}, {0, 0, 0}));
}

TYPED_TEST(MatchingTest, SweepsMultipleLevelsInPriceThenTimeOrder) {
  this->send(limit(1, Side::kSell, 102, 5));
  this->send(limit(2, Side::kSell, 100, 5));
  this->send(limit(3, Side::kSell, 101, 5));
  this->send(limit(4, Side::kSell, 100, 5));
  auto evs = this->send(limit(5, Side::kBuy, 101, 18));
  const std::vector<Event> expected = {
      events::accepted(kSym, 5, Side::kBuy, 101, 18),
      events::trade(kSym, 5, 2, Side::kBuy, 100, 5, 13, 0),
      events::trade(kSym, 5, 4, Side::kBuy, 100, 5, 8, 0),
      events::level_update(kSym, Side::kSell, 100, 0),
      events::trade(kSym, 5, 3, Side::kBuy, 101, 5, 3, 0),
      events::level_update(kSym, Side::kSell, 101, 0),
      events::level_update(kSym, Side::kBuy, 101, 3),
      events::top_of_book(kSym, {101, 3, 0}, {102, 5, 0}),
  };
  EXPECT_EQ(evs, expected);
}

TYPED_TEST(MatchingTest, SellTakerHitsHighestBidFirst) {
  this->send(limit(1, Side::kBuy, 99, 5));
  this->send(limit(2, Side::kBuy, 100, 5));
  auto trades = only(this->send(limit(3, Side::kSell, 99, 7)), EventType::kTrade);
  ASSERT_EQ(trades.size(), 2U);
  EXPECT_EQ(trades[0].maker_order_id, 2U);
  EXPECT_EQ(trades[0].price, 100);
  EXPECT_EQ(trades[1].maker_order_id, 1U);
  EXPECT_EQ(trades[1].price, 99);
}

TYPED_TEST(MatchingTest, MarketOrderSweepsAndCancelsRemainder) {
  this->send(limit(1, Side::kSell, 100, 5));
  this->send(limit(2, Side::kSell, 200, 5));
  auto evs = this->send(market(3, Side::kBuy, 12));
  EXPECT_EQ(only(evs, EventType::kTrade).size(), 2U);
  auto cancels = only(evs, EventType::kCancelled);
  ASSERT_EQ(cancels.size(), 1U);
  EXPECT_EQ(cancels[0], events::cancelled(kSym, 3, Side::kBuy, 2, CancelReason::kNoLiquidity));
  EXPECT_EQ(this->book.order_count(), 0U);
}

TYPED_TEST(MatchingTest, MarketOrderOnEmptyBookIsCancelled) {
  auto evs = this->send(market(1, Side::kSell, 5));
  ASSERT_EQ(evs.size(), 2U);
  EXPECT_EQ(evs[0].type, EventType::kAccepted);
  EXPECT_EQ(evs[1], events::cancelled(kSym, 1, Side::kSell, 5, CancelReason::kNoLiquidity));
}

TYPED_TEST(MatchingTest, MarketOrderNeverRestsEvenWithGtc) {
  this->send(market(1, Side::kBuy, 5, TimeInForce::kGtc));
  EXPECT_EQ(this->book.order_count(), 0U);
}

TYPED_TEST(MatchingTest, IocFillsWhatItCanAndCancelsTheRest) {
  this->send(limit(1, Side::kSell, 100, 4));
  this->send(limit(2, Side::kSell, 102, 4));
  auto evs = this->send(limit(3, Side::kBuy, 101, 10, TimeInForce::kIoc));
  EXPECT_EQ(only(evs, EventType::kTrade).size(), 1U);
  EXPECT_EQ(only(evs, EventType::kCancelled)[0].quantity, 6U);
  EXPECT_FALSE(this->book.best_bid().has_value());
}

TYPED_TEST(MatchingTest, FokKilledWhenNotFullyFillable) {
  this->send(limit(1, Side::kSell, 100, 4));
  this->send(limit(2, Side::kSell, 102, 4));
  auto evs = this->send(limit(3, Side::kBuy, 101, 5, TimeInForce::kFok));
  ASSERT_EQ(evs.size(), 2U);
  EXPECT_EQ(evs[1], events::cancelled(kSym, 3, Side::kBuy, 5, CancelReason::kFillOrKill));
  EXPECT_EQ(this->book.best_ask()->quantity, 4U);  // untouched
}

TYPED_TEST(MatchingTest, FokFillsWhenEnoughLiquidityAcrossLevels) {
  this->send(limit(1, Side::kSell, 100, 4));
  this->send(limit(2, Side::kSell, 101, 4));
  auto evs = this->send(limit(3, Side::kBuy, 101, 8, TimeInForce::kFok));
  EXPECT_EQ(only(evs, EventType::kTrade).size(), 2U);
  EXPECT_TRUE(only(evs, EventType::kCancelled).empty());
  EXPECT_EQ(this->book.order_count(), 0U);
}

TYPED_TEST(MatchingTest, MarketFokUsesAllLevels) {
  this->send(limit(1, Side::kBuy, 50, 4));
  this->send(limit(2, Side::kBuy, 10, 4));
  auto evs = this->send(market(3, Side::kSell, 8, TimeInForce::kFok));
  EXPECT_EQ(only(evs, EventType::kTrade).size(), 2U);
}

}  // namespace
}  // namespace matchbook
