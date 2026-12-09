#pragma once

#include "nodal_rml_host_access.hpp"
#include <optional>
#include <string_view>

namespace pulp_importer_native_nodal {

inline bool nodal_rml_channel_lamp(std::string_view id) {
  return id.size() == 16 && id.starts_with("PerfMidiChannel") &&
         id.back() >= 'A' && id.back() <= 'D';
}

struct NodalRmlButtonFeedback {
  bool checked;
  // Only channel lamps override skin opacity, matching upstream PartLed.
  std::optional<float> opacity;
};

// These source controls are wired in product C++, without param attributes.
// Projection reads authoritative state only and never invokes an action.
inline std::optional<NodalRmlButtonFeedback> nodal_rml_special_button_feedback(
    const NodalRmlHostAccess& access, std::string_view id) {
  if (id.size() == 15 && id.starts_with("PerfSlotActive") &&
      id.back() >= 'A' && id.back() <= 'D')
    return NodalRmlButtonFeedback{access.rml_selected_part() == id.back() - 'A', {}};
  if (nodal_rml_channel_lamp(id)) {
    const auto value = access.rml_read_parameter(id);
    if (!value) return {};
    return NodalRmlButtonFeedback{*value >= 0 && *value <= 15,
                                 *value > 0 && *value <= 15 ? 0.5f : 1.0f};
  }
  if (id == "ArpEnabled") {
    const auto value = access.rml_read_parameter("Lfo2Dest");
    if (!value) return {};
    return NodalRmlButtonFeedback{*value != 3 && *value != 4 && *value != 7, {}};
  }
  if (id == "ArpHold") return NodalRmlButtonFeedback{access.rml_arp_hold_lit(), {}};
  if (id == "Program") return NodalRmlButtonFeedback{access.rml_program_mode(), {}};
  if (id == "Performance") return NodalRmlButtonFeedback{!access.rml_program_mode(), {}};
  // Page selectors are source buttons without a parameter binding. Mirror
  // their checked state from the importer-owned page selection so the active
  // tab uses the same dark sprite as the original framework editor.
  if (id == "button_1_main") return NodalRmlButtonFeedback{access.rml_page() == 0, {}};
  if (id == "button_2_browser") return NodalRmlButtonFeedback{access.rml_page() == 1, {}};
  if (id == "button_3_perf") return NodalRmlButtonFeedback{access.rml_page() == 2, {}};
  if (id == "VMMAP") return NodalRmlButtonFeedback{access.rml_vm_map_mode(), {}};
  return {};
}

}  // namespace pulp_importer_native_nodal
