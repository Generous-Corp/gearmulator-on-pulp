#pragma once

// The original's MIDI Settings panic buttons (SettingsMidi):
//   "All Notes Off"            - CC 123 on all 16 channels, at once;
//   "Note Off for every note"  - note off (velocity 64) for all 128 notes on
//                                all 16 channels, note n at n x 256 samples,
//                                so 16 events every 256 samples.
// Requests come from the UI thread; the audio thread drains them into the
// block's editor MIDI with exact in-block offsets. Lock- and allocation-free.

#include <atomic>
#include <cstdint>

namespace pulp_importer_native_nodal {

struct NodalPanicEvent {
  uint8_t status = 0, data1 = 0, data2 = 0;
  uint32_t offset = 0;  // samples into the block
};

class NodalPanicScheduler final {
public:
  static constexpr uint32_t kNoteSpacing = 256;
  static constexpr uint32_t kChannels = 16;
  static constexpr uint32_t kNotes = 128;

  // UI thread.
  void request_all_notes_off() noexcept { all_notes_off_.fetch_add(1, std::memory_order_release); }
  void request_note_off_every_note() noexcept { every_note_.fetch_add(1, std::memory_order_release); }

  // Audio thread, once per block of `frames` samples. Calls emit(event) for
  // each event in this block, in time order. A note-off sweep in progress
  // restarts if requested again.
  template <typename Emit>
  void drain(uint32_t frames, Emit&& emit) noexcept {
    const auto all = all_notes_off_.load(std::memory_order_acquire);
    if (all != seen_all_) {
      seen_all_ = all;
      for (uint8_t channel = 0; channel < kChannels; ++channel)
        emit(NodalPanicEvent{static_cast<uint8_t>(0xB0 | channel), 123, 0, 0});
    }
    const auto every = every_note_.load(std::memory_order_acquire);
    if (every != seen_every_) {
      seen_every_ = every;
      sweep_active_ = true;
      sweep_position_ = 0;
    }
    if (!sweep_active_) return;
    // Notes whose time n * spacing falls in [position, position + frames).
    const uint64_t begin = sweep_position_;
    const uint64_t end = begin + frames;
    for (uint64_t note = (begin + kNoteSpacing - 1) / kNoteSpacing; note < kNotes; ++note) {
      const uint64_t time = note * kNoteSpacing;
      if (time >= end) break;
      for (uint8_t channel = 0; channel < kChannels; ++channel)
        emit(NodalPanicEvent{static_cast<uint8_t>(0x80 | channel), static_cast<uint8_t>(note), 64,
                             static_cast<uint32_t>(time - begin)});
    }
    sweep_position_ = end;
    if (sweep_position_ > uint64_t(kNotes - 1) * kNoteSpacing) sweep_active_ = false;
  }

  bool sweep_active() const noexcept { return sweep_active_; }

  // Upper bound of events one block can carry, for reserving capacity.
  static constexpr uint32_t max_events_per_block(uint32_t frames) noexcept {
    return kChannels + kChannels * ((frames + kNoteSpacing - 1) / kNoteSpacing + 1);
  }

private:
  std::atomic<uint32_t> all_notes_off_{0}, every_note_{0};
  uint32_t seen_all_ = 0, seen_every_ = 0;  // audio thread
  bool sweep_active_ = false;
  uint64_t sweep_position_ = 0;
};

}  // namespace pulp_importer_native_nodal
