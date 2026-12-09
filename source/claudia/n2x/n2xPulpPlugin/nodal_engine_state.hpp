#pragma once

// Per-instance engine settings in the product state, as the original's
// processor chunks: RSMP (resampler mode, always written so an absent chunk
// means "older state, use the configured default") and GAIN (input and output
// gain, linear). Framing: 4-byte id, little-endian u32 version, u32 payload
// size, payload. Unknown chunks are skipped so newer states stay readable.

#include "nodal_engine_settings.hpp"

#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <vector>

namespace pulp_importer_native_nodal {

struct NodalEngineState {
  std::optional<NodalResamplerMode> resampler_mode;  // absent: the state predates it
  std::optional<float> output_gain;                   // linear
  std::optional<std::vector<uint8_t>> routing;        // MiRM: the routing matrix cells
};

inline constexpr std::size_t nodal_max_engine_state = 64 * 1024;

namespace detail {
inline void nodal_put_u32(std::vector<uint8_t>& out, uint32_t value) {
  for (unsigned i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>(value >> (8 * i)));
}
inline uint32_t nodal_get_u32(std::span<const uint8_t> in, std::size_t offset) {
  uint32_t value = 0;
  for (unsigned i = 0; i < 4; ++i) value |= uint32_t(in[offset + i]) << (8 * i);
  return value;
}
inline void nodal_put_chunk(std::vector<uint8_t>& out, const char (&id)[5], uint32_t version,
                            std::span<const uint8_t> payload) {
  out.insert(out.end(), id, id + 4);
  nodal_put_u32(out, version);
  nodal_put_u32(out, static_cast<uint32_t>(payload.size()));
  out.insert(out.end(), payload.begin(), payload.end());
}
}  // namespace detail

inline std::vector<uint8_t> nodal_encode_engine_state(NodalResamplerMode mode, float output_gain,
                                                      float input_gain = 1.0f,
                                                      std::span<const uint8_t> routing = {}) {
  std::vector<uint8_t> out;
  const uint8_t rsmp[] = {static_cast<uint8_t>(mode)};
  detail::nodal_put_chunk(out, "RSMP", 1, rsmp);
  std::vector<uint8_t> gain;
  detail::nodal_put_u32(gain, 1);  // payload version, as the original writes
  uint32_t bits = 0;
  std::memcpy(&bits, &input_gain, 4);
  detail::nodal_put_u32(gain, bits);
  std::memcpy(&bits, &output_gain, 4);
  detail::nodal_put_u32(gain, bits);
  detail::nodal_put_chunk(out, "GAIN", 1, gain);
  if (!routing.empty()) detail::nodal_put_chunk(out, "MiRM", 1, routing);
  return out;
}

// nullopt when the framing is invalid. Chunks with an unknown id or a newer
// version are skipped; a known chunk with an invalid value is ignored.
inline std::optional<NodalEngineState> nodal_decode_engine_state(std::span<const uint8_t> bytes) {
  NodalEngineState result;
  if (bytes.size() > nodal_max_engine_state) return std::nullopt;
  std::size_t offset = 0;
  while (offset < bytes.size()) {
    if (bytes.size() - offset < 12) return std::nullopt;
    const auto id = bytes.subspan(offset, 4);
    const auto version = detail::nodal_get_u32(bytes, offset + 4);
    const auto size = detail::nodal_get_u32(bytes, offset + 8);
    offset += 12;
    if (size > bytes.size() - offset) return std::nullopt;
    const auto payload = bytes.subspan(offset, size);
    offset += size;
    const auto is = [&](const char* name) { return std::memcmp(id.data(), name, 4) == 0; };
    if (is("RSMP") && version == 1 && payload.size() == 1 &&
        nodal_valid_resampler_mode(payload[0])) {
      result.resampler_mode = static_cast<NodalResamplerMode>(payload[0]);
    } else if (is("GAIN") && version == 1 && payload.size() == 12 &&
               detail::nodal_get_u32(payload, 0) == 1) {
      const uint32_t bits = detail::nodal_get_u32(payload, 8);
      float gain = 0;
      std::memcpy(&gain, &bits, 4);
      if (gain >= 0.0f && gain <= 64.0f) result.output_gain = gain;  // NaN fails both
    } else if (is("MiRM") && version == 1 && payload.size() <= 256) {
      result.routing = std::vector<uint8_t>(payload.begin(), payload.end());
    }
  }
  return result;
}

}  // namespace pulp_importer_native_nodal
