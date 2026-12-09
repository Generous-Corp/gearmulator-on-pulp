#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace pulp_importer_native_nodal {

// The original Nodal editor exposes RomSelector as a disabled combo: it adds
// the one valid image returned by n2x::RomLoader::findROM(), selects item zero,
// and disables pointer events. Keep the same display contract in the native
// editor. The firmware remains an external user-owned input.
inline std::string nodal_rom_selector_text(std::uint8_t status,
                                           std::string_view resolved_name) {
  if (status == 1) return "<Invalid ROM>";
  if (status != 2 || resolved_name.empty()) return "<No ROM found>";
  return std::string(resolved_name);
}

inline constexpr bool kNodalRomSelectorInteractive = false;

} // namespace pulp_importer_native_nodal
