#pragma once
#include <array>
#include <atomic>
#include <cstddef>
#include <type_traits>

namespace pulp_importer_native_nodal {

template <typename Snapshot, std::size_t Capacity>
class NodalFeedbackQueue final {
  // Power-of-two indexing remains correct when unsigned counters wrap.
  static_assert(Capacity > 0 && (Capacity & (Capacity - 1)) == 0);
  static_assert(std::atomic<std::size_t>::is_always_lock_free);
  static_assert(std::is_nothrow_copy_assignable_v<Snapshot>);
 public:
  bool try_push(const Snapshot& value) noexcept {
    const auto head = head_.load(std::memory_order_relaxed);
    const auto tail = tail_.load(std::memory_order_acquire);
    if (head - tail >= Capacity) return false;
    slots_[head % Capacity] = value;
    head_.store(head + 1, std::memory_order_release);
    return true;
  }
  bool try_pop(Snapshot& value) noexcept {
    const auto tail = tail_.load(std::memory_order_relaxed);
    if (tail == head_.load(std::memory_order_acquire)) return false;
    value = slots_[tail % Capacity];
    tail_.store(tail + 1, std::memory_order_release);
    return true;
  }
  // Only call while both producer and consumer are quiescent.
  void reset() noexcept {
    const auto head = head_.load(std::memory_order_relaxed);
    tail_.store(head, std::memory_order_release);
  }
 private:
  std::array<Snapshot, Capacity> slots_{};
  std::atomic<std::size_t> head_{0};
  std::atomic<std::size_t> tail_{0};
};
}
