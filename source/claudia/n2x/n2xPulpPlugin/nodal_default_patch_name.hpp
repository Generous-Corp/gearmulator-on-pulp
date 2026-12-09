#pragma once

#include <array>
#include <cstdint>
#include <string>

namespace pulp_importer_native_nodal {

// Name the LCD shows for a part whose patch carries no name in its dump and
// that was not activated from the browser. Same text as the source patch
// manager's default (n2xPatchManager.cpp getPatchName): singles read
// "<bank>.<program, 2 digits>", performances "<bank>.<letter><digit>", where
// the edit buffer's bank is 'e' and stored banks count from '0'.
inline std::string nodal_default_patch_name(bool single, bool edit_buffer,
                                            std::uint8_t bank_index,
                                            std::uint8_t program) {
  constexpr std::array<char, 10> performance_prefix{'A', 'B', 'C', 'D', 'E',
                                                    'F', 'G', 'H', 'J', 'L'};
  const char bank = edit_buffer ? 'e' : static_cast<char>('0' + bank_index);
  std::string name;
  name.push_back(bank);
  name.push_back('.');
  if (single) {
    name.push_back(static_cast<char>('0' + (program / 10) % 10));
    name.push_back(static_cast<char>('0' + program % 10));
  } else {
    name.push_back(performance_prefix[(program / 10) % performance_prefix.size()]);
    name.push_back(static_cast<char>('0' + program % 10));
  }
  return name;
}

}  // namespace pulp_importer_native_nodal
