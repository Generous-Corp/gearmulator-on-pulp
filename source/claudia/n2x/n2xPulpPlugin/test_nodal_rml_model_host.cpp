#include "nodal_rml_model_host.hpp"
#include "nodal_performance_manifest.hpp"

#include "nodal_test_require.hpp"
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

using namespace pulp_importer_native_nodal;

namespace {
class FakeAccess final : public NodalRmlHostAccess {
public:
  std::optional<NodalProductModelSnapshot> rml_snapshot() const override {
    return snapshot;
  }
  NodalStoreSelectionState::Snapshot rml_selection() const override {
    return {};
  }
  bool rml_write_lfo2_dest(int value) override {
    return rml_write_parameter("Lfo2Dest", value);
  }
  bool rml_write_parameter(std::string_view name, int value) override {
    last_name = name;
    last_value = value;
    return !name.empty() && value >= 0 && value <= 127;
  }
  std::optional<int> rml_read_parameter(std::string_view name) const override {
    if (name.starts_with("perf_")) return 6;
    return std::nullopt;
  }
  bool rml_select_row(uint32_t, bool) override { return false; }
  bool rml_step_preset(bool) override { return false; }
  std::optional<NodalRmlMidiNote> rml_poll_midi_note() override {
    return std::nullopt;
  }
  void rml_deselect() override {}

  std::optional<NodalProductModelSnapshot> snapshot =
      NodalProductModelSnapshot{};
  NodalRmlBrowserCatalog catalog{{42}, {{7, "Lead \"A\"", "Factory/ROM", "Lead, Bright", "Program, Sync", false}}};
  NodalRmlBrowserCatalog rml_browser_catalog() const override { return catalog; }
  std::string last_name;
  int last_value = -1;
};
} // namespace

