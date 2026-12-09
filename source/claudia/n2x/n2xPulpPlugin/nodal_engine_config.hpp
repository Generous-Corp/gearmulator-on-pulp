#pragma once

// User-level engine defaults that new instances start from. The original
// keeps "resamplerMode" and "latencyBlocks" in its config file (NodalRed2x.xml);
// the port reads and writes the same keys there through nodal_shared_config.
// A state that carries its own value always wins over these. The resampler
// default is written only by a user's choice in the Settings page, never by
// a state load; latency blocks are written on every change, as the original
// does.

#include "nodal_engine_settings.hpp"
#include "nodal_shared_config.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace pulp_importer_native_nodal {

inline constexpr std::string_view kNodalConfigResamplerMode = "resamplerMode";
inline constexpr std::string_view kNodalConfigLatencyBlocks = "latencyBlocks";

// Earlier port builds kept these keys in a key=value file of their own next
// to the shared file.
inline std::filesystem::path nodal_legacy_engine_config_path() {
  return nodal_shared_config_path().parent_path() / "NodalRed2x-pulp-engine.cfg";
}

// Moves the legacy file's keys into the shared file once: a key the shared
// file already has keeps its value, and the legacy file is renamed to
// "<name>.migrated" only after every key it held is in the shared file, so a
// failed write leaves it in place for the next launch.
inline bool nodal_migrate_legacy_engine_config(
    const std::filesystem::path& legacy = nodal_legacy_engine_config_path()) {
  std::error_code error;
  if (legacy.empty() || !std::filesystem::exists(legacy, error)) return true;
  std::map<std::string, std::string> values;
  {
    std::ifstream input(legacy);
    std::string line;
    while (std::getline(input, line)) {
      const auto eq = line.find('=');
      if (eq == std::string::npos || eq == 0) continue;
      values[line.substr(0, eq)] = line.substr(eq + 1);
    }
  }
  for (const auto key : {kNodalConfigResamplerMode, kNodalConfigLatencyBlocks}) {
    const auto it = values.find(std::string(key));
    if (it == values.end() || nodal_config_get(key)) continue;
    if (!nodal_config_set(key, it->second)) return false;
  }
  std::filesystem::rename(legacy, legacy.string() + ".migrated", error);
  return !error;
}

// Once per process, before the first read of an engine default.
inline void nodal_migrate_legacy_engine_config_once() {
  static std::once_flag once;
  std::call_once(once, [] { (void)nodal_migrate_legacy_engine_config(); });
}

inline std::optional<long> nodal_config_get_long(std::string_view key) {
  const auto value = nodal_config_get(key);
  if (!value || value->empty()) return std::nullopt;
  char* end = nullptr;
  const long parsed = std::strtol(value->c_str(), &end, 10);
  if (!end || *end != '\0') return std::nullopt;
  return parsed;
}

// The resampler mode a new instance uses until a state says otherwise:
// the user's last explicit choice, or Mame HQ.
inline NodalResamplerMode nodal_configured_resampler_mode() {
  nodal_migrate_legacy_engine_config_once();
  if (const auto mode = nodal_config_get_long(kNodalConfigResamplerMode);
      mode && *mode >= 0 && *mode < kNodalResamplerModeCount)
    return static_cast<NodalResamplerMode>(*mode);
  return kNodalDefaultResamplerMode;
}

// Latency blocks a new instance starts with: the last value set, or 1.
inline uint32_t nodal_configured_latency_blocks() {
  nodal_migrate_legacy_engine_config_once();
  if (const auto blocks = nodal_config_get_long(kNodalConfigLatencyBlocks);
      blocks && *blocks >= 0 && nodal_valid_latency_blocks(static_cast<uint32_t>(*blocks)))
    return static_cast<uint32_t>(*blocks);
  return kNodalDefaultLatencyBlocks;
}

inline bool nodal_store_resampler_mode_default(NodalResamplerMode mode) {
  return nodal_config_set_int(kNodalConfigResamplerMode, static_cast<int>(mode));
}

inline bool nodal_store_latency_blocks_default(uint32_t blocks) {
  return nodal_config_set_int(kNodalConfigLatencyBlocks, blocks);
}

}  // namespace pulp_importer_native_nodal
