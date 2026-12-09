#pragma once

// A context menu as data: what each entry says, whether it is checked, and
// what choosing it does. Light enough for the view to hold and pass on.

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace pulp_importer_native_nodal {

struct NodalMenuAction {
  enum class Kind : uint8_t {
    None,
    LockRegion, UnlockRegion, LockAllRegions, UnlockAllRegions,
    CopyRegion, PasteValues,
    LinkRegion, UnlinkRegion, LinkParameter, UnlinkParameter,
    OppositeLinkWarning,
    SetScale, CopyPatch, ReplacePatch, FindSimilar,
    ToggleMidiLearn, ClearMidiMapping,
    ShowSettings
  };
  Kind kind = Kind::None;
  uint8_t part = 0;
  uint8_t other_part = 0;
  std::size_t region = 0;
  std::string parameter;
  std::map<std::string, int> values;
  int number = 0;
  // FindSimilar: the parameter's value and the offsets below and above it that still match.
  int value = 0, offset_min = 0, offset_max = 0;
};

struct NodalMenuItem {
  std::string label;
  NodalMenuAction action;
  bool checked = false;
  bool enabled = true;
  bool separator = false;
  std::vector<NodalMenuItem> children;

  static NodalMenuItem make_separator() {
    NodalMenuItem item;
    item.separator = true;
    return item;
  }
  bool is_submenu() const { return !children.empty(); }
};

using NodalMenuModel = std::vector<NodalMenuItem>;

}  // namespace pulp_importer_native_nodal
