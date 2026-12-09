#pragma once
#include "nodal_skin_variable_state.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
namespace pulp_importer_native_nodal {
// Private product envelope, not the upstream framework mpIO binary chunk format.
// Legacy raw DSP blobs remain readable. Validate the whole envelope before
// opening a device or restoring DSP state.
enum class NodalMidiStateError {
  None,
  Truncated,
  UnknownVersion,
  Oversized,
  InvalidLength
};
struct NodalMidiState {
  std::span<const uint8_t> dsp;
  std::span<const uint8_t> skinvars;
  // the patch manager's per-part selection (upstream PatchManager::getPerInstanceConfig), version 3
  std::span<const uint8_t> patch_manager;
  // the linked regions, version 4
  std::span<const uint8_t> links;
  // MIDI Learn: the preset and the input-source mask (nodal_learn_encode_state), version 5
  std::span<const uint8_t> learn;
  // engine settings chunks (nodal_engine_state.hpp: RSMP, GAIN), version 6
  std::span<const uint8_t> engine;
  std::string input, output;
  bool legacy = false;
  NodalMidiStateError error = NodalMidiStateError::None;
};
inline constexpr std::array<uint8_t, 8> nodal_midi_magic{'N', 'O', 'D', 'A',
                                                         'L', 'M', 'I', 'O'};
inline constexpr std::size_t nodal_max_dsp_state = 16 * 1024 * 1024;
inline constexpr std::size_t nodal_max_midi_id = 4096;
inline constexpr std::size_t nodal_max_patch_manager_state = 64 * 1024;
inline constexpr std::size_t nodal_max_link_state = 64 * 1024;
inline constexpr std::size_t nodal_max_learn_state = 256 * 1024;
inline constexpr std::size_t nodal_max_engine_section = 64 * 1024;
inline NodalMidiState nodal_decode_midi_state(std::span<const uint8_t> bytes) {
  NodalMidiState result;
  const auto fail = [&](NodalMidiStateError error) {
    auto failed = NodalMidiState{};
    failed.error = error;
    return failed;
  };
  const auto prefix = std::min(bytes.size(), nodal_midi_magic.size());
  if (bytes.empty() || !std::equal(bytes.begin(), bytes.begin() + prefix,
                                   nodal_midi_magic.begin())) {
    if (bytes.size() > nodal_max_dsp_state)
      return fail(NodalMidiStateError::Oversized);
    result.dsp = bytes;
    result.legacy = true;
    return result;
  }
  if (bytes.size() < 24)
    return fail(NodalMidiStateError::Truncated);
  const auto read = [&](std::size_t offset) {
    uint32_t value = 0;
    for (unsigned i = 0; i < 4; ++i)
      value |= uint32_t(bytes[offset + i]) << (8 * i);
    return value;
  };
  const auto version = read(8);
  if (version < 1 || version > 6)
    return fail(NodalMidiStateError::UnknownVersion);
  const size_t header = 20 + 4 * version;
  if (bytes.size() < header)
    return fail(NodalMidiStateError::Truncated);
  const auto skin_size = version >= 2 ? read(24) : 0;
  if (skin_size > nodal_max_skin_state)
    return fail(NodalMidiStateError::Oversized);
  const auto pm_size = version >= 3 ? read(28) : 0;
  const auto links_size = version >= 4 ? read(32) : 0;
  const auto learn_size = version >= 5 ? read(36) : 0;
  const auto engine_size = version >= 6 ? read(40) : 0;
  if (engine_size > nodal_max_engine_section)
    return fail(NodalMidiStateError::Oversized);
  if (links_size > nodal_max_link_state)
    return fail(NodalMidiStateError::Oversized);
  if (pm_size > nodal_max_patch_manager_state || learn_size > nodal_max_learn_state)
    return fail(NodalMidiStateError::Oversized);
  const auto dsp_size = read(12), input_size = read(16), output_size = read(20);
  if (dsp_size > nodal_max_dsp_state || input_size > nodal_max_midi_id ||
      output_size > nodal_max_midi_id)
    return fail(NodalMidiStateError::Oversized);
  const auto expected =
      header + dsp_size + input_size + output_size + skin_size + pm_size + links_size + learn_size +
      engine_size;
  if (bytes.size() < expected)
    return fail(NodalMidiStateError::Truncated);
  if (bytes.size() != expected || dsp_size == 0)
    return fail(NodalMidiStateError::InvalidLength);
  result.dsp = bytes.subspan(header, dsp_size);
  result.input.assign(
      reinterpret_cast<const char *>(bytes.data() + header + dsp_size),
      input_size);
  result.output.assign(reinterpret_cast<const char *>(bytes.data() + header +
                                                      dsp_size + input_size),
                       output_size);
  if (result.input.find('\0') != std::string::npos ||
      result.output.find('\0') != std::string::npos)
    return fail(NodalMidiStateError::InvalidLength);
  result.skinvars =
      bytes.subspan(header + dsp_size + input_size + output_size, skin_size);
  if (!nodal_decode_skin_state(result.skinvars))
    return fail(NodalMidiStateError::InvalidLength);
  result.patch_manager = bytes.subspan(
      header + dsp_size + input_size + output_size + skin_size, pm_size);
  result.links = bytes.subspan(
      header + dsp_size + input_size + output_size + skin_size + pm_size, links_size);
  result.learn = bytes.subspan(
      header + dsp_size + input_size + output_size + skin_size + pm_size + links_size, learn_size);
  result.engine = bytes.subspan(
      header + dsp_size + input_size + output_size + skin_size + pm_size + links_size + learn_size,
      engine_size);
  return result;
}
inline std::optional<std::vector<uint8_t>>
nodal_encode_midi_state(std::span<const uint8_t> dsp, std::string_view input,
                        std::string_view output,
                        std::span<const uint8_t> skinvars = {},
                        std::span<const uint8_t> patch_manager = {},
                        std::span<const uint8_t> links = {},
                        std::span<const uint8_t> learn = {},
                        std::span<const uint8_t> engine = {}) {
  if (!nodal_decode_skin_state(skinvars))
    return {};
  if (dsp.empty() || dsp.size() > nodal_max_dsp_state ||
      input.size() > nodal_max_midi_id || output.size() > nodal_max_midi_id ||
      input.find('\0') != std::string_view::npos ||
      output.find('\0') != std::string_view::npos ||
      patch_manager.size() > nodal_max_patch_manager_state ||
      links.size() > nodal_max_link_state || learn.size() > nodal_max_learn_state ||
      engine.size() > nodal_max_engine_section)
    return {};
  std::vector<uint8_t> result(nodal_midi_magic.begin(), nodal_midi_magic.end());
  const auto write = [&](uint32_t value) {
    for (unsigned i = 0; i < 4; ++i)
      result.push_back(static_cast<uint8_t>(value >> (8 * i)));
  };
  // the oldest version that holds everything, so that states without a patch manager stay as they were
  const uint32_t version = !engine.empty() ? 6 : !learn.empty() ? 5 : !links.empty() ? 4 : !patch_manager.empty() ? 3 : skinvars.empty() ? 1 : 2;
  write(version);
  write(static_cast<uint32_t>(dsp.size()));
  write(static_cast<uint32_t>(input.size()));
  write(static_cast<uint32_t>(output.size()));
  if (version >= 2)
    write(static_cast<uint32_t>(skinvars.size()));
  if (version >= 3)
    write(static_cast<uint32_t>(patch_manager.size()));
  if (version >= 4)
    write(static_cast<uint32_t>(links.size()));
  if (version >= 5)
    write(static_cast<uint32_t>(learn.size()));
  if (version >= 6)
    write(static_cast<uint32_t>(engine.size()));
  result.insert(result.end(), dsp.begin(), dsp.end());
  result.insert(result.end(), input.begin(), input.end());
  result.insert(result.end(), output.begin(), output.end());
  result.insert(result.end(), skinvars.begin(), skinvars.end());
  result.insert(result.end(), patch_manager.begin(), patch_manager.end());
  result.insert(result.end(), links.begin(), links.end());
  result.insert(result.end(), learn.begin(), learn.end());
  result.insert(result.end(), engine.begin(), engine.end());
  return result;
}
} // namespace pulp_importer_native_nodal
