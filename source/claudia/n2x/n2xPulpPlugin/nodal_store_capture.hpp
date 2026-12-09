#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <cstddef>
#include <limits>
#include <optional>
#include <pulp/state/store.hpp>

namespace pulp_importer_native_nodal {

struct NodalStoreEventRevision {
  uint16_t id = 0;
  float value = 0;
  uint64_t revision = 0;
  // Single/performance events are admitted in full. MIDI controls share a
  // bounded slot with host input and must retain their admission index.
  std::size_t control_index = std::numeric_limits<std::size_t>::max();
  std::optional<pulp::state::ParameterFeedbackBaseline> baseline;
  uint8_t domain = 4;
  bool admitted(std::size_t control_count) const noexcept {
    return control_index == std::numeric_limits<std::size_t>::max() ||
           control_index < control_count;
  }
};

// StateStore has one global generation but no per-parameter revision. This
// small RT-safe ledger lets Store capture distinguish external edits from the
// processor's own recall snapshots.
class NodalStoreRevisionLedger final {
public:
  static constexpr std::size_t kSlots = 256;

  void mark(uint16_t id) noexcept {
    if (id < kSlots && suppressed_ != this) {
      revisions_[id].fetch_add(1, std::memory_order_acq_rel);
      // One clock across all slots orders an edit against other user actions
      // (a patch recall records the clock when it is requested).
      marked_at_[id].store(clock_.fetch_add(1, std::memory_order_acq_rel) + 1,
                           std::memory_order_release);
    }
  }
  // The edit clock: advanced by every mark().
  uint64_t clock() const noexcept { return clock_.load(std::memory_order_acquire); }
  // Advance the clock for an edit that has no ledger slot of its own (a host
  // write to a host-surface parameter) and return its time.
  uint64_t tick() noexcept { return clock_.fetch_add(1, std::memory_order_acq_rel) + 1; }
  // Date `id`'s latest edit at `time`: an edit that reached this slot later
  // than the user made it (a host write copied into the editor parameter on
  // the audio thread) keeps the time of the original write.
  void date(uint16_t id, uint64_t time) noexcept {
    if (id < kSlots && time != 0) marked_at_[id].store(time, std::memory_order_release);
  }
  // The clock value of the latest mark() of `id` (0 before any).
  uint64_t marked_at(uint16_t id) const noexcept {
    return id < kSlots ? marked_at_[id].load(std::memory_order_acquire) : 0;
  }
  void observe(uint16_t id, float value) noexcept {
    if (id < kSlots) observed_[id].store(value, std::memory_order_release);
  }
  float observed(uint16_t id) const noexcept {
    return id < kSlots ? observed_[id].load(std::memory_order_acquire) : 0.0f;
  }
  uint64_t revision(uint16_t id) const noexcept {
    return id < kSlots ? revisions_[id].load(std::memory_order_acquire) : 0;
  }
  uint64_t acknowledged(uint16_t id) const noexcept {
    return id < kSlots ? acknowledged_[id].load(std::memory_order_acquire) : 0;
  }
  void seed(uint16_t id, float value = 0.0f, uint64_t revision = 1) noexcept {
    if (id < kSlots) {
      revisions_[id].store(revision, std::memory_order_release);
      acknowledged_[id].store(revision, std::memory_order_release);
      observed_[id].store(value, std::memory_order_release);
    }
  }
  void acknowledge(uint16_t id, uint64_t revision) noexcept {
    if (id >= kSlots) return;
    auto current = acknowledged_[id].load(std::memory_order_relaxed);
    // Also used by the audio thread after an internal recall publication.
    // Bounded attempts: failing to advance retains an edit for retry.
    for (unsigned attempt = 0; attempt < 4 && current < revision; ++attempt)
      if (acknowledged_[id].compare_exchange_strong(current, revision,
              std::memory_order_release, std::memory_order_relaxed)) break;
  }
  struct InternalUpdate final {
    explicit InternalUpdate(const NodalStoreRevisionLedger& ledger) noexcept
        : previous(suppressed_) { suppressed_ = &ledger; }
    ~InternalUpdate() { suppressed_ = previous; }
    const NodalStoreRevisionLedger* previous;
  };

private:
  inline static thread_local const NodalStoreRevisionLedger* suppressed_ = nullptr;
  std::array<std::atomic<uint64_t>, kSlots> revisions_{};
  std::array<std::atomic<uint64_t>, kSlots> acknowledged_{};
  std::array<std::atomic<float>, kSlots> observed_{};
  std::array<std::atomic<uint64_t>, kSlots> marked_at_{};
  std::atomic<uint64_t> clock_{0};
};

} // namespace pulp_importer_native_nodal
