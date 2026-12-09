#pragma once

#include "nodal_performance_manifest.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <string>
#include <string_view>

namespace pulp_importer_native_nodal {

// Upstream wires these two custom controls in n2xOutputMode.cpp rather than
// authoring param attributes. Reuse the native processor's split-nibble routes.
// Unknown IDs (including MIDI ports and the read-only ROM selector) stay unbound.
inline std::string nodal_rml_combo_binding(std::string_view parameter, std::string_view id) {
  if (!parameter.empty()) return std::string(parameter);
  if (id == "PerfOutModeAB") return "perf_output_mode_ab";
  if (id == "PerfOutModeCD") return "perf_output_mode_cd";
  return {};
}

// Convert the camel-case parameter names used by the source RML document to
// the stable ids in the generated Performance manifest.  The aliases retain
// the spelling used by older Usual Suspects documents (Morf, EnvTrigger, and
// NoteNumber) without making those source quirks part of the manifest.
inline std::string nodal_rml_performance_id(std::string_view parameter) {
  if (parameter == "perf_output_mode_ab" || parameter == "perf_output_mode_cd")
    return std::string(parameter);
  if (!parameter.starts_with("Perf") || parameter.size() == 4) return {};
  std::string id = "perf_";
  for (std::size_t i = 4; i < parameter.size(); ++i) {
    const auto c = parameter[i];
    if (std::isupper(static_cast<unsigned char>(c)) && i != 4) id.push_back('_');
    id.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
  }
  const auto morf = id.find("_morf_");
  if (morf != std::string::npos) id.replace(morf + 1, 4, "morph");
  const auto env = id.find("_env_trigger_");
  if (env != std::string::npos) id.replace(env, 13, "_trigger_");
  const auto note_number = id.find("_note_number_");
  if (note_number != std::string::npos) id.replace(note_number, 13, "_note_");
  if (id == "perf_out_mode_a_b") return "perf_output_mode_ab";
  if (id == "perf_out_mode_c_d") return "perf_output_mode_cd";
  return id;
}

inline std::string nodal_rml_combo_text(std::string_view parameter, int value) {
  const auto id = nodal_rml_performance_id(parameter);
  if (id.empty()) return {};
  const auto it = std::find_if(
      kNodalPerformanceManifest.begin(), kNodalPerformanceManifest.end(),
      [&id](const auto& spec) { return id == spec.id; });
  if (it == kNodalPerformanceManifest.end() || value < it->min_value ||
      value > it->max_value)
    return {};

  if (it->options[0] != '\0') {
    std::string_view options = it->options;
    for (int index = 0; index <= value; ++index) {
      const auto separator = options.find('|');
      if (index == value)
        return std::string(options.substr(0, separator));
      if (separator == std::string_view::npos) return {};
      options.remove_prefix(separator + 1);
    }
  }

  const auto id_view = std::string_view(it->id);
  if (id_view.find("midi_channel") != std::string_view::npos)
    return value == 16 ? "Off" : std::to_string(value + 1);

  if (id_view == "perf_split_point" ||
      id_view.find("_note_") != std::string_view::npos) {
    constexpr std::array<std::string_view, 12> names{
        "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    // Both are MIDI note numbers named with middle C = C3 (note 60), so the
    // trigger-note minimum 23 reads "B-1" and the split point's 0 reads "C-2".
    const int octave = -2 + value / 12;
    return std::string(names[static_cast<std::size_t>(value % 12)]) +
           std::to_string(octave);
  }

  return std::to_string(value);
}

}  // namespace pulp_importer_native_nodal
