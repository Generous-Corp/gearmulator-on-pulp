#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace pulp_importer_native_nodal {

enum class NodalFeedbackDump { None, Single, Multi };

// N2X edit-buffer dump framing. Extended dumps put the ten-byte editor
// name immediately before the final F7, as upstream stripPatchName expects.
// No temporary vector/default patch is constructed on the audio callback.
inline NodalFeedbackDump nodal_feedback_dump(std::span<const uint8_t> bytes) noexcept {
  constexpr std::size_t single_size = 139, multi_size = 715, name_size = 10;
  const bool single = bytes.size() == single_size || bytes.size() == single_size + name_size;
  const bool multi = bytes.size() == multi_size || bytes.size() == multi_size + name_size;
  if (!single && !multi) return NodalFeedbackDump::None;
  const auto base_size = single ? single_size : multi_size;
  if (bytes[0] != 0xf0 || bytes[1] != 0x33 || bytes[2] > 0x0f || bytes[3] != 0x04)
    return NodalFeedbackDump::None;
  if (bytes.back() != 0xf7)
    return NodalFeedbackDump::None;
  if (single ? (bytes[4] != 0 || bytes[5] >= 4) : (bytes[4] != 30 || bytes[5] != 0))
    return NodalFeedbackDump::None;
  for (std::size_t i = 6; i < base_size - 1; ++i)
    if (bytes[i] > 0x0f) return NodalFeedbackDump::None;
  return single ? NodalFeedbackDump::Single : NodalFeedbackDump::Multi;
}

} // namespace pulp_importer_native_nodal
