#include "matchbook/order_book.hpp"

#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "matchbook/events.hpp"

#include "book_test_util.hpp"

namespace matchbook {
namespace {

using test::kSym;
using test::limit;
using test::only;

// Every test runs against each book configuration.
template <class Config>
class OrderBookTest : public ::testing::Test {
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
TYPED_TEST_SUITE(OrderBookTest, Configs);

TYPED_TEST(OrderBookTest, EmptyBookHasNoTopOfBook) {
  EXPECT_FALSE(this->book.best_bid().has_value());
  EXPECT_FALSE(this->book.best_ask().has_value());
  EXPECT_EQ(this->book.order_count(), 0U);
  EXPECT_TRUE(this->book.depth(Side::kBuy, 5).empty());
}

TYPED_TEST(OrderBookTest, RestingBuyEmitsAcceptLevelAndTop) {
  auto evs = this->send(limit(1, Side::kBuy, 100, 10));
  ASSERT_EQ(evs.size(), 3U);
  EXPECT_EQ(evs[0], events::accepted(kSym, 1, Side::kBuy, 100, 10));
  EXPECT_EQ(evs[1], events::level_update(kSym, Side::kBuy, 100, 10));
  EXPECT_EQ(evs[2], events::top_of_book(kSym, {100, 10, 0}, {0, 0, 0}));
  ASSERT_TRUE(this->book.best_bid().has_value());
  EXPECT_EQ(*this->book.best_bid(), (LevelView{100, 10, 1}));
}

TYPED_TEST(OrderBookTest, BestBidIsHighestAndBestAskIsLowest) {
  this->send(limit(1, Side::kBuy, 99, 1));
  this->send(limit(2, Side::kBuy, 101, 2));
  this->send(limit(3, Side::kBuy, 100, 3));
  this->send(limit(4, Side::kSell, 105, 4));
  this->send(limit(5, Side::kSell, 103, 5));
  this->send(limit(6, Side::kSell, 104, 6));
  EXPECT_EQ(this->book.best_bid()->price, 101);
  EXPECT_EQ(this->book.best_ask()->price, 103);
  EXPECT_EQ(this->book.depth(Side::kBuy, 10),
            (std::vector<LevelView>{{101, 2, 1}, {100, 3, 1}, {99, 1, 1}}));
  EXPECT_EQ(this->book.depth(Side::kSell, 2), (std::vector<LevelView>{{103, 5, 1}, {104, 6, 1}}));
}

TYPED_TEST(OrderBookTest, SamePriceOrdersAggregateInArrivalOrder) {
  this->send(limit(1, Side::kSell, 100, 5));
  auto evs = this->send(limit(2, Side::kSell, 100, 7));
  EXPECT_EQ(only(evs, EventType::kLevelUpdate)[0],
            events::level_update(kSym, Side::kSell, 100, 12));
  EXPECT_EQ(*this->book.best_ask(), (LevelView{100, 12, 2}));
  const Order* first = this->book.find(1);
  ASSERT_NE(first, nullptr);
  ASSERT_NE(first->next, nullptr);
  EXPECT_EQ(first->next->id, 2U);
}

TYPED_TEST(OrderBookTest, WorseOrderDoesNotChangeTopOfBook) {
  this->send(limit(1, Side::kBuy, 100, 5));
  auto evs = this->send(limit(2, Side::kBuy, 99, 5));
  EXPECT_TRUE(only(evs, EventType::kTopOfBook).empty());
}

TYPED_TEST(OrderBookTest, RejectsInvalidNewOrders) {
  this->send(limit(1, Side::kBuy, 100, 5));
  struct Case {
    Command cmd;
    RejectReason reason;
  };
  const std::vector<Case> cases = {
      {limit(0, Side::kBuy, 100, 5), RejectReason::kInvalidOrderId},
      {limit(2, Side::kBuy, 100, 0), RejectReason::kZeroQuantity},
      {limit(3, Side::kBuy, 0, 5), RejectReason::kPriceOutOfRange},
      {limit(4, Side::kBuy, 10'001, 5), RejectReason::kPriceOutOfRange},
      {limit(1, Side::kSell, 200, 5), RejectReason::kDuplicateOrderId},
  };
  for (const auto& c : cases) {
    auto evs = this->send(c.cmd);
    ASSERT_EQ(evs.size(), 1U);
    EXPECT_EQ(evs[0], events::rejected(kSym, c.cmd.order_id, c.reason));
  }
  EXPECT_EQ(this->book.order_count(), 1U);
}

TYPED_TEST(OrderBookTest, RejectsUnknownEnumValues) {
  Command c = limit(9, Side::kBuy, 100, 5);
  c.side = static_cast<Side>(7);
  auto evs = this->send(c);
  ASSERT_EQ(evs.size(), 1U);
  EXPECT_EQ(evs[0].reject_reason, RejectReason::kInvalidCommand);
}

}  // namespace
}  // namespace matchbook
