#pragma once

#include "nodal_browser_limits.hpp"
#include "n2xLib/n2xstate.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace pulp_importer_native_nodal {

// Match the source product/content installer location in real DAW processes,
// which do not inherit development PULP_NODAL_PRESET_DIR overrides. Preserve
// the old proof library only when no canonical library has been installed.
inline std::filesystem::path nodal_resolve_preset_directory(
    std::string_view override_directory, const std::filesystem::path& home,
    const std::filesystem::path& tus_data_root = {}) {
  if (!override_directory.empty()) return std::filesystem::path(override_directory);
  const auto canonical = (tus_data_root.empty() ? home / "Documents" : tus_data_root) /
                          "The Usual Suspects/NodalRed2x/presets";
  std::error_code error;
  if (std::filesystem::is_directory(canonical, error)) return canonical;
  const auto legacy = home / "Library/Application Support/Pulp/Native Nodal Proof/Presets";
  if (std::filesystem::is_directory(legacy, error)) return legacy;
  return canonical;
}

inline constexpr uint32_t kNodalPatchRequestProgramModeBit = uint32_t{1} << 31;

inline constexpr uint64_t nodal_encode_patch_request(uint64_t sequence,
                                                     uint32_t row,
                                                     bool program_mode) {
  return (sequence << 32) |
         (row & ~kNodalPatchRequestProgramModeBit) |
         (program_mode ? kNodalPatchRequestProgramModeBit : 0u);
}

inline constexpr uint32_t nodal_decode_patch_row(uint64_t request) {
  return static_cast<uint32_t>(request) & ~kNodalPatchRequestProgramModeBit;
}

inline constexpr bool nodal_decode_patch_program_mode(uint64_t request) {
  return (static_cast<uint32_t>(request) & kNodalPatchRequestProgramModeBit) != 0;
}

// The firmware ROM is not a preset bank: Gearmulator's Nodal PatchManager
// deliberately returns false from loadRomData. Presets are validated N2X
// SysEx dumps in a user/import directory, kept separate from firmware.
struct NodalPreset {
  enum class SourceKind : uint8_t { ImportedFile, LocalStorage };
  std::filesystem::path path;
  std::string name;
  std::string source;
  // Stable relative datasource path used to reconstruct the Browser tree.
  // `source` remains the display leaf for compatibility with existing state.
  std::string source_path;
  std::vector<std::string> tags;
  // PatchManager exposes Categories separately from Tags in its info panel.
  // Keep a stable category label for native Browser parity.
  std::vector<std::string> categories;
  std::vector<uint8_t> sysex;
  bool performance = false;
  // Imported files and LocalStorage banks have different Store permissions.
  // Keep this explicit instead of inferring it from the display source name.
  SourceKind source_kind = SourceKind::ImportedFile;
  std::filesystem::path local_bank_path;
};

// A Program and a Performance may legitimately share an index in one local
// bank. Keep the dump kind in the Browser refresh identity.
inline bool nodal_preset_matches_local_entry(const NodalPreset& preset,
                                             const std::filesystem::path& bank_path,
                                             uint8_t program,
                                             bool performance) {
  return preset.local_bank_path == bank_path && preset.performance == performance &&
         preset.sysex.size() > n2x::IdxMsgSpec &&
         preset.sysex[n2x::IdxMsgSpec] == program;
}

