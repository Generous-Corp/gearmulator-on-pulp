#pragma once

#include "n2xLib/n2xmiditypes.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>

namespace pulp_importer_native_nodal {

inline std::array<uint8_t, 7> nodal_emulator_button_sysex(n2x::SysexByte command) {
  return {0xf0, n2x::IdClavia, n2x::DefaultDeviceId, n2x::IdN2X,
          command, 0, 0xf7};
}

inline std::optional<uint8_t> nodal_arp_hold_feedback(std::span<const uint8_t> bytes) {
  if (bytes.size() != 7 || bytes[0] != 0xf0 ||
      bytes[n2x::IdxClavia] != n2x::IdClavia ||
      bytes[n2x::IdxDevice] != n2x::DefaultDeviceId ||
      bytes[n2x::IdxN2x] != n2x::IdN2X ||
      bytes[n2x::IdxMsgType] != n2x::EmuArpHoldState || bytes[6] != 0xf7)
    return std::nullopt;
  return bytes[n2x::IdxMsgSpec];
}

inline bool nodal_arp_hold_for_part(uint8_t mask, uint8_t part) {
  return part < 4 && (mask & static_cast<uint8_t>(1u << part)) != 0;
}

} // namespace pulp_importer_native_nodal
