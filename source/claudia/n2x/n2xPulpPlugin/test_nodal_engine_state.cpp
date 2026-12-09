// Engine settings in the product state (RSMP, GAIN chunks inside envelope
// version 6) and the user-level engine defaults in the shared config file.

#include "nodal_engine_config.hpp"
#include "nodal_engine_state.hpp"
#include "nodal_midi_state.hpp"

#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <filesystem>
#include <fstream>
#include <vector>

using namespace pulp_importer_native_nodal;

#define CHECK(x)                                                               \
  do {                                                                         \
    if (!(x)) {                                                                \
      std::fprintf(stderr, "engine state failure %d: %s\n", __LINE__, #x);      \
      return 1;                                                                \
    }                                                                          \
  } while (false)

int main(int argc, char** argv) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: native_nodal_engine_state_test <fixtures dir>\n");
    return 2;
  }
  const std::filesystem::path fixtures = argv[1];
  {
    const auto bytes = nodal_encode_engine_state(NodalResamplerMode::MameLofi, 0.5f);
    const auto decoded = nodal_decode_engine_state(bytes);
    CHECK(decoded && decoded->resampler_mode == NodalResamplerMode::MameLofi);
    CHECK(decoded->output_gain && *decoded->output_gain == 0.5f);
  }
  {
    // An unknown chunk is skipped; an invalid mode is ignored, not fatal.
    std::vector<uint8_t> bytes = {'X', 'Y', 'Z', 'W', 1, 0, 0, 0, 2, 0, 0, 0, 7, 7,
                                  'R', 'S', 'M', 'P', 1, 0, 0, 0, 1, 0, 0, 0, 9};
    const auto decoded = nodal_decode_engine_state(bytes);
    CHECK(decoded && !decoded->resampler_mode && !decoded->output_gain);
    bytes.back() = 0;
    CHECK(nodal_decode_engine_state(bytes)->resampler_mode == NodalResamplerMode::Legacy);
    // Truncated framing is rejected.
    bytes.pop_back();
    CHECK(!nodal_decode_engine_state(bytes));
  }
  {
    // Envelope: version 6 carries the engine section; versions 1-5 still decode.
    const std::vector<uint8_t> dsp(10, 1);
    const auto engine = nodal_encode_engine_state(NodalResamplerMode::Legacy, 1.0f);
    const auto v6 = nodal_encode_midi_state(dsp, "in", "out", {}, {}, {}, {}, engine);
    CHECK(v6);
    const auto decoded = nodal_decode_midi_state(*v6);
    CHECK(decoded.error == NodalMidiStateError::None);
    CHECK(decoded.engine.size() == engine.size());
    CHECK(nodal_decode_engine_state(decoded.engine)->resampler_mode == NodalResamplerMode::Legacy);
    CHECK(decoded.input == "in" && decoded.output == "out" && decoded.dsp.size() == dsp.size());
    const auto v1 = nodal_encode_midi_state(dsp, "in", "out");
    CHECK(v1 && (*v1)[8] == 1);
    const auto old = nodal_decode_midi_state(*v1);
    CHECK(old.error == NodalMidiStateError::None && old.engine.empty());
    auto future = *v6;
    future[8] = 7;
    CHECK(nodal_decode_midi_state(future).error == NodalMidiStateError::UnknownVersion);
  }
  {
    // Engine defaults live in the shared NodalRed2x.xml (a copy of an
    // original's file, so its other entries must survive every write).
    const auto dir = std::filesystem::temp_directory_path() / "nodal-engine-config-test";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const auto xml = dir / "NodalRed2x.xml";
    std::filesystem::copy_file(fixtures / "nodal_config_original.xml", xml);
    ::setenv("PULP_NODAL_CONFIG_PATH", xml.c_str(), 1);
    const auto legacy = nodal_legacy_engine_config_path();
    CHECK(legacy == dir / "NodalRed2x-pulp-engine.cfg");

    // No keys: Mame HQ and one block.
    CHECK(nodal_configured_resampler_mode() == NodalResamplerMode::MameHq);
    CHECK(nodal_configured_latency_blocks() == 1);

    // Stored values are the original's keys, as integers.
    CHECK(nodal_store_resampler_mode_default(NodalResamplerMode::MameLofi));
    CHECK(nodal_store_latency_blocks_default(4));
    CHECK(nodal_config_get("resamplerMode") == std::optional<std::string>("2"));
    CHECK(nodal_config_get("latencyBlocks") == std::optional<std::string>("4"));
    CHECK(nodal_configured_resampler_mode() == NodalResamplerMode::MameLofi);
    CHECK(nodal_configured_latency_blocks() == 4);
    CHECK(nodal_config_get("skinFile") == std::optional<std::string>("n2xTrancy.rml"));

    // Out-of-range values fall back to the defaults.
    CHECK(nodal_config_set("resamplerMode", "9") && nodal_config_set("latencyBlocks", "3"));
    CHECK(nodal_configured_resampler_mode() == NodalResamplerMode::MameHq);
    CHECK(nodal_configured_latency_blocks() == 1);

    // Migration: keys the shared file lacks come from the legacy file, a key
    // it already has keeps its value, and the legacy file is renamed.
    std::filesystem::remove(xml);
    std::filesystem::copy_file(fixtures / "nodal_config_original.xml", xml);
    CHECK(nodal_config_set("latencyBlocks", "8"));
    { std::ofstream(legacy) << "resamplerMode=0\nlatencyBlocks=2\nother=x\n"; }
    CHECK(nodal_migrate_legacy_engine_config());
    CHECK(!std::filesystem::exists(legacy));
    CHECK(std::filesystem::exists(legacy.string() + ".migrated"));
    CHECK(nodal_configured_resampler_mode() == NodalResamplerMode::Legacy);
    CHECK(nodal_configured_latency_blocks() == 8);
    CHECK(nodal_config_get("skinFile") == std::optional<std::string>("n2xTrancy.rml"));
    CHECK(nodal_migrate_legacy_engine_config());  // nothing left to do

    // A shared file that does not parse is never rewritten; the legacy file
    // stays for the next launch.
    { std::ofstream(xml, std::ios::trunc) << "<PROPERTIES><VALUE"; }
    { std::ofstream(legacy) << "resamplerMode=2\n"; }
    CHECK(!nodal_migrate_legacy_engine_config());
    CHECK(std::filesystem::exists(legacy));
    ::unsetenv("PULP_NODAL_CONFIG_PATH");
    std::filesystem::remove_all(dir);
  }
  std::puts("NODAL_ENGINE_STATE_PASS chunks skip-unknown envelope-v6 shared-config-default migration");
  return 0;
}
