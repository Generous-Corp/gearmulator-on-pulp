#pragma once

// The MIDI Learn presets the Settings page lists, creates and deletes: one
// `<name>.json` per preset in the learn folder (nodal_learn_folder()), the
// same files the original reads and writes. `__default.json` holds the
// mappings in force between sessions and is not a preset.

#include "nodal_midi_learn_runtime.hpp"

#include <algorithm>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

namespace pulp_importer_native_nodal {

inline constexpr const char* kNodalLearnDefaultPresetName = "__default";

inline std::filesystem::path nodal_learn_preset_file(const std::string& name,
                                                     const std::filesystem::path& folder = nodal_learn_folder()) {
  return folder / (name + ".json");
}

// Preset names, sorted, without the default.
inline std::vector<std::string> nodal_learn_preset_names(const std::filesystem::path& folder = nodal_learn_folder()) {
  std::vector<std::string> names;
  std::error_code ec;
  for (const auto& entry : std::filesystem::directory_iterator(folder, ec)) {
    if (!entry.is_regular_file(ec) || entry.path().extension() != ".json") continue;
    auto name = entry.path().stem().string();
    if (name != kNodalLearnDefaultPresetName) names.push_back(std::move(name));
  }
  std::sort(names.begin(), names.end());
  return names;
}

// A name a user can give: not empty, not the default's, and usable as a file name.
inline bool nodal_learn_preset_name_valid(const std::string& name) {
  if (name.empty() || name == kNodalLearnDefaultPresetName || name == "." || name == "..") return false;
  return name.find_first_of("/\\:") == std::string::npos;
}

inline bool nodal_learn_preset_exists(const std::string& name,
                                      const std::filesystem::path& folder = nodal_learn_folder()) {
  std::error_code ec;
  return std::filesystem::is_regular_file(nodal_learn_preset_file(name, folder), ec);
}

inline bool nodal_learn_delete_preset(const std::string& name,
                                      const std::filesystem::path& folder = nodal_learn_folder()) {
  if (!nodal_learn_preset_exists(name, folder)) return false;
  std::error_code ec;
  return std::filesystem::remove(nodal_learn_preset_file(name, folder), ec) && !ec;
}

// Mappings only: two presets with different names and the same mappings are the same.
inline bool nodal_learn_same_mappings(const NodalLearnPreset& a, const NodalLearnPreset& b) {
  return a.mappings == b.mappings;
}

}  // namespace pulp_importer_native_nodal
