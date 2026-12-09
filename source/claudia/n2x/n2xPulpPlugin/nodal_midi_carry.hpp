#pragma once

// Short MIDI of an audio block the worker bridge had to drop, held for the
// next block it submits, so a note-off in a dropped block cannot leave a
// note hanging. Fixed capacity, no allocation (audio thread only).
//
// Events keep their order. When the carry is full, an event that releases
// voices (note-off, note-on with velocity 0, all-notes-off CC 123,
// all-sound-off CC 120) displaces the newest event that does not; any
// other event is dropped. Every lost event is counted.

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace pulp_importer_native_nodal {

struct NodalCarriedMidi {
  uint8_t status = 0, data1 = 0, data2 = 0;
  uint8_t origin = 0;  // the caller's source tag (host / physical)
};

template <std::size_t Capacity>
class NodalMidiCarry final {
public:
  static bool releases_voices(const NodalCarriedMidi& event) noexcept {
    const auto kind = event.status & 0xf0;
    if (kind == 0x80) return true;
    if (kind == 0x90 && event.data2 == 0) return true;
    return kind == 0xb0 && (event.data1 == 123 || event.data1 == 120);
  }

  void push(const NodalCarriedMidi& event) noexcept {
    if (count_ < Capacity) {
      events_[count_++] = event;
      return;
    }
    ++dropped_;
    if (!releases_voices(event)) return;
    for (std::size_t i = count_; i-- > 0;) {
      if (releases_voices(events_[i])) continue;
      for (std::size_t k = i; k + 1 < count_; ++k) events_[k] = events_[k + 1];
      events_[count_ - 1] = event;
      return;
    }
    // Every carried event already releases voices: the new one is lost.
  }

  std::span<const NodalCarriedMidi> events() const noexcept { return {events_.data(), count_}; }
  void clear() noexcept { count_ = 0; }
  uint64_t dropped() const noexcept { return dropped_; }

private:
  std::array<NodalCarriedMidi, Capacity> events_{};
  std::size_t count_ = 0;
  uint64_t dropped_ = 0;
};

}  // namespace pulp_importer_native_nodal
