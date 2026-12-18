#pragma once

// LatencyHistogram: records non-negative integer values (nanoseconds) into
// log-linear buckets, like a simplified HdrHistogram.
//
// Each power-of-two range [2^k, 2^(k+1)) is split into 32 equal sub-buckets, so
// any recorded value is reported within about 3% of its true value, using a
// fixed ~15 KB of memory no matter how many samples are recorded. Recording is
// O(1): a count-leading-zeros and an array increment.

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>

namespace matchbook::util {

class LatencyHistogram {
 public:
  static constexpr unsigned kSubBits = 5;
  static constexpr std::uint64_t kSub = std::uint64_t{1} << kSubBits;  // 32
  static constexpr std::size_t kBuckets = (64 - kSubBits + 1) * kSub;

  void record(std::uint64_t value) noexcept {
    ++counts_[index(value)];
    ++count_;
    sum_ += value;
    max_ = std::max(max_, value);
    min_ = std::min(min_, value);
  }

  void merge(const LatencyHistogram& other) noexcept {
    for (std::size_t i = 0; i < kBuckets; ++i) {
      counts_[i] += other.counts_[i];
    }
    count_ += other.count_;
    sum_ += other.sum_;
    max_ = std::max(max_, other.max_);
    min_ = std::min(min_, other.min_);
  }

  [[nodiscard]] std::uint64_t count() const noexcept { return count_; }
  [[nodiscard]] std::uint64_t max() const noexcept { return count_ == 0 ? 0 : max_; }
  [[nodiscard]] std::uint64_t min() const noexcept { return count_ == 0 ? 0 : min_; }
  [[nodiscard]] double mean() const noexcept {
    return count_ == 0 ? 0.0 : static_cast<double>(sum_) / static_cast<double>(count_);
  }

  /// The value at percentile p (0 to 100): the smallest bucket upper bound that
  /// covers at least p% of samples, capped at the exact maximum.
  [[nodiscard]] std::uint64_t percentile(double p) const noexcept {
    if (count_ == 0) {
      return 0;
    }
    const auto target =
        static_cast<std::uint64_t>(std::max(1.0, (p / 100.0) * static_cast<double>(count_) + 0.5));
    std::uint64_t seen = 0;
    for (std::size_t i = 0; i < kBuckets; ++i) {
      seen += counts_[i];
      if (seen >= target) {
        return std::min(upper_bound(i), max_);
      }
    }
    return max_;
  }

  /// Bucket index for a value. Values below 32 get exact buckets.
  static constexpr std::size_t index(std::uint64_t v) noexcept {
    if (v < kSub) {
      return static_cast<std::size_t>(v);
    }
    const unsigned msb = 63U - static_cast<unsigned>(std::countl_zero(v));
    const unsigned shift = msb - kSubBits;
    const std::uint64_t sub = (v >> shift) & (kSub - 1);
    return static_cast<std::size_t>(((shift + 1) * kSub) + sub);
  }

  /// Largest value that maps to bucket i.
  static constexpr std::uint64_t upper_bound(std::size_t i) noexcept {
    if (i < kSub) {
      return i;
    }
    const std::uint64_t shift = (i / kSub) - 1;
    const std::uint64_t sub = i % kSub;
    return ((kSub + sub + 1) << shift) - 1;
  }

 private:
  std::array<std::uint64_t, kBuckets> counts_{};
  std::uint64_t count_ = 0;
  std::uint64_t sum_ = 0;
  std::uint64_t max_ = 0;
  std::uint64_t min_ = UINT64_MAX;
};

}  // namespace matchbook::util