int main() {
  FakeAccess access;
  access.snapshot->part = 2;
  access.snapshot->lfo2_dest_value = 4;
  access.snapshot->patch_name = "Trancy";
  access.snapshot->status = "selected";
  NodalRmlModelHost host(access);

  pulp::view::rmlui::ModelValue value;
  NODAL_REQUIRE(host.read("part", value) == pulp::view::rmlui::Status::ok);
  NODAL_REQUIRE(value.kind == pulp::view::rmlui::ModelValue::Kind::number &&
         value.number == 2.0);
  NODAL_REQUIRE(host.read("patchRows", value) == pulp::view::rmlui::Status::ok);
  NODAL_REQUIRE(value.kind == pulp::view::rmlui::ModelValue::Kind::string &&
         value.string == "[{\"row\":7,\"name\":\"Lead \\\"A\\\"\",\"datasource\":\"Factory/ROM\",\"categories\":\"Lead, Bright\",\"tags\":\"Program, Sync\",\"performance\":false}]");
  NODAL_REQUIRE(host.read("patchName", value) == pulp::view::rmlui::Status::ok);
  NODAL_REQUIRE(value.kind == pulp::view::rmlui::ModelValue::Kind::string &&
         value.string == "Trancy");
  NODAL_REQUIRE(host.write("Lfo2Dest_value",
                    pulp::view::rmlui::ModelValue::number_value(7)) ==
         pulp::view::rmlui::Status::ok);
  NODAL_REQUIRE(access.last_name == "Lfo2Dest" && access.last_value == 7);
  NODAL_REQUIRE(host.read("perf_unison_detune_value", value) ==
         pulp::view::rmlui::Status::ok);
  NODAL_REQUIRE(value.kind == pulp::view::rmlui::ModelValue::Kind::number &&
         value.number == 6.0);
  NODAL_REQUIRE(host.write("perf_unison_detune_value",
                    pulp::view::rmlui::ModelValue::number_value(4)) ==
         pulp::view::rmlui::Status::ok);
  NODAL_REQUIRE(access.last_name == "perf_unison_detune" && access.last_value == 4);
  // Every declared Performance-page field must use the same typed model seam.
  // This catches a manifest entry that renders but is absent from the
  // processor allowlist, while keeping the unknown-field negative control
  // below fail-closed.
  for (const auto &spec : kNodalPerformanceManifest) {
    const std::string field = std::string(spec.id) + "_value";
    NODAL_REQUIRE(host.read(field, value) == pulp::view::rmlui::Status::ok);
    NODAL_REQUIRE(value.kind == pulp::view::rmlui::ModelValue::Kind::number &&
           value.number == 6.0);
    NODAL_REQUIRE(host.write(field,
                      pulp::view::rmlui::ModelValue::number_value(1)) ==
           pulp::view::rmlui::Status::ok);
    NODAL_REQUIRE(access.last_name == spec.id && access.last_value == 1);
  }
  access.snapshot.reset();
  NODAL_REQUIRE(host.read("perf_unison_detune_value", value) ==
         pulp::view::rmlui::Status::ok);
  NODAL_REQUIRE(value.number == 6.0);
  NODAL_REQUIRE(host.read("unknown_value", value) ==
         pulp::view::rmlui::Status::rejected);
  const std::vector<std::pair<std::string_view, std::string_view>> writable_fields{
      {"Cutoff_value", "Cutoff"},
      {"Osc2Pitch_value", "Osc2Pitch"},
      {"Osc1Waveform_value", "Osc1Waveform"},
      {"OctaveShift_value", "OctaveShift"},
      {"ArpRange_value", "ArpRange"},
      {"FilterEnvA_value", "FilterEnvA"},
      {"Lfo1Rate_value", "Lfo1Rate"},
      {"Lfo1Waveform_value", "Lfo1Waveform"},
      {"Lfo1Dest_value", "Lfo1Dest"},
      {"Resonance_value", "Resonance"},
      {"FilterType_value", "FilterType"},
      {"FilterEnvAmount_value", "FilterEnvAmount"},
      {"Sync_value", "Sync"},
      {"AmpEnvA_value", "AmpEnvA"},
      {"AmpEnvD_value", "AmpEnvD"},
      {"AmpEnvS_value", "AmpEnvS"},
      {"AmpEnvR_value", "AmpEnvR"},
      {"FilterEnvD_value", "FilterEnvD"},
      {"FilterEnvS_value", "FilterEnvS"},
      {"FilterEnvR_value", "FilterEnvR"},
      {"ModEnvA_value", "ModEnvA"},
      {"ModEnvD_value", "ModEnvD"},
      {"ModEnvLevel_value", "ModEnvLevel"},
      {"Lfo2Rate_value", "Lfo2Rate"},
      {"Lfo1Level_value", "Lfo1Level"},
      {"Osc2Waveform_value", "Osc2Waveform"},
      {"Osc2PitchFine_value", "Osc2PitchFine"},
      {"FmDepth_value", "FmDepth"},
      {"PulseWidth_value", "PulseWidth"},
      {"Mix_value", "Mix"},
      {"Gain_value", "Gain"},
      {"FilterKeytrack_value", "FilterKeytrack"},
      {"FilterVelocity_value", "FilterVelocity"},
      {"Distortion_value", "Distortion"},
      {"Auto_value", "Auto"},
      {"ModEnvDest_value", "ModEnvDest"},
      {"Osc2Keytrack_value", "Osc2Keytrack"},
      {"Portamento_value", "Portamento"},
      {"VoiceMode_value", "VoiceMode"},
      {"Unison_value", "Unison"},
      {"ModwheelDest_value", "ModwheelDest"}};
  for (const auto [field, parameter] : writable_fields) {
    NODAL_REQUIRE(host.write(field, pulp::view::rmlui::ModelValue::number_value(1)) ==
           pulp::view::rmlui::Status::ok);
    NODAL_REQUIRE(access.last_name == parameter && access.last_value == 1);
  }
  NODAL_REQUIRE(host.write("unknown", pulp::view::rmlui::ModelValue::number_value(
                                   1)) == pulp::view::rmlui::Status::rejected);
  NODAL_REQUIRE(host.write("Lfo2Dest_value",
                    pulp::view::rmlui::ModelValue::string_value("7")) ==
         pulp::view::rmlui::Status::rejected);
  std::puts("NODAL_RML_MODEL_HOST_PASS");
}