inline std::string nodal_lower(std::string_view text) {
  std::string result(text);
  std::transform(result.begin(), result.end(), result.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  return result;
}

inline bool nodal_valid_preset_dump(const std::vector<uint8_t>& bytes) {
  if (bytes.empty()) return false;
  const bool single = n2x::State::isSingleDump(bytes);
  const bool multi = n2x::State::isMultiDump(bytes);
  if (!single && !multi) return false;
  if (bytes.front() != 0xf0 || bytes[n2x::IdxClavia] != n2x::IdClavia ||
      bytes[n2x::IdxN2x] != n2x::IdN2X || bytes.back() != 0xf7 ||
      bytes[n2x::IdxDevice] > 15 ||
      bytes[n2x::IdxMsgSpec] > n2x::g_programsPerBank) return false;
  const auto bank = bytes[n2x::IdxMsgType];
  return single ? bank <= n2x::SingleDumpBankD
                : bank >= n2x::MultiDumpBankEditBuffer &&
                      bank <= n2x::MultiDumpBankA;
}

inline NodalPreset nodal_make_preset(std::vector<uint8_t> bytes,
                                     const std::filesystem::path& path,
                                     std::string source) {
  NodalPreset preset;
  if (!nodal_valid_preset_dump(bytes)) return preset;
  preset.performance = n2x::State::isMultiDump(bytes);
  preset.name = n2x::State::extractPatchName(bytes);
  while (!preset.name.empty() && preset.name.back() == ' ') preset.name.pop_back();
  if (preset.name.empty()) preset.name = path.stem().string();
  preset.path = path;
  preset.source = std::move(source);
  preset.source_path = preset.source;
  preset.categories.push_back(preset.performance ? "Performance" : "Program");
  preset.tags.push_back(preset.performance ? "Performance" : "Program");
  if (!preset.performance) {
    const auto packed = n2x::State::getSingleParam(bytes, n2x::Sync, 0);
    if (packed & 1) preset.tags.push_back("Sync");
    if (packed & 2) preset.tags.push_back("RingMod");
    if (packed & 16) preset.tags.push_back("Distortion");
    if (n2x::State::getSingleParam(bytes, n2x::Unison, 0)) preset.tags.push_back("Unison");
    const auto voice = n2x::State::getSingleParam(bytes, n2x::VoiceMode, 0);
    preset.tags.push_back(voice == 2 ? "Poly" : voice == 1 ? "Legato" : "Mono");
  }
  preset.sysex = std::move(bytes);
  return preset;
}

// Gearmulator's PatchManager delegates file parsing to MidiToSysex.  A bank
// file is therefore not necessarily one dump: users commonly export several
// F0..F7 messages in one .syx, or a standard MIDI file containing SysEx
// events. Keep the importer independent of the framework-side helper while
// retaining the same framing rules (reject a frame when a status byte appears
// before its terminating F7).
inline void nodal_split_sysex(std::vector<std::vector<uint8_t>>& output,
                              const std::vector<uint8_t>& input,
                              bool midi_file) {
  if (!midi_file) {
    for (std::size_t i = 0; i < input.size(); ++i) {
      if (input[i] != 0xf0) continue;
      for (std::size_t j = i + 1; j < input.size(); ++j) {
        if (input[j] == 0xf7) {
          output.emplace_back(input.begin() + static_cast<std::ptrdiff_t>(i),
                              input.begin() + static_cast<std::ptrdiff_t>(j + 1));
          i = j;
          break;
        }
        if (input[j] & 0x80) {
          i = j == 0 ? j : j - 1;
          break;
        }
      }
    }
    return;
  }

  // MIDI SysEx events store a variable length payload after F0 and may omit
  // the terminating F7 in the event body. Mirror MidiToSysex's permissive
  // handling, which also accepts exports with an unencoded length.
  for (std::size_t i = 0; i < input.size(); ++i) {
    if (input[i] != 0xf0 || i + 1 >= input.size()) continue;
    std::size_t cursor = i + 1;
    uint32_t length = 0;
    unsigned groups = 0;
    while (cursor < input.size() && groups < 5) {
      const auto byte = input[cursor++];
      length = (length << 7) | (byte & 0x7f);
      ++groups;
      if ((byte & 0x80) == 0) break;
    }
    if (groups == 0 || length == 0 || (groups > 1 && length < 128)) {
      cursor = i + 1;
    }
    if (cursor >= input.size()) continue;
    for (std::size_t j = cursor; j < input.size(); ++j) {
      if (input[j] <= 0xf0) continue;
      std::vector<uint8_t> message;
      message.reserve(j - cursor + 2);
      message.push_back(0xf0);
      message.insert(message.end(), input.begin() + static_cast<std::ptrdiff_t>(cursor),
                     input.begin() + static_cast<std::ptrdiff_t>(j));
      message.push_back(0xf7);
      output.emplace_back(std::move(message));
      i = j;
      break;
    }
  }
}

inline std::vector<std::vector<uint8_t>> nodal_extract_sysex_messages(
    const std::vector<uint8_t>& bytes) {
  std::vector<std::vector<uint8_t>> messages;
  const bool midi_file = bytes.size() >= 4 && bytes[0] == 'M' && bytes[1] == 'T' &&
                         bytes[2] == 'h' && bytes[3] == 'd' && bytes.back() != 0xf7;
  nodal_split_sysex(messages, bytes, midi_file);
  return messages;
}

// LocalStorage is emitted by Pulp as a raw concatenation of complete dumps.
// Unlike imported files, it must be consumed completely before an overwrite;
// accepting a valid prefix would silently discard a corrupt trailing patch.
inline std::vector<std::vector<uint8_t>> nodal_extract_local_bank_messages(
    const std::vector<uint8_t>& bytes) {
  std::vector<std::vector<uint8_t>> messages;
  if (bytes.empty()) return messages;
  std::size_t cursor = 0;
  while (cursor < bytes.size()) {
    if (bytes[cursor] != 0xf0) return {};
    const auto end = std::find(bytes.begin() + static_cast<std::ptrdiff_t>(cursor + 1),
                               bytes.end(), uint8_t{0xf7});
    if (end == bytes.end()) return {};
    const auto end_index = static_cast<std::size_t>(end - bytes.begin());
    for (std::size_t i = cursor + 1; i < end_index; ++i)
      if (bytes[i] & 0x80u) return {};
    messages.emplace_back(bytes.begin() + static_cast<std::ptrdiff_t>(cursor),
                          bytes.begin() + static_cast<std::ptrdiff_t>(end_index + 1));
    cursor = end_index + 1;
  }
  return messages;
}

inline bool nodal_apply_preset_to_multi(n2x::State::MultiDump& multi,
                                        const std::vector<uint8_t>& preset,
                                        uint8_t part) {
  if (part >= 4 || !nodal_valid_preset_dump(preset)) return false;
  if (n2x::State::isSingleDump(preset)) {
    n2x::State::SingleDump source{};
    std::copy_n(preset.begin(), std::min(preset.size(), source.size()), source.begin());
    n2x::State::SingleDump edit{};
    n2x::State::createDefaultSingle(edit, 0, n2x::SingleDumpBankEditBuffer);
    std::copy_n(source.begin() + n2x::g_sysexHeaderSize, n2x::g_singleDataSize,
                edit.begin() + n2x::g_sysexHeaderSize);
    n2x::State::copySingleToMulti(multi, edit, part);
  } else {
    std::copy_n(preset.begin() + n2x::g_sysexHeaderSize, n2x::g_multiDataSize,
                multi.begin() + n2x::g_sysexHeaderSize);
  }
  return true;
}

// Gearmulator's Program-mode patch activation keeps one part on the selected
// MIDI channel and turns off other parts that share it. An Off current part is
// enabled on channel 1 (raw value 0). Performance-mode activation and complete
// multi dumps leave the routing untouched; callers must invoke this helper only
// for a single/edit-buffer activation while Program mode is selected.
inline void nodal_apply_program_channel_policy(n2x::State::MultiDump& multi,
                                               uint8_t part) {
  if (part >= 4) return;
  auto current = n2x::State::getPartMidiChannel(multi, part);
  if (current == 16) {
    current = 0;
    n2x::State::setPartMidiChannel(multi, part, current);
  }
  for (uint8_t other = 0; other < 4; ++other) {
    if (other != part && n2x::State::getPartMidiChannel(multi, other) == current)
      n2x::State::setPartMidiChannel(multi, other, 16);
  }
}

inline std::vector<NodalPreset> nodal_scan_presets(const std::filesystem::path& directory) {
  std::vector<NodalPreset> result;
  std::error_code ec;
  if (!std::filesystem::is_directory(directory, ec)) return result;
  std::filesystem::recursive_directory_iterator it(directory, ec), end;
  for (; !ec && it != end; it.increment(ec)) {
    if (it->is_symlink(ec) || !it->is_regular_file(ec)) continue;
    // The original PatchManager asks MidiToSysex to parse every file under a
    // datasource, rather than gating by extension. This admits .mid/.midi,
    // .syx/.nl2, and extensionless exports while malformed/non-SysEx files
    // naturally produce no catalog entries.
    const auto size = it->file_size(ec);
    if (ec || size == 0 || size >= 8 * 1024 * 1024) continue;
    std::ifstream file(it->path(), std::ios::binary);
    if (!file) continue;
    std::vector<uint8_t> bytes(static_cast<std::size_t>(size));
    if (!file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size))) continue;
    // Keep a portable, stable datasource path for the Browser hierarchy. The
    // path is relative to the scanned root; the leaf remains `source` for the
    // existing filter and patch-info contract.
    const auto local_storage_root = (directory / "LocalStorage").lexically_normal();
    // The mutation backend accepts only direct files below LocalStorage.
    // Keep nested files on the imported path so Browser never offers an
    // overwrite operation the Store seam would reject.
    const auto parent = it->path().parent_path().lexically_normal();
    const bool local_storage = parent == local_storage_root;
    auto relative_parent = it->path().parent_path().lexically_relative(directory);
    std::string source_path = (relative_parent.empty() || relative_parent == ".") ? "User Bank" : relative_parent.generic_string();
    std::string source = (relative_parent.empty() || relative_parent == ".") ? "User Bank" : relative_parent.filename().string();
    if (local_storage) {
      // LocalStorage is a reserved subtree. Display its bank name as the
      // source leaf while retaining the path needed for exact overwrite.
      source = it->path().stem().string();
      source_path = "User Bank";
    }
    const auto messages = local_storage ? nodal_extract_local_bank_messages(bytes)
                                        : nodal_extract_sysex_messages(bytes);
    for (auto message : messages) {
      auto preset = nodal_make_preset(std::move(message), it->path(), source);
      if (!preset.sysex.empty()) {
        preset.source_path = source_path;
        if (local_storage) {
          preset.source_kind = NodalPreset::SourceKind::LocalStorage;
          preset.local_bank_path = it->path();
        }
        result.push_back(std::move(preset));
      }
    }
  }
  std::sort(result.begin(), result.end(), [](const auto& a, const auto& b) {
    if (nodal_lower(a.source_path) != nodal_lower(b.source_path))
      return nodal_lower(a.source_path) < nodal_lower(b.source_path);
    return nodal_lower(a.name) < nodal_lower(b.name);
  });
  return result;
}

