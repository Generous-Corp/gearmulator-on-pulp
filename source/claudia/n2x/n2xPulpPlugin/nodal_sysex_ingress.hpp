#pragma once

#include "nodal_physical_sysex.hpp"
#include "synthLib/midiTypes.h"

namespace pulp_importer_native_nodal {

// Audio-side fixed copy; only the device worker materializes an SMidiEvent.
// Host and Physical are distinct even when they share one bounded slot array.
struct NodalSysexIngress {
  std::array<uint8_t, NodalPhysicalSysex::kMaxBytes> bytes{};
  uint16_t size = 0;
  uint32_t offset = 0;
  synthLib::MidiEventSource source = synthLib::MidiEventSource::Host;

  bool copy_host(std::span<const uint8_t> payload, uint32_t sample_offset) noexcept {
    if (payload.empty() || payload.size() > bytes.size()) return false;
    std::copy(payload.begin(), payload.end(), bytes.begin());
    size = static_cast<uint16_t>(payload.size());
    offset = sample_offset;
    source = synthLib::MidiEventSource::Host;
    return true;
  }

  bool copy_physical(NodalPhysicalSysex::PacketView packet) noexcept {
    if (packet.origin != NodalPhysicalSysex::Origin::Physical ||
        packet.bytes.empty() || packet.bytes.size() > bytes.size()) return false;
    std::copy(packet.bytes.begin(), packet.bytes.end(), bytes.begin());
    size = static_cast<uint16_t>(packet.bytes.size());
    offset = 0; // Physical timestamps currently schedule at the next block.
    source = synthLib::MidiEventSource::Physical;
    return true;
  }

  synthLib::SMidiEvent materialize() const {
    synthLib::SMidiEvent event;
    event.source = source;
    event.offset = offset;
    event.sysex.assign(bytes.begin(), bytes.begin() + size);
    return event;
  }
};

}  // namespace pulp_importer_native_nodal
