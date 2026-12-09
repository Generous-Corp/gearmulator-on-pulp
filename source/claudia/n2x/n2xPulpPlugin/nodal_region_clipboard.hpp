#pragma once

// The clipboard text for a region: the JSON the source plugin writes for
// "Copy region" and reads for "Paste region" and "Paste value". Raw MIDI
// dumps are read as well, because the source plugin falls back to them. The
// text itself is the patch manager's (pulp_patchmanager_ui/clipboard_text.h):
// one writer and one reader for patches and regions.

#include "nodal_param_regions.hpp"

#include "clipboard_text.h"

#include <cctype>
#include <cstdlib>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace pulp_importer_native_nodal {

struct NodalClipboardData {
  using Values = std::map<std::string, int>;

  std::string plugin;
  std::string region;
  Values values;
  // Per region, the clipboard's values for the parameters that region holds.
  std::map<std::string, Values> values_by_region;
  std::vector<uint8_t> sysex;

  bool empty() const { return sysex.empty() && values.empty(); }
};

// The bytes from the first F0 to the last F7 of a text of hex pairs; empty
// when the text is not one. The patch manager's reader, as the original reads.
inline std::vector<uint8_t> nodal_sysex_from_text(std::string_view text) {
  return pulpPatchManagerUi::sysexFromHexText(text);
}

// Hex pairs in lower case, one space apart, on one line: how the source writes
// a dump into its clipboard text.
inline std::string nodal_sysex_to_text(const std::vector<uint8_t>& bytes) {
  return pulpPatchManagerUi::sysexToHexText(bytes);
}

// The JSON for the named parameters of one part's single dump, as integers (the
// original's own clipboard, CRLF line ends). The original lists them in the
// iteration order of its region's std::unordered_map, which it fills with the
// region's parameters in the description's order (ParameterDescriptions); the
// same map, filled the same way, gives the same order with the same libc++.
inline std::string nodal_clipboard_text(const n2x::State::SingleDump& single,
                                        std::size_t region) {
  std::unordered_map<std::string, int> in_original_order;
  for (const auto name : kNodalRegions[region].params)
    if (const auto value = nodal_read_param(single, name)) in_original_order.insert({std::string(name), *value});
  std::vector<std::pair<std::string, int>> parameters(in_original_order.begin(), in_original_order.end());
  return pulpPatchManagerUi::clipboardText(kNodalClipboardPlugin, kNodalClipboardVersion, kNodalClipboardVersionNumber,
                                           kNodalRegions[region].id, parameters, {});
}

// The JSON for a patch's dump (Copy current Patch to Clipboard).
inline std::string nodal_patch_clipboard_text(const std::vector<uint8_t>& sysex) {
  return pulpPatchManagerUi::clipboardText(kNodalClipboardPlugin, kNodalClipboardVersion, kNodalClipboardVersionNumber,
                                           {}, {}, sysex);
}

inline NodalClipboardData nodal_clipboard_parse(std::string_view text) {
  // parameters this build does not know are skipped, not an error
  const auto content = pulpPatchManagerUi::parseClipboardText(
      kNodalClipboardPlugin, text, [](const std::string& name) { return nodal_parameter_description(name) != nullptr; },
      kNodalClipboardMinimumVersionNumber);
  NodalClipboardData data;
  data.plugin = content.plugin;
  data.region = content.region;
  data.sysex = content.sysex;
  for (const auto& [name, value] : content.parameters) data.values.insert({name, value});
  for (const auto& [name, value] : data.values)
    for (const auto region : nodal_regions_of_parameter(name))
      data.values_by_region[std::string(kNodalRegions[region].id)].insert({name, value});
  return data;
}

}  // namespace pulp_importer_native_nodal
