#pragma once

#include "nodal_physical_sysex.hpp"
#include <pulp/midi/device.hpp>
#include <memory>

namespace pulp_importer_native_nodal {

// Lifecycle thread only, before input.open(). Backends may legally implement
// this callback setter as a no-op; registration alone proves no device support.
inline bool bind_physical_sysex_input(pulp::midi::MidiInput& input,
                                     const std::shared_ptr<NodalPhysicalSysex>& mailbox,
                                     uint64_t connection) {
  if (!mailbox || connection == 0) return false;
  input.set_sysex_callback([mailbox, connection](const std::vector<uint8_t>& bytes,
                                                double timestamp) {
    mailbox->receive(connection, bytes, timestamp);
  });
  return true;
}

}  // namespace pulp_importer_native_nodal
