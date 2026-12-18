#pragma once

// SpscRing: a bounded, lock-free, single-producer single-consumer queue.
//
// Exactly one thread may push and exactly one other thread may pop.
//
// How it works without locks:
//   - `tail_` is written only by the producer and `head_` only by the consumer.
//     Each index only ever increases; slot = index & (Capacity - 1).
//   - The producer writes the element, then publishes it with a *release* store
//     of tail_. The consumer reads tail_ with an *acquire* load, which makes the
//     element write visible before it reads the slot. Symmetrically, the consumer
//     releases a slot by a release store of head_, which the producer acquires
//     before reusing that slot.
//   - Each side keeps a cached copy of the other side's index and only re-reads
//     the shared atomic when the cache says the ring looks full (or empty). That
//     cuts cross-core cache traffic to roughly once per lap instead of every call.
//
// False sharing: producer-owned and consumer-owned fields sit on separate
// 128-byte-aligned blocks. 128 covers Apple Silicon's 128-byte cache lines and
// the adjacent-line prefetcher on x86 (which pulls 64-byte lines in pairs).

#include <array>
#include <atomic>
#include <cstddef>
#include <type_traits>

namespace matchbook {

inline constexpr std::size_t kCacheLineSize = 128;

template <class T, std::size_t Capacity>
class SpscRing {
  static_assert(Capacity >= 2 && (Capacity & (Capacity - 1)) == 0,
                "Capacity must be a power of two so index & mask replaces modulo");
  static_assert(std::is_trivially_copyable_v<T>, "elements are copied by value");

 public:
  static constexpr std::size_t kCapacity = Capacity;

  /// Producer only. Returns false if the ring is full.
  bool try_push(const T& value) noexcept {
    const std::size_t tail = tail_.load(std::memory_order_relaxed);  // we own tail_
    if (tail - cached_head_ == Capacity) {
      cached_head_ = head_.load(std::memory_order_acquire);
      if (tail - cached_head_ == Capacity) {
        return false;
      }
    }
    slots_[tail & kMask] = value;
    tail_.store(tail + 1, std::memory_order_release);  // publish the element
    return true;
  }

  /// Consumer only. Returns false if the ring is empty.
  bool try_pop(T& out) noexcept {
    const std::size_t head = head_.load(std::memory_order_relaxed);  // we own head_
    if (head == cached_tail_) {
      cached_tail_ = tail_.load(std::memory_order_acquire);
      if (head == cached_tail_) {
        return false;
      }
    }
    out = slots_[head & kMask];
    head_.store(head + 1, std::memory_order_release);  // hand the slot back
    return true;
  }

  /// Approximate (racy) emptiness check; exact when called by the consumer.
  [[nodiscard]] bool empty() const noexcept {
    return head_.load(std::memory_order_acquire) == tail_.load(std::memory_order_acquire);
  }

  /// Approximate (racy) number of queued elements.
  [[nodiscard]] std::size_t size_approx() const noexcept {
    return tail_.load(std::memory_order_acquire) - head_.load(std::memory_order_acquire);
  }

 private:
  static constexpr std::size_t kMask = Capacity - 1;

  // Consumer-owned block.
  alignas(kCacheLineSize) std::atomic<std::size_t> head_{0};
  std::size_t cached_tail_ = 0;
  // Producer-owned block.
  alignas(kCacheLineSize) std::atomic<std::size_t> tail_{0};
  std::size_t cached_head_ = 0;
  // Storage starts on its own line so element writes never touch the indices.
  alignas(kCacheLineSize) std::array<T, Capacity> slots_{};
};

}  // namespace matchbook
