#pragma once

#include <filesystem>
#include <fstream>
#include <optional>
#include <cstdlib>
#include <string>

namespace pulp_importer_native_nodal {

// The PatchManager keeps its list/grid choice in the user's configuration,
// separately from synth state. Keep the same boundary in the native browser:
// this preference is per-user UI state and must never enter a DAW preset.
inline std::filesystem::path nodal_browser_layout_preference_path() {
  if (const char* override_path = std::getenv("PULP_NODAL_BROWSER_LAYOUT_PATH");
      override_path && *override_path)
    return std::filesystem::path(override_path);
  if (const char* home = std::getenv("HOME"); home && *home)
    return std::filesystem::path(home) /
           "Library/Application Support/Pulp/Native Nodal Proof/browser-layout.v1";
  return {};
}

inline std::optional<bool> nodal_read_browser_grid_mode(
    const std::filesystem::path& path) {
  if (path.empty()) return std::nullopt;
  std::ifstream input(path, std::ios::binary);
  if (!input) return std::nullopt;
  std::string contents((std::istreambuf_iterator<char>(input)),
                       std::istreambuf_iterator<char>());
  if (contents == "pulp.nodal.browser-layout.v1\nmode=grid\n") return true;
  if (contents == "pulp.nodal.browser-layout.v1\nmode=list\n") return false;
  return std::nullopt;
}

inline bool nodal_write_browser_grid_mode(const std::filesystem::path& path,
                                          bool grid_mode) {
  if (path.empty()) return false;
  std::error_code error;
  if (!path.parent_path().empty())
    std::filesystem::create_directories(path.parent_path(), error);
  if (error) return false;

  const auto temporary = path.string() + ".tmp";
  {
    std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
    if (!output) return false;
    output << "pulp.nodal.browser-layout.v1\nmode="
           << (grid_mode ? "grid" : "list") << "\n";
    output.flush();
    if (!output) {
      output.close();
      std::filesystem::remove(temporary, error);
      return false;
    }
  }
  std::filesystem::rename(temporary, path, error);
  if (error) {
    std::filesystem::remove(temporary, error);
    return false;
  }
  return true;
}

}  // namespace pulp_importer_native_nodal