inline std::vector<std::size_t> nodal_filter_presets(
    const std::vector<NodalPreset>& presets, std::string_view name,
    std::string_view tag, std::string_view source) {
  std::vector<std::size_t> result;
  const auto needle = nodal_lower(name);
  const auto source_needle = std::string(source);
  const auto tag_needle = nodal_lower(tag);
  for (std::size_t i = 0; i < presets.size(); ++i) {
    const auto& preset = presets[i];
    // A datasource selection in the original PatchManager is a tree node:
    // selecting a parent includes patches below it. Keep the leaf `source`
    // fallback for callers that still use the old flat datasource contract.
    if (!source.empty()) {
      const auto path = preset.source_path.empty() ? preset.source : preset.source_path;
      const bool exact_path = path == source_needle;
      const bool descendant = path.size() > source_needle.size() &&
                              path.compare(0, source_needle.size(), source_needle) == 0 &&
                              path[source_needle.size()] == '/';
      if (!exact_path && !descendant && preset.source != source_needle) continue;
    }
    if (!needle.empty() && nodal_lower(preset.name).find(needle) == std::string::npos) continue;
    if (!tag.empty() && std::none_of(preset.tags.begin(), preset.tags.end(),
                                     [&](const auto& candidate) {
                                       return nodal_lower(candidate) == tag_needle;
                                     }))
      continue;
    result.push_back(i);
  }
  return result;
}

