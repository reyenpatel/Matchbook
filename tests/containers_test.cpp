// Unit tests for the optimized building blocks, checked against standard containers.

#include <cstdint>
#include <unordered_map>
#include <vector>

#include <gtest/gtest.h>

#include "matchbook/flat_order_index.hpp"
#include "matchbook/ladder_levels.hpp"
#include "matchbook/object_pool.hpp"
#include "matchbook/order.hpp"
#include "matchbook/util/random.hpp"

namespace matchbook {
namespace {

TEST(ObjectPoolTest, ReusesFreedSlotsAndGrowsInChunks) {
  ObjectPool<Order, 4> pool;
  Order* a = pool.allocate();
  Order* b = pool.allocate();
  EXPECT_NE(a, b);
  EXPECT_EQ(pool.live(), 2U);
  EXPECT_EQ(pool.capacity(), 4U);
  pool.deallocate(a);
  Order* c = pool.allocate();
  EXPECT_EQ(c, a);       // LIFO free list: the most recently freed slot comes back first
  EXPECT_EQ(c->id, 0U);  // and it is value-initialized again
  std::vector<Order*> more;
  for (int i = 0; i < 10; ++i) {
    more.push_back(pool.allocate());
  }
  EXPECT_EQ(pool.live(), 12U);
  EXPECT_GE(pool.capacity(), 12U);
  for (Order* o : more) {
    pool.deallocate(o);
  }
}

TEST(FlatOrderIndexTest, BehavesLikeUnorderedMapUnderRandomOperations) {
  FlatOrderIndex index(16);
  std::unordered_map<OrderId, Order*> model;
  std::vector<Order> storage(512);
  util::Rng rng(99);
  for (int step = 0; step < 200'000; ++step) {
    const OrderId id = 1 + rng.below(400);  // small key space forces collisions and reuse
    Order* value = &storage[id];
    switch (rng.below(3)) {
      case 0:
        if (!model.contains(id)) {
          index.insert(id, value);
          model[id] = value;
        }
        break;
      case 1:
        index.erase(id);
        model.erase(id);
        break;
      default:
        break;
    }
    const auto it = model.find(id);
    ASSERT_EQ(index.find(id), it == model.end() ? nullptr : it->second) << "step " << step;
    ASSERT_EQ(index.size(), model.size());
  }
  std::size_t visited = 0;
  index.for_each([&](OrderId id, Order* o) {
    EXPECT_EQ(model.at(id), o);
    ++visited;
  });
  EXPECT_EQ(visited, model.size());
}

TEST(FlatOrderIndexTest, EraseMissingKeyIsANoOp) {
  FlatOrderIndex index;
  Order o;
  index.insert(5, &o);
  index.erase(6);
  EXPECT_EQ(index.size(), 1U);
  EXPECT_EQ(index.find(5), &o);
}

template <Side S>
std::vector<Price> prices_best_first(const LadderLevels<S>& l) {
  std::vector<Price> v;
  l.for_each([&](const PriceLevel& level) {
    v.push_back(level.price);
    return true;
  });
  return v;
}

TEST(LadderLevelsTest, TracksBestAcrossWordBoundariesAndEdges) {
  LadderLevels<Side::kBuy> bids(SymbolConfig{10, 300});
  Order o1;
  Order o2;
  Order o3;
  o1.remaining = o2.remaining = o3.remaining = 1;
  bids.get_or_create(10).push_back(&o1);   // lowest valid price (bit 0)
  bids.get_or_create(300).push_back(&o2);  // highest valid price (last word)
  bids.get_or_create(140).push_back(&o3);
  EXPECT_EQ(bids.best()->price, 300);
  EXPECT_EQ(prices_best_first(bids), (std::vector<Price>{300, 140, 10}));
  PriceLevel& top = *bids.best();
  top.remove(&o2);
  bids.erase(top);
  EXPECT_EQ(bids.best()->price, 140);
  PriceLevel& mid = *bids.best();
  mid.remove(&o3);
  bids.erase(mid);
  EXPECT_EQ(bids.best()->price, 10);
  EXPECT_EQ(bids.level_count(), 1U);
}

TEST(LadderLevelsTest, AskSideBestIsLowest) {
  LadderLevels<Side::kSell> asks(SymbolConfig{1, 1000});
  Order a;
  Order b;
  a.remaining = b.remaining = 1;
  asks.get_or_create(700).push_back(&a);
  asks.get_or_create(65).push_back(&b);
  EXPECT_EQ(asks.best()->price, 65);
  EXPECT_EQ(prices_best_first(asks), (std::vector<Price>{65, 700}));
}

}  // namespace
}  // namespace matchbook
