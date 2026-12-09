#include "nodal_sens_id.hpp"

#include "nodal_test_require.hpp"
#include <cstdio>
#include <string>

using namespace pulp_importer_native_nodal;

int main() {
  // Every manifest sensitivity entry must be reachable from its source name.
  int sensitivity_entries = 0;
  for (const auto& spec : kNodalUiManifest) {
    const std::string id = spec.id;
    if (!id.ends_with("_sens")) continue;
    ++sensitivity_entries;
  }
  NODAL_REQUIRE(sensitivity_entries == 25);
  for (const auto* name :
       {"O2PitchSens", "O2PitchFineSens", "MixSens", "CutoffSens", "ResonanceSens",
        "FilterEnvAmountSens", "PWSens", "FmDepthSens", "FilterEnvASens",
        "FilterEnvDSens", "FilterEnvSSens", "FilterEnvRSens", "AmpEnvASens",
        "AmpEnvDSens", "AmpEnvSSens", "AmpEnvRSens", "PortamentoSens", "GainSens",
        "ModEnvASens", "ModEnvDSens", "ModEnvLevelSens", "Lfo1RateSens",
        "Lfo1LevelSens", "Lfo2RateSens", "ArpRangeSens"})
    NODAL_REQUIRE(!nodal_sens_manifest_id(name).empty());
  NODAL_REQUIRE(nodal_sens_manifest_id("CutoffSens") == "cutoff_sens");
  NODAL_REQUIRE(nodal_sens_manifest_id("PWSens") == "pw_sens");
  NODAL_REQUIRE(nodal_sens_manifest_id("FilterEnvASens") == "filter_env_a_sens");
  NODAL_REQUIRE(nodal_sens_manifest_id("O2PitchSens") == "o2_pitch_sens");
  // Non-sensitivity names and near misses never resolve.
  NODAL_REQUIRE(nodal_sens_manifest_id("Cutoff").empty());
  NODAL_REQUIRE(nodal_sens_manifest_id("Sens").empty());
  NODAL_REQUIRE(nodal_sens_manifest_id("BogusSens").empty());
  NODAL_REQUIRE(nodal_sens_manifest_id("PerfMasterTuneSens").empty());
  std::puts("NODAL_SENS_ID_PASS");
}
