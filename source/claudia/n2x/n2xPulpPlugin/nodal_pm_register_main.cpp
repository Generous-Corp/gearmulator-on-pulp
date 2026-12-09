// nodal_pm_register_folder <presets folder> [--data-folder <patchmanager dir>] [--midi-bank <n>]
//
// Adds a preset folder to the NodalRed2x patch database the way the browser's
// "Add folder..." does, through the database code. Without --data-folder the
// database is the one the plug-in uses (TUS_DATA_FOLDER, else the user's
// Documents). Prints one line: "registered|present <patches> <data folder>".

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>

#include "nodal_pm_register.hpp"

int main(int argc, char** argv) {
  std::string presets, data_folder;
  std::optional<uint32_t> midi_bank;
  for (int i = 1; i < argc; ++i) {
    if (std::strcmp(argv[i], "--data-folder") == 0 && i + 1 < argc) data_folder = argv[++i];
    else if (std::strcmp(argv[i], "--midi-bank") == 0 && i + 1 < argc) midi_bank = static_cast<uint32_t>(std::strtoul(argv[++i], nullptr, 10));
    else if (presets.empty()) presets = argv[i];
    else presets.clear(), i = argc;
  }
  if (presets.empty()) {
    std::fprintf(stderr, "usage: %s <presets folder> [--data-folder <patchmanager dir>] [--midi-bank <n>]\n", argv[0]);
    return 2;
  }
  if (data_folder.empty()) data_folder = pulp_importer_native_nodal::nodal_pm_data_folder();
  const auto r = pulp_importer_native_nodal::nodal_pm_register_folder(data_folder, presets, midi_bank);
  if (!r.ok) {
    std::fprintf(stderr, "nodal_pm_register_folder: %s\n", r.error.c_str());
    return 1;
  }
  std::printf("%s %zu %s\n", r.added ? "registered" : "present", r.patches, data_folder.c_str());
  return 0;
}
