#pragma once
#include "nodal_multi_state.hpp"
#include <span>
#include <vector>
namespace pulp_importer_native_nodal {
// Validate the complete serialized product state before giving it to the
// permissive upstream splitter (which otherwise silently ignores bad tails).
inline bool nodal_valid_lifecycle_state(std::span<const uint8_t> bytes) {
  if (bytes.size() < n2x::g_multiDumpSize) return false;
  const auto size = bytes[n2x::g_multiDumpSize-1] == 0xf7
      ? n2x::g_multiDumpSize : n2x::g_multiDumpWithNameSize;
  if (bytes.size() < size || bytes[size-1] != 0xf7) return false;
  n2x::State::MultiDump reference{};
  n2x::State::createDefaultMulti(reference);
  for (std::size_t i=0; i<n2x::g_sysexHeaderSize; ++i)
    if (bytes[i] != reference[i]) return false;
  for (std::size_t i=n2x::g_sysexHeaderSize; i<n2x::g_sysexHeaderSize+n2x::g_multiDataSize; ++i)
    if (bytes[i] > 15) return false;
  for (std::size_t offset=size; offset<bytes.size(); offset+=9) {
    if (bytes.size()-offset < 9) return false;
    const auto packet = bytes.subspan(offset,9);
    const auto expected = n2x::State::createKnobSysex(static_cast<n2x::KnobType>(packet[5]),
                                                   static_cast<uint8_t>((packet[6]<<4)|packet[7]));
    if (packet[6]>15 || packet[7]>15 || !std::equal(packet.begin(),packet.end(),expected.begin())) return false;
  }
  return true;
}
} // namespace pulp_importer_native_nodal
