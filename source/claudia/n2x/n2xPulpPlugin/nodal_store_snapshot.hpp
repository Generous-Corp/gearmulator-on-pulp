#pragma once

#include "nodal_preset_catalog.hpp"
#include <optional>
#include <span>

namespace pulp_importer_native_nodal {

// Device global state may append emulator controls after the performance dump.
// Save only a validated preset message, using the captured part for Program.
inline std::optional<std::vector<uint8_t>> nodal_store_snapshot(
    std::span<const uint8_t> device_state, bool performance, uint8_t part) {
  if (part >= 4 || device_state.size() < n2x::g_multiDumpSize) return {};
  std::vector<uint8_t> bytes(device_state.begin(),
                            device_state.begin() + n2x::g_multiDumpSize);
  if (!nodal_valid_preset_dump(bytes) || !n2x::State::isMultiDump(bytes)) return {};
  if (performance) return bytes;
  n2x::State::MultiDump multi{};
  std::copy(bytes.begin(), bytes.end(), multi.begin());
  n2x::State::SingleDump single{};
  n2x::State::createDefaultSingle(single, 0, n2x::SingleDumpBankA);
  n2x::State::extractSingleFromMulti(single, multi, part);
  bytes.assign(single.begin(), single.begin() + n2x::g_singleDumpSize);
  if (!nodal_valid_preset_dump(bytes)) return {};
  return bytes;
}

} // namespace pulp_importer_native_nodal
