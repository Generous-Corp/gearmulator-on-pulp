#pragma once

// A skin `combo` whose choices a page supplies (the Settings pages' preset,
// channel, part and mode combos), rather than a parameter or a MIDI port. The
// page sets the options and the selection; the combo element shows them in its
// usual popup and, on a choice, updates its text and dispatches a `change`
// event carrying `value` (the chosen index) to the page.

#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/StringUtilities.h>

#include <string>
#include <vector>

namespace pulp_importer_native_nodal {

inline void nodal_rml_page_combo_text(Rml::Element& combo, const std::string& text) {
  for (int i = 0; i < combo.GetNumChildren(); ++i)
    if (auto* child = combo.GetChild(i); child->GetTagName() == "combotext")
      child->SetInnerRML(Rml::StringUtilities::EncodeRml(text));
}

inline std::vector<std::string> nodal_rml_page_combo_options(const Rml::Element& combo) {
  std::vector<std::string> options;
  const auto text = combo.GetAttribute<Rml::String>("data-pulp-options", "");
  std::size_t start = 0;
  while (start <= text.size() && !text.empty()) {
    const auto end = text.find('\n', start);
    options.push_back(text.substr(start, end == std::string::npos ? std::string::npos : end - start));
    if (end == std::string::npos) break;
    start = end + 1;
  }
  return options;
}

// Fills `combo` with `options` and shows `selected` (no event).
inline void nodal_rml_page_combo_set(Rml::Element* combo, const std::vector<std::string>& options,
                                     int selected) {
  if (!combo) return;
  std::string joined;
  for (std::size_t i = 0; i < options.size(); ++i) joined += (i ? "\n" : "") + options[i];
  combo->SetAttribute("data-pulp-options", joined);
  combo->SetAttribute("data-pulp-selected", selected);
  if (selected >= 0 && static_cast<std::size_t>(selected) < options.size())
    nodal_rml_page_combo_text(*combo, options[static_cast<std::size_t>(selected)]);
}

inline int nodal_rml_page_combo_selected(const Rml::Element* combo) {
  return combo ? combo->GetAttribute<int>("data-pulp-selected", -1) : -1;
}

// The user chose `index` in the popup.
inline void nodal_rml_page_combo_select(Rml::Element& combo, int index) {
  const auto options = nodal_rml_page_combo_options(combo);
  if (index < 0 || static_cast<std::size_t>(index) >= options.size()) return;
  combo.SetAttribute("data-pulp-selected", index);
  nodal_rml_page_combo_text(combo, options[static_cast<std::size_t>(index)]);
  Rml::Dictionary parameters;
  parameters["value"] = index;
  combo.DispatchEvent(Rml::EventId::Change, parameters);
}

}  // namespace pulp_importer_native_nodal
