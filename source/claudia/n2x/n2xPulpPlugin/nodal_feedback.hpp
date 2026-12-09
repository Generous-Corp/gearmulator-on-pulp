#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace pulp_importer_native_nodal {

// Latest-admitted feedback identity per logical field. This deliberately has
// no StateStore dependency: the processor owns the opaque baselines while
// this small RT-safe object owns bounded supersession policy.
template <std::size_t UiCount, std::size_t PerformanceCount>
class NodalFeedbackWatermarks final {
 public:
  void reset() noexcept {
    ui_.fill(0);
    performance_.fill(0);
    slot_active_.fill(0);
    ring_mod_ = master_volume_ = selector_ = 0;
  }

  void admit(std::uint64_t sequence, std::uint8_t part, std::uint8_t domains = 0x1f) noexcept {
    if (sequence == 0 || part >= 4) return;
    if (domains & 1) for (std::size_t i = 0; i < UiCount; ++i) ui_[part * UiCount + i] = sequence;
    if (domains & 2) performance_.fill(sequence);
    if (domains & 4) slot_active_.fill(sequence);
    if (domains & 8) ring_mod_ = sequence;
    if (domains & 16) master_volume_ = sequence;
    if (domains & 32) selector_ = sequence;
  }
  void admit_all_parts(std::uint64_t sequence, std::uint8_t domains = 1) noexcept {
    for (std::uint8_t part = 0; part < 4; ++part) admit(sequence, part, domains);
  }
  void admit_selector(std::uint64_t sequence) noexcept { selector_ = sequence; }

  bool ui_current(std::uint8_t part, std::size_t index,
                  std::uint64_t sequence) const noexcept {
    return part < 4 && index < UiCount && sequence != 0 &&
           ui_[part * UiCount + index] == sequence;
  }
  bool performance_current(std::size_t index, std::uint64_t sequence) const noexcept {
    return index < PerformanceCount && sequence != 0 && performance_[index] == sequence;
  }
  bool slot_current(std::size_t index, std::uint64_t sequence) const noexcept {
    return index < slot_active_.size() && sequence != 0 && slot_active_[index] == sequence;
  }
  bool ring_current(std::uint64_t sequence) const noexcept { return sequence != 0 && ring_mod_ == sequence; }
  bool master_current(std::uint64_t sequence) const noexcept { return sequence != 0 && master_volume_ == sequence; }
  bool selector_current(std::uint64_t sequence) const noexcept { return sequence != 0 && selector_ == sequence; }

 private:
  std::array<std::uint64_t, 4 * UiCount> ui_{};
  std::array<std::uint64_t, PerformanceCount> performance_{};
  std::array<std::uint64_t, 4> slot_active_{};
  std::uint64_t ring_mod_ = 0;
  std::uint64_t master_volume_ = 0;
  std::uint64_t selector_ = 0;
};

}  // namespace pulp_importer_native_nodal
