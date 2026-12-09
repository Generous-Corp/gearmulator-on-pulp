#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace pulp_importer_native_nodal {

// An immutable catalog snapshot for one instance's selected part. Only local
// banks belong here; imported files must never acquire overwrite permission.
struct NodalStorePatch {
  uint8_t program = 0;
  bool performance = false;
  std::string name;
  std::vector<uint8_t> identity;
};
struct NodalStoreBank {
  std::filesystem::path path;
  std::string name;
  std::vector<NodalStorePatch> patches;
};
// Browser identity is deliberately separate from Store overwrite permission.
// A file, ROM, or current buffer can be selected even though only a local
// bank entry is eligible for an overwrite command.
enum class NodalStoreSelectionKind : uint8_t {
  Deselected,
  ImportedFile,
  LocalStorage,
  Rom,
  CurrentBuffer,
};
struct NodalStoreSelection {
  std::filesystem::path path;
  NodalStorePatch patch;
  NodalStoreSelectionKind kind = NodalStoreSelectionKind::LocalStorage;
  std::string datasource;
  std::vector<std::string> categories;
  std::vector<std::string> tags;
  bool overwrite_allowed = false;
};
enum class NodalStoreOperation { separator, create_bank, add, overwrite };
struct NodalStoreMenuEntry {
  NodalStoreOperation operation = NodalStoreOperation::separator;
  std::string label;
  bool performance = false;
  uint8_t part = 0;
  std::filesystem::path bank;
  std::optional<NodalStorePatch> expected_patch;
  uint64_t session_generation = 0;
  uint64_t selection_generation = 0;
  struct CapturedParameter final {
    uint16_t id = 0;
    float value = 0.0f;
    uint64_t revision = 0;
  };
  uint64_t capture_generation = 0;
  bool capture_valid = false;
  std::vector<CapturedParameter> captured_parameters;
};

// Mirrors n2x Editor::onBtSave and PatchManager::createSaveMenuEntries.
// The command retains the click-time part and exact identity. Storage must
// revalidate that identity at execution, since an open menu can become stale.
std::vector<NodalStoreMenuEntry> nodal_store_menu(
    const std::vector<NodalStoreBank>& banks,
    const std::optional<NodalStoreSelection>& selected, uint8_t part);

} // namespace pulp_importer_native_nodal
