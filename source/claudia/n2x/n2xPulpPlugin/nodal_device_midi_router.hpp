#pragma once

// The seam between the emulator worker and a router for the MIDI the device is
// about to get (the patch manager's program-change routing, as jucePluginLib's
// Processor runs ProgramChangeRouter over every incoming event). The worker
// calls it once per block, on its own thread, never on the audio callback.

#include <cstddef>
#include <cstdint>
#include <vector>

#include "synthLib/midiTypes.h"

namespace pulp_importer_native_nodal {

class NodalDeviceMidiRouter {
 public:
  virtual ~NodalDeviceMidiRouter() = default;

  // `events` is the block's device-bound MIDI in order. Only the events for
  // which `routed(index)` is true came from the host or a MIDI input; the
  // others are the editor's own and pass unchanged. Rewrites `events`: held
  // events leave, events released from an earlier hold come first, and a
  // routed program change becomes what the device needs to load its patch.
  // Returns a bit per part (0-3) that got a patch that way.
  template <typename Routed>
  uint8_t route(std::vector<synthLib::SMidiEvent>& events, Routed&& routed) {
    flags_.assign(events.size(), 0);
    for (std::size_t i = 0; i < events.size(); ++i) flags_[i] = routed(i) ? 1 : 0;
    return route_events(events, flags_);
  }

 protected:
  virtual uint8_t route_events(std::vector<synthLib::SMidiEvent>& events,
                               const std::vector<uint8_t>& routed) = 0;

 private:
  std::vector<uint8_t> flags_;
};

}  // namespace pulp_importer_native_nodal
