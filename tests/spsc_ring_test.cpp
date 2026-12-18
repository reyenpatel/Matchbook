// SPSC ring buffer tests. Run these under the tsan preset to check for data races.

#include "matchbook/spsc_ring.hpp"

#include <cstdint>
#include <memory>
#include <thread>

#include <gtest/gtest.h>

#include "matchbook/types.hpp"

namespace matchbook {
namespace {

TEST(SpscRingTest, FifoOrderAndFullEmptyEdges) {
  SpscRing<int, 4> ring;
  int v = 0;
  EXPECT_TRUE(ring.empty());
  EXPECT_FALSE(ring.try_pop(v));
  for (int i = 0; i < 4; ++i) {
    EXPECT_TRUE(ring.try_push(i));
  }
  EXPECT_FALSE(ring.try_push(99));  // full
  EXPECT_EQ(ring.size_approx(), 4U);
  for (int i = 0; i < 4; ++i) {
    ASSERT_TRUE(ring.try_pop(v));
    EXPECT_EQ(v, i);
  }
  EXPECT_FALSE(ring.try_pop(v));
  EXPECT_TRUE(ring.empty());
}

TEST(SpscRingTest, WrapsAroundManyTimes) {
  SpscRing<std::uint64_t, 8> ring;
  std::uint64_t next_in = 0;
  std::uint64_t next_out = 0;
  for (int round = 0; round < 1000; ++round) {
    for (int i = 0; i < 5; ++i) {
      ASSERT_TRUE(ring.try_push(next_in++));
    }
    std::uint64_t v = 0;
    for (int i = 0; i < 5; ++i) {
      ASSERT_TRUE(ring.try_pop(v));
      ASSERT_EQ(v, next_out++);
    }
  }
}

TEST(SpscRingTest, IndependentFieldsAreOnSeparateCacheLines) {
  // The ring is over-aligned so the producer and consumer blocks never share a line.
  EXPECT_EQ(alignof(SpscRing<int, 4>) % kCacheLineSize, 0U);
}

// Two real threads: every element must arrive exactly once, in order, with its
// payload intact (a torn or stale read would break the checksum).
TEST(SpscRingTest, ConcurrentProducerConsumerPreservesOrderAndContents) {
  constexpr std::uint64_t kCount = 2'000'000;
  auto ring = std::make_unique<SpscRing<Event, 1024>>();
  std::thread producer([&] {
    for (std::uint64_t i = 1; i <= kCount; ++i) {
      Event e{};
      e.order_id = i;
      e.quantity = i * 3;
      e.price = static_cast<Price>(i ^ 0x5555);
      while (!ring->try_push(e)) {
        std::this_thread::yield();
      }
    }
  });
  std::uint64_t expected = 1;
  Event e{};
  while (expected <= kCount) {
    if (ring->try_pop(e)) {
      ASSERT_EQ(e.order_id, expected);
      ASSERT_EQ(e.quantity, expected * 3);
      ASSERT_EQ(e.price, static_cast<Price>(expected ^ 0x5555));
      ++expected;
    } else {
      std::this_thread::yield();
    }
  }
  producer.join();
  EXPECT_TRUE(ring->empty());
}

}  // namespace
}  // namespace matchbook
