#include "nodal_store_menu.hpp"

namespace pulp_importer_native_nodal {

std::vector<NodalStoreMenuEntry> nodal_store_menu(
    const std::vector<NodalStoreBank>& banks,
    const std::optional<NodalStoreSelection>& selected, uint8_t part) {
  if (part >= 4) return {};
  const NodalStoreBank* selected_bank = nullptr;
  const NodalStorePatch* selected_patch = nullptr;
  if (selected && selected->kind == NodalStoreSelectionKind::LocalStorage &&
      selected->overwrite_allowed && !selected->patch.identity.empty()) {
    for (const auto& bank : banks) {
      if (bank.path != selected->path) continue;
      for (const auto& patch : bank.patches) {
        if (patch.program == selected->patch.program &&
            patch.performance == selected->patch.performance &&
            patch.identity == selected->patch.identity) {
          selected_bank = &bank;
          selected_patch = &patch;
          break;
        }
      }
      if (selected_patch) break;
    }
  }
  std::vector<NodalStoreMenuEntry> entries;
  for (const bool performance : {false, true}) {
    const std::string kind = performance ? "Performance" : "Program";
    if (performance) entries.push_back({});
    // Original offers both snapshot kinds for an exact selected local key.
    // The storage adapter decides whether replacing changes the dump kind.
    if (selected_patch) {
      entries.push_back({NodalStoreOperation::overwrite,
          "Overwrite '" + selected_patch->name + "' in user bank '" +
              selected_bank->name + "' with " + kind,
          performance, part, selected_bank->path, *selected_patch});
      entries.push_back({});
    }
    if (banks.empty()) {
      entries.push_back({NodalStoreOperation::create_bank,
          "Create new user bank and add " + kind, performance, part, {}, {}});
    } else {
      for (const auto& bank : banks)
        entries.push_back({NodalStoreOperation::add,
            "Add " + kind + " to user bank '" + bank.name + "'",
            performance, part, bank.path, {}});
    }
  }
  return entries;
}

} // namespace pulp_importer_native_nodal
