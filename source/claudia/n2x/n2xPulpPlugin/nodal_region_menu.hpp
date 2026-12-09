#pragma once

// The context menus of the editor as data: what each entry says, whether it is
// checked, and what choosing it does. Mirrors the source editor's menus
// (parameter menu and general menu). Building one reads state and the
// clipboard and changes nothing, so a test can compare a menu to the source's
// without a window.

#include "nodal_editor_scale.hpp"
#include "nodal_menu_model.hpp"
#include "nodal_region_clipboard.hpp"

#include <optional>
#include <string>
#include <vector>

namespace pulp_importer_native_nodal {

struct NodalMenuContext {
  const NodalRegionState* state = nullptr;
  uint8_t part = 0;
  uint8_t part_count = kNodalRegionPartCount;
  // False for a parameter that is global rather than one per part; such a
  // parameter cannot be linked between parts.
  bool per_part = true;
  NodalClipboardData clipboard;
  // The current GUI scale in percent.
  double scale_percent = kNodalDefaultScalePercent;
  // Whether the editor can copy its current patch to the clipboard, and
  // whether the clipboard holds one patch it could take. The entries are left
  // out while the product has no way to act on them.
  bool can_copy_patch = false;
  bool clipboard_has_patch = false;
  // The parameter's current value on this part, for "Find similar Patches"; none offers no search.
  std::optional<int> current_value;
  // MIDI Learn: whether the editor shows its learn overlays, and whether the
  // parameter has a mapping to clear.
  bool midi_learn_mode = false;
  bool has_midi_mapping = false;
  // Whether the editor has a Settings window ("Settings..." ends the general menu).
  bool has_settings = false;
};

namespace nodal_menu_detail {
inline NodalMenuItem entry(std::string label, NodalMenuAction action, bool checked = false) {
  NodalMenuItem item;
  item.label = std::move(label);
  item.action = std::move(action);
  item.checked = checked;
  return item;
}
inline NodalMenuAction action(NodalMenuAction::Kind kind, uint8_t part = 0, std::size_t region = 0,
                              std::string parameter = {}) {
  NodalMenuAction a;
  a.kind = kind;
  a.part = part;
  a.region = region;
  a.parameter = std::move(parameter);
  return a;
}
inline NodalMenuItem submenu(std::string label, NodalMenuModel children) {
  NodalMenuItem item;
  item.label = std::move(label);
  item.children = std::move(children);
  return item;
}
}  // namespace nodal_menu_detail

// The menu of a right-click on a parameter's control.
inline NodalMenuModel nodal_parameter_menu(const NodalMenuContext& context,
                                           std::string_view parameter) {
  using namespace nodal_menu_detail;
  using Kind = NodalMenuAction::Kind;
  NodalMenuModel menu;
  const auto* description = nodal_parameter_description(parameter);
  if (!description || !context.state) return menu;
  const auto& state = *context.state;
  const auto part = context.part;
  const auto regions = nodal_regions_of_parameter(parameter);

  if (!regions.empty()) {
    for (const auto region : regions) {
      const auto locked = state.is_region_locked(part, region);
      menu.push_back(entry(std::string(locked ? "Unlock" : "Lock") + " region '" +
                               std::string(kNodalRegions[region].name) + "'",
                           action(locked ? Kind::UnlockRegion : Kind::LockRegion, part, region)));
    }
    menu.push_back(NodalMenuItem::make_separator());
    for (const auto region : regions)
      menu.push_back(entry("Copy region '" + std::string(kNodalRegions[region].name) + "'",
                           action(Kind::CopyRegion, part, region)));
  }

  const auto& clipboard = context.clipboard;
  if (!clipboard.values_by_region.empty()) {
    if (!regions.empty()) {
      bool separator = false;
      for (const auto region : regions) {
        const auto it = clipboard.values_by_region.find(std::string(kNodalRegions[region].id));
        if (it == clipboard.values_by_region.end()) continue;
        // A region the clipboard does not fully cover is not offered.
        if (it->second.size() < kNodalRegions[region].params.size()) continue;
        if (!separator) {
          menu.push_back(NodalMenuItem::make_separator());
          separator = true;
        }
        auto paste = action(Kind::PasteValues, part, region);
        paste.values.insert(it->second.begin(), it->second.end());
        menu.push_back(entry("Paste region '" + std::string(kNodalRegions[region].name) + "'",
                             std::move(paste)));
      }
    }
    menu.push_back(NodalMenuItem::make_separator());
    const auto it = clipboard.values.find(std::string(parameter));
    if (it != clipboard.values.end()) {
      const auto text = nodal_parameter_text(parameter, it->second);
      auto paste = action(Kind::PasteValues, part, 0, std::string(parameter));
      paste.values.insert({std::string(parameter), it->second});
      menu.push_back(entry("Paste value '" + std::string(text ? text->second : std::string_view{}) +
                               "' for parameter '" + std::string(description->display) + "'",
                           std::move(paste)));
    }
  }

  if (context.part_count > 1 && context.per_part) {
    NodalMenuModel links;
    for (const auto region : regions) {
      NodalMenuModel parts;
      for (uint8_t p = 0; p < context.part_count; ++p) {
        if (p == part) continue;
        const auto linked = state.is_region_linked(region, part, p);
        NodalMenuAction a;
        if (linked) a = action(Kind::UnlinkRegion, part, region);
        else if (state.is_region_linked(region, p, part)) a = action(Kind::OppositeLinkWarning, part, region);
        else a = action(Kind::LinkRegion, part, region);
        a.other_part = p;
        parts.push_back(entry("Link Part " + std::to_string(p + 1), std::move(a), linked));
      }
      links.push_back(submenu("Region '" + std::string(kNodalRegions[region].name) + "'",
                              std::move(parts)));
    }
    NodalMenuModel parts;
    // The source marks a part as linked when the parameter is linked at all,
    // not only to that part.
    const auto linked = state.parameter_link_state(part, parameter) != NodalRegionState::kLinkNone;
    for (uint8_t p = 0; p < context.part_count; ++p) {
      if (p == part) continue;
      NodalMenuAction a;
      if (linked) a = action(Kind::UnlinkParameter, part, 0, std::string(parameter));
      else if (state.is_parameter_linked(parameter, p, part))
        a = action(Kind::OppositeLinkWarning, part, 0, std::string(parameter));
      else a = action(Kind::LinkParameter, part, 0, std::string(parameter));
      a.other_part = p;
      parts.push_back(entry("Link Part " + std::to_string(p + 1), std::move(a), linked));
    }
    links.push_back(submenu("Parameter '" + std::string(description->display) + "'",
                            std::move(parts)));
    menu.push_back(NodalMenuItem::make_separator());
    menu.push_back(submenu("Parameter Links", std::move(links)));
  }

  // MIDI Learn follows the links, whatever the parameter offers before it.
  menu.push_back(NodalMenuItem::make_separator());
  menu.push_back(entry(context.midi_learn_mode ? "Exit MIDI Learn Mode" : "MIDI Learn Mode",
                       action(Kind::ToggleMidiLearn, part)));
  if (context.has_midi_mapping)
    menu.push_back(entry("Clear MIDI Mapping", action(Kind::ClearMidiMapping, part, 0, std::string(parameter))));

  if (context.current_value) {
    NodalMenuModel offsets;
    const auto text = nodal_parameter_text(parameter, *context.current_value);
    const std::pair<std::string, int> choices[] = {
        {"Exact Match (Value " + std::string(text ? text->second : std::string_view{}) + ")", 0},
        {"-/+ 4", 4}, {"-/+ 12", 12}, {"-/+ 24", 24}};
    for (const auto& [label, spread] : choices) {
      auto a = action(Kind::FindSimilar, part, 0, std::string(parameter));
      a.value = *context.current_value;
      a.offset_min = -spread;
      a.offset_max = spread;
      offsets.push_back(entry(label, std::move(a)));
    }
    menu.push_back(NodalMenuItem::make_separator());
    menu.push_back(submenu("Find similar Patches for parameter " + std::string(description->display),
                           std::move(offsets)));
  }
  return menu;
}

// The menu of a right-click on an empty area of the editor.
inline NodalMenuModel nodal_general_menu(const NodalMenuContext& context) {
  using namespace nodal_menu_detail;
  using Kind = NodalMenuAction::Kind;
  NodalMenuModel menu;
  NodalMenuModel scales;
  for (const int choice : kNodalEditorScaleChoices) {
    auto a = action(Kind::SetScale);
    a.number = choice;
    scales.push_back(entry(std::to_string(choice) + "%", std::move(a),
                           nodal_scale_is_choice(context.scale_percent, choice)));
  }
  menu.push_back(submenu("GUI Scale", std::move(scales)));
  menu.push_back(NodalMenuItem::make_separator());

  if (context.state) {
    NodalMenuModel locks;
    locks.push_back(entry("Unlock All", action(Kind::UnlockAllRegions, context.part)));
    locks.push_back(entry("Lock All", action(Kind::LockAllRegions, context.part)));
    locks.push_back(NodalMenuItem::make_separator());
    for (const auto region : nodal_regions_by_id()) {
      const auto locked = context.state->is_region_locked(context.part, region);
      locks.push_back(entry(std::string(kNodalRegions[region].name),
                            action(locked ? Kind::UnlockRegion : Kind::LockRegion, context.part,
                                   region),
                            locked));
    }
    menu.push_back(submenu("Lock Regions", std::move(locks)));
  }

  if (context.can_copy_patch) {
    menu.push_back(NodalMenuItem::make_separator());
    menu.push_back(entry("Copy current Patch to Clipboard (Cmd+C)", action(Kind::CopyPatch)));
    if (context.clipboard_has_patch)
      menu.push_back(entry("Replace current Patch from Clipboard (Cmd+V)", action(Kind::ReplacePatch)));
  }
  if (context.has_settings) {
    menu.push_back(NodalMenuItem::make_separator());
    menu.push_back(entry("Settings...", action(Kind::ShowSettings)));
  }
  return menu;
}

}  // namespace pulp_importer_native_nodal
