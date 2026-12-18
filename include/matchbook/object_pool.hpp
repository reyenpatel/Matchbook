#pragma once

// ObjectPool<T>: a free-list allocator for fixed-size objects.
//
// Memory is carved from large chunks; freed objects go onto an intrusive
// singly linked free list (the link lives inside the freed slot itself), so
// allocate() and deallocate() are a couple of pointer moves with no system
// allocator call on the hot path. Chunks are only released when the pool dies.
//
// Single-threaded by design: each book owns its pool on the matching thread.

#include <cstddef>
#include <memory>
#include <new>
#include <type_traits>
#include <vector>

namespace matchbook {

// This is raw-storage code: a union of a free-list link and object bytes, and a
// cast between them, are the point of the data structure.
// NOLINTBEGIN(cppcoreguidelines-avoid-c-arrays,modernize-avoid-c-arrays,cppcoreguidelines-pro-type-union-access,cppcoreguidelines-pro-type-reinterpret-cast)
template <class T, std::size_t ChunkSize = 4096>
class ObjectPool {
  static_assert(std::is_trivially_destructible_v<T>,
                "ObjectPool skips destructors, so T must be trivially destructible");

 public:
  ObjectPool() = default;
  ObjectPool(const ObjectPool&) = delete;
  ObjectPool& operator=(const ObjectPool&) = delete;
  ObjectPool(ObjectPool&&) = delete;
  ObjectPool& operator=(ObjectPool&&) = delete;
  ~ObjectPool() = default;

  /// Returns a value-initialized T.
  [[nodiscard]] T* allocate() {
    if (free_ == nullptr) {
      grow();
    }
    Slot* s = free_;
    free_ = s->next;
    ++live_;
    return ::new (static_cast<void*>(s->storage)) T{};
  }

  void deallocate(T* obj) noexcept {
    auto* s = reinterpret_cast<Slot*>(obj);
    s->next = free_;
    free_ = s;
    --live_;
  }

  [[nodiscard]] std::size_t live() const noexcept { return live_; }
  [[nodiscard]] std::size_t capacity() const noexcept { return chunks_.size() * ChunkSize; }

  /// Pre-allocates room for at least n objects (e.g. at startup, off the hot path).
  void reserve(std::size_t n) {
    while (capacity() < n) {
      grow();
    }
  }

 private:
  // A slot holds either a live T or, while free, the free-list link.
  union Slot {
    Slot* next;
    alignas(T) std::byte storage[sizeof(T)];
  };

  void grow() {
    auto chunk = std::make_unique<Slot[]>(ChunkSize);
    for (std::size_t i = 0; i < ChunkSize; ++i) {
      chunk[i].next = free_;
      free_ = &chunk[i];
    }
    chunks_.push_back(std::move(chunk));
  }

  std::vector<std::unique_ptr<Slot[]>> chunks_;
  Slot* free_ = nullptr;
  std::size_t live_ = 0;
};
// NOLINTEND(cppcoreguidelines-avoid-c-arrays,modernize-avoid-c-arrays,cppcoreguidelines-pro-type-union-access,cppcoreguidelines-pro-type-reinterpret-cast)

}  // namespace matchbook
