#pragma once

#include <array>
#include <atomic>
#include <limits>
#include <cstddef>
#include <cstdint>

namespace nodal::admission {

// Audio-thread state for idempotent, bounded action delivery. Repeated bits are
// intentionally coalesced; the native UI exposes these as momentary actions.
struct ActionMask final {
  void collect(uint32_t bits, uint8_t part = 0, bool program_mode = true) noexcept {
    for (std::size_t bit = 0; bit < destination_part.size(); ++bit)
      if ((bits & (uint32_t{1} << bit)) != 0 &&
          (pending & (uint32_t{1} << bit)) == 0) {
        destination_part[bit] = part;
        destination_program_mode[bit] = program_mode;
      }
    pending |= bits;
  }

  void settle(uint32_t admitted) noexcept { pending &= ~admitted; }

  uint32_t pending = 0;
  std::array<uint8_t, 32> destination_part{};
  std::array<bool, 32> destination_program_mode{};
};

inline uint32_t admitted_actions(
    uint32_t pending, const std::array<std::size_t, 32>& control_indices,
    std::size_t admitted_controls) noexcept {
  uint32_t admitted = 0;
  for (std::size_t bit = 0; bit < control_indices.size(); ++bit) {
    if ((pending & (uint32_t{1} << bit)) != 0 &&
        control_indices[bit] < admitted_controls)
      admitted |= uint32_t{1} << bit;
  }
  return admitted;
}

// Browser requests are latest-wins because the source UI publishes one atomic
// request token. The cursor advances only after the complete patch vector has
// been admitted into a worker slot.
struct PatchCursor final {
  bool stage(uint64_t request, uint8_t part = 0,
             bool program_mode = true) noexcept {
    if (request != 0 && request != committed && request != staged) {
      staged = request;
      staged_part = part;
      staged_program_mode = program_mode;
    }
    return request != 0 && request != committed;
  }

  void commit(uint64_t request) noexcept {
    if (request != 0) {
      committed = request;
      staged = 0;
    }
  }

  void invalidate(uint64_t request) noexcept {
    committed = request;
    staged = 0;
  }

  uint64_t committed = 0;
  uint64_t staged = 0;
  uint8_t staged_part = 0;
  bool staged_program_mode = true;
};

// One callback transaction. The UI mailbox is exchanged only at begin();
// settlement never touches it, so a later producer write survives this block.
class Transaction final {
public:
  static constexpr uint32_t hold = 1u << 0;
  static constexpr uint32_t previous = 1u << 3;
  static constexpr uint32_t next = 1u << 4;
  static constexpr uint32_t panic = 1u << 8;
  static constexpr uint32_t arrows = previous | next;

  void begin(std::atomic<uint32_t>& mailbox, uint64_t request, uint8_t part,
             bool arrow_program_mode, bool request_program_mode) noexcept {
    const auto incoming = mailbox.exchange(0, std::memory_order_acq_rel);
    actions.collect(incoming & (hold | panic | arrows), part, arrow_program_mode);
    patch.stage(request, part, request_program_mode);
    control_indices_.fill(std::numeric_limits<std::size_t>::max());
  }

  void control_index(std::size_t bit, std::size_t index) noexcept {
    if (bit < control_indices_.size()) control_indices_[bit] = index;
  }

  void settle(bool submitted, std::size_t admitted_controls) noexcept {
    if (!submitted) return;
    // The bridge copies the entire patch vector on successful slot admission.
    actions.settle((actions.pending & arrows) |
                   admitted_actions(actions.pending, control_indices_, admitted_controls));
    if (patch.staged != 0) patch.commit(patch.staged);
  }

  // Called only while processing is suspended at a lifecycle boundary.
  void reset(std::atomic<uint32_t>& mailbox, uint64_t request) noexcept {
    actions = {};
    patch.invalidate(request);
    control_indices_.fill(std::numeric_limits<std::size_t>::max());
    (void)mailbox.exchange(0, std::memory_order_acq_rel);
  }

  ActionMask actions;
  PatchCursor patch;

private:
  std::array<std::size_t, 32> control_indices_{};
};

}  // namespace nodal::admission
