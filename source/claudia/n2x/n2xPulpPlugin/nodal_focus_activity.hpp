#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <limits>
#include <optional>
#include <type_traits>

namespace pulp_importer_native_nodal {
enum class NodalFocusOrigin : uint8_t { Unknown, Preset, Derived, Midi, Host, Ui };
struct NodalFocusActivity {
  uint64_t epoch = 0;
  uint16_t parameter = 0;
  uint8_t part = 0xff;
  NodalFocusOrigin origin = NodalFocusOrigin::Unknown;
  int value = 0;
};

// Bounded MPSC, one UI consumer. A producer reserves a sequence then publishes
// its slot. A preempted producer can delay FIFO consumption, never make the UI
// spin. Four CAS attempts maximum; contention/full/exhaustion drops newest.
template <std::size_t Capacity = 256> class NodalFocusQueue {
  static_assert(Capacity > 0 && (Capacity & (Capacity - 1)) == 0);
  static_assert(std::atomic<uint64_t>::is_always_lock_free);
  struct Slot { std::atomic<uint64_t> sequence{0}; NodalFocusActivity activity; };
 public:
  NodalFocusQueue() { for (uint64_t i = 0; i < Capacity; ++i) slots_[i].sequence.store(i); }
  bool push(NodalFocusActivity activity) noexcept {
    auto position = enqueue_.load(std::memory_order_relaxed);
    for (unsigned attempt = 0; attempt < 4; ++attempt) {
      if (position > std::numeric_limits<uint64_t>::max() - Capacity - 1) break;
      auto& slot = slots_[position & (Capacity - 1)];
      const auto sequence = slot.sequence.load(std::memory_order_acquire);
      if (sequence < position) break;
      if (sequence == position && enqueue_.compare_exchange_weak(position, position + 1, std::memory_order_relaxed)) {
        slot.activity = activity;
        slot.sequence.store(position + 1, std::memory_order_release);
        return true;
      }
      position = enqueue_.load(std::memory_order_relaxed);
    }
    dropped_.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  std::optional<NodalFocusActivity> pop() noexcept {
    auto& slot = slots_[dequeue_ & (Capacity - 1)];
    if (slot.sequence.load(std::memory_order_acquire) != dequeue_ + 1) return {};
    const auto activity = slot.activity;
    slot.sequence.store(dequeue_ + Capacity, std::memory_order_release);
    ++dequeue_;
    return activity;
  }
  uint64_t dropped() const noexcept { return dropped_.load(std::memory_order_relaxed); }
 private:
  std::array<Slot, Capacity> slots_{};
  std::atomic<uint64_t> enqueue_{0}, dropped_{0};
  uint64_t dequeue_ = 0;
};

struct NodalFocusTransport {
  NodalFocusQueue<> queue;
  // UI owns session transitions. Odd epochs accept events; even means closed.
  std::atomic<uint64_t> epoch{0};
  uint64_t begin() noexcept {
    const auto current = epoch.load(std::memory_order_relaxed);
    if (current >= std::numeric_limits<uint64_t>::max() - 2) return 0;
    const auto next = (current | 1) + (current & 1 ? 2 : 0);
    epoch.store(next, std::memory_order_release);
    return next;
  }
  void end() noexcept {
    const auto current = epoch.load(std::memory_order_relaxed);
    if (current & 1) epoch.store(current + 1, std::memory_order_release);
  }
  bool publish(uint16_t parameter, int value, uint8_t part, NodalFocusOrigin origin) noexcept {
    const auto current = epoch.load(std::memory_order_acquire);
    if (!(current & 1) || origin == NodalFocusOrigin::Preset || origin == NodalFocusOrigin::Derived) return false;
    return queue.push({current, parameter, part, origin, value});
  }
};

class NodalFocusPriority {
 public:
  enum class Decision { Ignore, Restart, Select };
  Decision accept(NodalFocusOrigin origin, uint16_t parameter) noexcept {
    if (origin == NodalFocusOrigin::Preset || origin == NodalFocusOrigin::Derived) return Decision::Ignore;
    const int incoming = origin == NodalFocusOrigin::Ui ? 3 :
        (origin == NodalFocusOrigin::Host || origin == NodalFocusOrigin::Midi ? 2 : 1);
    if (incoming < priority_) return Decision::Ignore;
    if (incoming != 3 && incoming == priority_ && parameter != parameter_) return Decision::Restart;
    priority_ = incoming; parameter_ = parameter;
    return Decision::Select;
  }
  void clear() noexcept { priority_ = 0; parameter_ = 0; }
 private:
  int priority_ = 0;
  uint16_t parameter_ = 0;
};
} // namespace pulp_importer_native_nodal