inline std::vector<std::string> nodal_browser_tag_choices(
    const std::vector<NodalPreset>& presets) {
  std::vector<std::string> choices{"All", "Program", "Performance"};
  std::set<std::string> seen(choices.begin(), choices.end());
  for (const auto& preset : presets) {
    for (const auto& tag : preset.tags) {
      if (!tag.empty() && seen.insert(tag).second) choices.push_back(tag);
    }
  }
  return choices;
}

// The Browser always exposes the five live edit-buffer rows alongside the
// imported catalog. Keep tag counts consistent with the rows rendered by the
// native browser: Program owns the four current part rows, Performance owns
// the current performance row, and catalog tags count imported entries.
inline std::size_t nodal_browser_tag_count(const std::vector<NodalPreset>& presets,
                                           std::string_view tag) {
  if (tag == "All") return presets.size() + std::size_t{5};
  const std::size_t current = tag == "Program" ? std::size_t{4}
                           : tag == "Performance" ? std::size_t{1} : std::size_t{0};
  const auto imported = static_cast<std::size_t>(std::count_if(
      presets.begin(), presets.end(), [&](const auto& preset) {
        return std::find(preset.tags.begin(), preset.tags.end(), tag) != preset.tags.end();
      }));
  return current + imported;
}

} // namespace pulp_importer_native_nodal
