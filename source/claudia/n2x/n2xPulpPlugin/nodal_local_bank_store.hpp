#pragma once

#include "nodal_preset_catalog.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace pulp_importer_native_nodal {

// LocalStorage is deliberately separate from imported File datasources.  This
// small contract mirrors the PatchManager operations without depending on its
// Framework database: one bank file contains a sequence of validated N2X dumps.
enum class NodalLocalBankStatus : uint8_t {
  ok,
  added,
  replaced,
  duplicate,
  not_found,
  invalid,
  malformed_bank,
  io_error,
};

struct NodalLocalBankEntry {
  std::vector<uint8_t> sysex;
  bool performance = false;
  uint8_t program = 0;
};

struct NodalLocalBank {
  std::filesystem::path path;
  std::vector<NodalLocalBankEntry> entries;
};

// PatchKey identity is source + program + content hash.  The bank path is the
// source identity; `sysex` is retained so this framework-free seam can use the same
// payload hashing/equality rules without exposing an MD5 dependency publicly.
struct NodalLocalPatchIdentity {
  bool performance = false;
  uint8_t program = 0;
  std::vector<uint8_t> sysex;
};

struct NodalLocalBankResult {
  NodalLocalBankStatus status = NodalLocalBankStatus::io_error;
  NodalLocalBank bank;
};

NodalLocalBankResult nodal_read_local_bank(const std::filesystem::path& path);

// Add uses the incoming dump's message-spec as the duplicate identity, then
// assigns the next PatchManager program number. Replace requires an exact
// source-local identity and preserves the selected entry's bank/program header.
NodalLocalBankResult nodal_add_local_patch(const std::filesystem::path& path,
                                           std::vector<uint8_t> sysex,
                                           bool performance);
NodalLocalBankResult nodal_replace_local_patch(const std::filesystem::path& path,
                                               const NodalLocalPatchIdentity& identity,
                                               std::vector<uint8_t> sysex,
                                               bool performance);

// Testable normalization used by both mutation paths. It changes only the
// protocol header; the serialized N2X payload and footer remain untouched.
bool nodal_set_local_patch_location(std::vector<uint8_t>& sysex,
                                    bool performance, uint8_t program);

} // namespace pulp_importer_native_nodal
