#pragma once

// The NodalRed2x patch database outside the editor: where it lives, and adding
// a preset folder to it through the database code (never by editing its files).

#include <cstdint>
#include <optional>
#include <string>

namespace pulp_importer_native_nodal {

// <TUS_DATA_FOLDER or the user's Documents>/The Usual Suspects/NodalRed2x/patchmanager/,
// the folder the original plug-in uses, ending in a separator.
std::string nodal_pm_data_folder();

struct NodalPmRegisterResult {
  bool ok = false;
  bool added = false;          // false when the folder was already a data source
  std::size_t patches = 0;     // patches the database loaded from the folder
  std::string error;
};

// Adds `presets` (an existing folder) as a manually added Folder data source of
// the database in `data_folder` and waits until the database has loaded and
// saved it. Registering a folder that is already a data source changes nothing.
// With `midi_bank` set, also assigns that MIDI bank number (bank select MSB*128+LSB) to
// the folder, as the browser does when a data source is dropped on MIDI Banks: program
// changes of that bank then load the folder's patches.
NodalPmRegisterResult nodal_pm_register_folder(const std::string& data_folder, const std::string& presets,
                                               std::optional<uint32_t> midi_bank = std::nullopt);

}  // namespace pulp_importer_native_nodal
