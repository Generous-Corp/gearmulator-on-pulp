#pragma once

#include "nodal_rml_host_access.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace pulp_importer_native_nodal {

// Single-producer/audio to single-consumer/UI queue. The producer never
// allocates or waits; a full queue drops the newest event and records it for
// diagnostics. Lifecycle reset is only valid while both producer and consumer
// are quiesced. The CAS in pop() protects against an accidental stale
// consumer moving the cursor backwards, but it cannot retract an event whose
// pop linearized before reset().
template <std::size_t Capacity = 128>
class NodalRmlMidiNoteQueue final {
  static_assert(Capacity > 0);
  static_assert(std::atomic<std::uint64_t>::is_always_lock_free,
                "MIDI queue counters must be lock-free on the target");

 public:
  bool push(const NodalRmlMidiNote& note) noexcept {
    const auto head = head_.load(std::memory_order_relaxed);
    const auto tail = tail_.load(std::memory_order_acquire);
    if (head - tail >= Capacity) {
      dropped_.fetch_add(1, std::memory_order_relaxed);
      return false;
    }
    ring_[head % Capacity] = note;
    head_.store(head + 1, std::memory_order_release);
    return true;
  }

  std::optional<NodalRmlMidiNote> pop() noexcept {
    auto tail = tail_.load(std::memory_order_relaxed);
    for (;;) {
      if (tail == head_.load(std::memory_order_acquire)) return std::nullopt;
      const auto note = ring_[tail % Capacity];
      // If reset() accidentally overlaps a pop that has not claimed a slot,
      // the stale consumer loses this CAS instead of moving tail backwards
      // into the old lifecycle. Callers must still quiesce the consumer
      // before reset() so a pop that already won cannot leak across lifecycles.
      if (tail_.compare_exchange_weak(tail, tail + 1,
                                      std::memory_order_acq_rel,
                                      std::memory_order_relaxed))
        return note;
    }
  }

  std::uint64_t dropped_count() const noexcept {
    return dropped_.load(std::memory_order_relaxed);
  }

  void reset() noexcept {
    const auto head = head_.load(std::memory_order_acquire);
    tail_.store(head, std::memory_order_release);
    dropped_.store(0, std::memory_order_relaxed);
  }

 private:
  std::array<NodalRmlMidiNote, Capacity> ring_{};
  std::atomic<std::uint64_t> head_{0};
  std::atomic<std::uint64_t> tail_{0};
  std::atomic<std::uint64_t> dropped_{0};
};

}  // namespace pulp_importer_native_nodal
