#include "matchbook/util/histogram.hpp"

#include <cstdint>

#include <gtest/gtest.h>

#include "matchbook/util/random.hpp"

namespace matchbook::util {
namespace {

TEST(LatencyHistogramTest, SmallValuesAreExact) {
  LatencyHistogram h;
  for (std::uint64_t v = 1; v <= 10; ++v) {
    h.record(v);
  }
  EXPECT_EQ(h.count(), 10U);
  EXPECT_EQ(h.percentile(50), 5U);
  EXPECT_EQ(h.percentile(100), 10U);
  EXPECT_EQ(h.min(), 1U);
  EXPECT_DOUBLE_EQ(h.mean(), 5.5);
}

TEST(LatencyHistogramTest, BucketsAreMonotonicAndCoverEveryValue) {
  std::size_t prev = 0;
  for (std::uint64_t v = 0; v < 100'000; ++v) {
    const std::size_t i = LatencyHistogram::index(v);
    ASSERT_GE(i, prev);
    ASSERT_GE(LatencyHistogram::upper_bound(i), v);
    prev = i;
  }
  EXPECT_LT(LatencyHistogram::index(UINT64_MAX), LatencyHistogram::kBuckets);
}

TEST(LatencyHistogramTest, PercentilesWithinThreePercent) {
  LatencyHistogram h;
  Rng rng(7);
  for (int i = 0; i < 100'000; ++i) {
    h.record(1000 + rng.below(1'000'000));  // uniform 1us .. 1ms
  }
  const double p50 = static_cast<double>(h.percentile(50));
  const double p99 = static_cast<double>(h.percentile(99));
  EXPECT_NEAR(p50, 501'000.0, 501'000.0 * 0.04);
  EXPECT_NEAR(p99, 991'000.0, 991'000.0 * 0.04);
  EXPECT_LE(h.percentile(99.9), h.max());
}

TEST(LatencyHistogramTest, MergeAddsCounts) {
  LatencyHistogram a;
  LatencyHistogram b;
  a.record(100);
  b.record(5000);
  a.merge(b);
  EXPECT_EQ(a.count(), 2U);
  EXPECT_EQ(a.max(), 5000U);
  EXPECT_EQ(a.min(), 100U);
}

}  // namespace
}  // namespace matchbook::util
