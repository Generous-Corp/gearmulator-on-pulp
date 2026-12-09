#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

#include "nodal_shared_config.hpp"

namespace pulp_importer_native_nodal {

// The authored document is 2275x1197 design units and the product opens at
// half of that at its 100 % scale. Every editor size is a percentage of that
// opening size, with the integer size truncated from the authored size times
// the scale.
inline constexpr float kNodalAuthoredDocumentWidth = 2275.0f;
inline constexpr float kNodalAuthoredDocumentHeight = 1197.0f;
inline constexpr float kNodalRootScale = 0.5f;
inline constexpr double kNodalDefaultScalePercent = 100.0;

// The editor scales the context menu offers, in percent. A stored scale up to
// kNodalMaxScalePercent is valid even where the menu stops short of it (the
// settings window can choose 400 %).
inline constexpr std::array<int, 11> kNodalEditorScaleChoices{
    50, 65, 75, 85, 100, 125, 150, 175, 200, 250, 300};
inline constexpr double kNodalMinScalePercent = 50.0;
inline constexpr double kNodalMaxScalePercent = 400.0;

struct NodalScaledSize {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  friend bool operator==(const NodalScaledSize&, const NodalScaledSize&) = default;
};

// A stored scale outside the supported range, or one that is not a number,
// means the user never chose one.
[[nodiscard]] inline double nodal_sanitize_scale_percent(double percent) {
  if (!std::isfinite(percent) || percent < kNodalMinScalePercent ||
      percent > kNodalMaxScalePercent)
    return kNodalDefaultScalePercent;
  return percent;
}

[[nodiscard]] inline NodalScaledSize nodal_editor_size_for_scale(double percent) {
  const float skin = static_cast<float>(percent) / 100.0f * kNodalRootScale;
  return {static_cast<std::uint32_t>(kNodalAuthoredDocumentWidth * skin),
          static_cast<std::uint32_t>(kNodalAuthoredDocumentHeight * skin)};
}

// The scale a window of this width stands for.
[[nodiscard]] inline double nodal_scale_percent_for_width(std::uint32_t width) {
  return 100.0 * static_cast<double>(width) /
         (static_cast<double>(kNodalAuthoredDocumentWidth) * kNodalRootScale);
}

[[nodiscard]] inline bool nodal_scale_is_choice(double percent, int choice) {
  return std::llround(percent) == choice;
}

// Where builds before the shared settings file kept the scale (see
// nodal_stored_editor_scale). A per-user preference, never in the synth state.
inline std::filesystem::path nodal_editor_scale_preference_path() {
  if (const char* override_path = std::getenv("PULP_NODAL_EDITOR_SCALE_PATH");
      override_path && *override_path)
    return std::filesystem::path(override_path);
  if (const char* home = std::getenv("HOME"); home && *home)
    return std::filesystem::path(home) /
           "Library/Application Support/Pulp/Native Nodal Proof/editor-scale.v1";
  return {};
}

inline std::optional<double> nodal_read_editor_scale(const std::filesystem::path& path) {
  if (path.empty()) return std::nullopt;
  std::ifstream input(path, std::ios::binary);
  if (!input) return std::nullopt;
  std::string contents((std::istreambuf_iterator<char>(input)),
                       std::istreambuf_iterator<char>());
  constexpr std::string_view kHeader = "pulp.nodal.editor-scale.v1\nscale=";
  if (contents.compare(0, kHeader.size(), kHeader) != 0 || contents.back() != '\n')
    return std::nullopt;
  const std::string value = contents.substr(kHeader.size(),
                                            contents.size() - kHeader.size() - 1);
  if (value.empty()) return std::nullopt;
  char* end = nullptr;
  const double parsed = std::strtod(value.c_str(), &end);
  if (end == nullptr || *end != '\0') return std::nullopt;
  if (!std::isfinite(parsed) || parsed < kNodalMinScalePercent ||
      parsed > kNodalMaxScalePercent)
    return std::nullopt;
  return parsed;
}

inline bool nodal_write_editor_scale(const std::filesystem::path& path, double percent) {
  if (path.empty() || !std::isfinite(percent)) return false;
  std::error_code error;
  if (!path.parent_path().empty())
    std::filesystem::create_directories(path.parent_path(), error);
  if (error) return false;
  const auto temporary = path.string() + ".tmp";
  {
    std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
    if (!output) return false;
    char text[32];
    std::snprintf(text, sizeof text, "%.3f", percent);
    output << "pulp.nodal.editor-scale.v1\nscale=" << text << "\n";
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

// The scale lives in the product's shared settings file under the original's
// key, "scale" (nodal_shared_config.hpp), so the port and the original open at
// the size either chose last. Builds before that kept it in editor-scale.v1;
// its value moves into the shared key once (a marker file beside it records
// that) and the old file is left where it is.
inline void nodal_migrate_editor_scale_once() {
  const auto old_path = nodal_editor_scale_preference_path();
  if (old_path.empty()) return;
  std::error_code error;
  const std::filesystem::path marker = old_path.string() + ".migrated";
  if (!std::filesystem::exists(old_path, error) || std::filesystem::exists(marker, error)) return;
  if (const auto old = nodal_read_editor_scale(old_path))
    if (!nodal_config_set_double("scale", *old)) return;  // try again next time
  std::ofstream(marker, std::ios::binary | std::ios::trunc)
      << "pulp.nodal.editor-scale.v1 moved into " << nodal_shared_config_path().string() << "\n";
}

// The scale the editor opens at: the shared file's, else 100 %.
[[nodiscard]] inline double nodal_stored_editor_scale() {
  nodal_migrate_editor_scale_once();
  return nodal_sanitize_scale_percent(
      nodal_config_get_double("scale").value_or(kNodalDefaultScalePercent));
}

// Remember a scale for the next open, in the shared file.
inline bool nodal_store_editor_scale(double percent) {
  if (!std::isfinite(percent)) return false;
  return nodal_config_set_double("scale", nodal_sanitize_scale_percent(percent));
}

}  // namespace pulp_importer_native_nodal
