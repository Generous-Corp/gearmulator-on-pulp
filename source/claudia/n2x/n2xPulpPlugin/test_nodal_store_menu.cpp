#include "nodal_store_menu.hpp"
#include "nodal_store_selection.hpp"

#include <cstdio>
#include <cstdlib>

using namespace pulp_importer_native_nodal;
namespace {
void require(bool condition, const char* message) {
  if (condition) return;
  std::fprintf(stderr, "FAIL: %s\n", message);
  std::exit(1);
}
bool has_overwrite(const std::vector<NodalStoreMenuEntry>& menu) {
  for (const auto& entry : menu)
    if (entry.operation == NodalStoreOperation::overwrite) return true;
  return false;
}
}
int main() {
  const auto empty = nodal_store_menu({}, {}, 2);
  require(empty.size() == 3 &&
      empty[0].label == "Create new user bank and add Program" &&
      empty[1].operation == NodalStoreOperation::separator &&
      empty[2].label == "Create new user bank and add Performance",
      "empty catalog offers both original snapshot kinds");
  const NodalStorePatch patch{99, false, "Selected", {1, 2, 3}};
  const std::vector<NodalStoreBank> banks{
      {"LocalStorage/One.syx", "One", {patch}},
      {"LocalStorage/Two.syx", "Two", {}}};
  NodalStoreSelection selected{banks[0].path, patch};
  selected.overwrite_allowed = true;
  auto menu = nodal_store_menu(banks, selected, 3);
  require(menu.size() == 9 && menu[0].operation == NodalStoreOperation::overwrite &&
      menu[5].operation == NodalStoreOperation::overwrite,
      "exact local key permits overwrite in both groups");
  require(menu[0].label == "Overwrite 'Selected' in user bank 'One' with Program" &&
      menu[5].label == "Overwrite 'Selected' in user bank 'One' with Performance",
      "source labels and group order");
  for (const auto& entry : menu) {
    if (entry.operation == NodalStoreOperation::separator) continue;
    require(entry.part == 3, "command captures selected part D");
  }
  selected.patch.identity[0] = 9;
  require(!has_overwrite(nodal_store_menu(banks, selected, 0)), "stale content denied");
  selected.patch = patch;
  selected.patch.program = 98;
  require(!has_overwrite(nodal_store_menu(banks, selected, 0)), "wrong program denied");
  selected.patch = patch;
  selected.path = "Imported/One.syx";
  require(!has_overwrite(nodal_store_menu(banks, selected, 0)), "imported source denied");
  selected.path = banks[0].path;
  selected.kind = NodalStoreSelectionKind::ImportedFile;
  selected.overwrite_allowed = true;
  require(!has_overwrite(nodal_store_menu(banks, selected, 0)),
      "imported kind denied even with local path and permission");
  selected.kind = NodalStoreSelectionKind::Deselected;
  selected.path = banks[0].path;
  selected.overwrite_allowed = true;
  require(!has_overwrite(nodal_store_menu(banks, selected, 0)), "deselected source denied");
  require(menu[0].expected_patch->identity == patch.identity,
      "open menu retains identity after selection changes");
  require(nodal_store_menu(banks, {}, 0).size() == 5,
      "unselected local banks offer add for both kinds");
  require(nodal_store_menu(banks, {}, 4).empty(), "invalid part denied");
  NodalStoreSelectionState selection;
  const auto pending = selection.capture(0);
  selection.set(0, NodalStoreSelection{banks[1].path, patch});
  require(!selection.set_if_generation(0, pending.generation,
              NodalStoreSelection{banks[0].path, patch}),
          "late save cannot replace newer browser selection");
  require(selection.get(0)->path == banks[1].path, "newer selection preserved");
  const auto second_part = selection.capture(1);
  require(selection.set_if_generation(1, second_part.generation,
              NodalStoreSelection{banks[0].path, patch}), "independent part selection");
  const auto before_restore = selection.capture(1);
  selection.clear();
  require(!selection.set_if_generation(1, before_restore.generation,
              NodalStoreSelection{banks[0].path, patch}), "restore invalidates pending selection");
  std::puts("native Nodal Store menu: PASS");
}
