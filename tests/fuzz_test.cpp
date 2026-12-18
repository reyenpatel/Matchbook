// Differential fuzz tests that run as part of the normal unit test suite.
// For long runs (10M+ events), use the matchbook_fuzz executable.

#include <cstdint>

#include <gtest/gtest.h>

#include "matchbook/order_book.hpp"
#include "matchbook/util/order_flow.hpp"

#include "fuzz_harness.hpp"

namespace matchbook {
namespace {

template <class Config>
class DifferentialFuzzTest : public ::testing::Test {};

using Configs = ::testing::Types<BaselineConfig, LadderConfig, PooledConfig, FastConfig>;
TYPED_TEST_SUITE(DifferentialFuzzTest, Configs);

TYPED_TEST(DifferentialFuzzTest, MatchesReferenceBookAcrossSeeds) {
  for (std::uint64_t seed = 1; seed <= 12; ++seed) {
    const auto r = test::run_differential<TypeParam>(seed, 20'000);
    ASSERT_FALSE(r.failure.has_value()) << *r.failure;
    EXPECT_GT(r.events_checked, 20'000U);
  }
}

TEST(OrderFlowTest, SameSeedGivesSameCommands) {
  util::OrderFlow a(42, {});
  util::OrderFlow b(42, {});
  for (int i = 0; i < 1000; ++i) {
    ASSERT_EQ(a.next(), b.next());
  }
}

}  // namespace
}  // namespace matchbook
