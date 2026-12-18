#include <gtest/gtest.h>

#include <string>

#include "matchbook/version.hpp"

namespace {

TEST(Smoke, VersionStringMatchesComponents) {
  const std::string expected = std::to_string(matchbook::kVersionMajor) + "." +
                               std::to_string(matchbook::kVersionMinor) + "." +
                               std::to_string(matchbook::kVersionPatch);
  EXPECT_EQ(matchbook::version(), expected);
}

TEST(Smoke, VersionIsUsableAtCompileTime) {
  static_assert(matchbook::kVersionMajor >= 0);
  static_assert(!matchbook::kVersionString.empty());
  SUCCEED();
}

}  // namespace
