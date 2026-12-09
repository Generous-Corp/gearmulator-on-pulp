#pragma once

// Value types of the audio-engine settings (the original's
// SettingsDspAudio): resampler modes and the latency choices. The Settings
// pages reach the engine through NodalSettingsEngine
// (nodal_settings_engine.hpp).

#include <cstdint>

namespace pulp_importer_native_nodal {

// Same order and values as synthLib::Resampler::Mode, which is what the
// original stores in its RSMP state chunk and "resamplerMode" config key.
enum class NodalResamplerMode : uint8_t { Legacy = 0, MameHq = 1, MameLofi = 2 };
inline constexpr uint8_t kNodalResamplerModeCount = 3;
inline constexpr NodalResamplerMode kNodalDefaultResamplerMode = NodalResamplerMode::MameHq;

inline constexpr bool nodal_valid_resampler_mode(uint8_t mode) {
  return mode < kNodalResamplerModeCount;
}

// The original's latency choices (SettingsDspAudio g_latencies); default 1.
inline constexpr uint32_t kNodalDefaultLatencyBlocks = 1;
inline constexpr bool nodal_valid_latency_blocks(uint32_t blocks) {
  return blocks == 0 || blocks == 1 || blocks == 2 || blocks == 4 || blocks == 8;
}

}  // namespace pulp_importer_native_nodal
