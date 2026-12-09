#include "nodal_store_parameter_patch.hpp"

#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <optional>
#include <string_view>

using namespace pulp_importer_native_nodal;

namespace {
void require(bool condition, const char* message) {
  if (condition) return;
  std::fprintf(stderr, "FAIL: %s\n", message);
  std::exit(1);
}

n2x::State::MultiDump fresh_multi() {
  n2x::State::MultiDump multi{};
  n2x::State::createDefaultMulti(multi, n2x::MultiDumpBankA);
  return multi;
}

std::optional<n2x::MultiParam> performance_base(std::string_view route) {
  if (route.rfind("midi_channel_", 0) == 0) return n2x::MultiParam::SlotAMidiChannel;
  if (route.rfind("filter_trigger_midi_channel_", 0) == 0) return n2x::MultiParam::SlotAFilterEnvTrigMidiChannel;
  if (route.rfind("filter_trigger_note_", 0) == 0) return n2x::MultiParam::SlotAFilterEnvTrigMidiNoteNumber;
  if (route.rfind("filter_trigger_", 0) == 0) return n2x::MultiParam::SlotAFilterEnvTrigger;
  if (route.rfind("amp_trigger_midi_channel_", 0) == 0) return n2x::MultiParam::SlotAAmpEnvTrigMidiChannel;
  if (route.rfind("amp_trigger_note_", 0) == 0) return n2x::MultiParam::SlotAAmpEnvTrigMidiNoteNumber;
  if (route.rfind("amp_trigger_", 0) == 0) return n2x::MultiParam::SlotAAmpEnvTrigger;
  if (route.rfind("lfo1_sync_", 0) == 0) return n2x::MultiParam::SlotALfo1Sync;
  if (route.rfind("lfo2_sync_", 0) == 0) return n2x::MultiParam::SlotALfo2Sync;
  if (route.rfind("morph_trigger_midi_channel_", 0) == 0) return n2x::MultiParam::SlotAMorphTrigMidiChannel;
  if (route.rfind("morph_trigger_note_", 0) == 0) return n2x::MultiParam::SlotAMorphTrigMidiNoteNumber;
  if (route.rfind("morph_trigger_", 0) == 0) return n2x::MultiParam::SlotAMorphTrigger;
  if (route.rfind("channel_pressure_amount_", 0) == 0) return n2x::MultiParam::SlotAChannelPressureAmount;
  if (route.rfind("channel_pressure_dest_", 0) == 0) return n2x::MultiParam::SlotAChannelPressureDest;
  if (route.rfind("expression_pedal_amount_", 0) == 0) return n2x::MultiParam::SlotAExpressionPedalAmount;
  if (route.rfind("expression_pedal_dest_", 0) == 0) return n2x::MultiParam::SlotAExpressionPedalDest;
  return std::nullopt;
}

uint8_t route_slot(std::string_view route) {
  const auto suffix = route.empty() ? '\0' : route.back();
  return suffix >= 'a' && suffix <= 'd' ? static_cast<uint8_t>(suffix - 'a') : 0;
}
}

int main() {
  // Original OutputMode uses two independently editable nibbles. Both edit
  // orders must preserve the opposite selector for every valid combination.
  const auto output_id = [](std::string_view route) {
    const auto found = std::find_if(kNodalPerformanceManifest.begin(), kNodalPerformanceManifest.end(),
        [route](const auto& spec) { return spec.route == route; });
    require(found != kNodalPerformanceManifest.end(), "output route exists");
    return static_cast<uint16_t>(kNodalPerformanceParameterBase +
        std::distance(kNodalPerformanceManifest.begin(), found));
  };
  for (int ab = 0; ab != 4; ++ab) for (int cd = 0; cd != 5; ++cd) {
    auto multi = fresh_multi();
    require(nodal_patch_parameter(multi, output_id("output_mode_ab"), ab, 0), "AB write");
    require(nodal_patch_parameter(multi, output_id("output_mode_cd"), cd, 0), "CD write");
    require(n2x::State::getMultiParam(multi, n2x::MultiParam::OutModeABCD, 0) == (ab | (cd << 4)),
            "CD preserves AB nibble");
    const int next_ab = (ab + 1) % 4;
    require(nodal_patch_parameter(multi, output_id("output_mode_ab"), next_ab, 0), "second AB write");
    require(n2x::State::getMultiParam(multi, n2x::MultiParam::OutModeABCD, 0) == (next_ab | (cd << 4)),
            "AB preserves CD nibble");
  }

  // Every declarative route must be accepted, including the sensitivity
  // controls that use signed SingleParam payloads.
  for (std::size_t i = 0; i < kNodalUiManifest.size(); ++i) {
    auto multi = fresh_multi();
    const auto& spec = kNodalUiManifest[i];
    const float value = spec.value_min < spec.value_max
                            ? static_cast<float>(spec.value_min + 1)
                            : static_cast<float>(spec.value_min);
    require(nodal_patch_parameter(multi, static_cast<uint16_t>(kNodalUiParameterBase + i),
                                  value, 0), "every UI route accepted");
  }
  for (std::size_t i = 0; i < kNodalPerformanceManifest.size(); ++i) {
    auto multi = fresh_multi();
    const auto& spec = kNodalPerformanceManifest[i];
    const auto value = spec.min_value < spec.max_value ? spec.max_value : spec.min_value;
    require(nodal_patch_parameter(multi, static_cast<uint16_t>(kNodalPerformanceParameterBase + i), value, 0),
            "every performance route accepted");
    const auto clamped = static_cast<uint8_t>(std::lround(value));
    if (spec.route == std::string_view("output_mode_ab") || spec.route == std::string_view("output_mode_cd")) {
      const auto expected = spec.route == std::string_view("output_mode_ab")
                                ? static_cast<uint8_t>(clamped & 0x0f)
                                : static_cast<uint8_t>((clamped & 0x0f) << 4);
      require((n2x::State::getMultiParam(multi, n2x::MultiParam::OutModeABCD, 0) &
               (spec.route == std::string_view("output_mode_ab") ? 0x0f : 0xf0)) == expected,
              "output route reaches packed field");
    } else if (spec.route == std::string_view("master_tune")) {
      require(n2x::State::getMultiParam(multi, n2x::MultiParam::MasterTune, 0) == clamped,
              "master tune route reaches field");
    } else if (spec.route == std::string_view("bend_range")) {
      require(n2x::State::getMultiParam(multi, n2x::MultiParam::BendRange, 0) == clamped,
              "bend range route reaches field");
    } else if (spec.route == std::string_view("unison_detune")) {
      require(n2x::State::getMultiParam(multi, n2x::MultiParam::UnisonDetune, 0) == clamped,
              "detune route reaches field");
    } else if (spec.route == std::string_view("keyboard_split")) {
      require(n2x::State::getMultiParam(multi, n2x::MultiParam::KeyboardSplitActive, 0) == clamped,
              "split route reaches field");
    } else if (spec.route == std::string_view("keyboard_split_point")) {
      require(n2x::State::getMultiParam(multi, n2x::MultiParam::KeyboardSplitPointPoint, 0) == clamped,
              "split point route reaches field");
    } else if (const auto base = performance_base(spec.route)) {
      require(n2x::State::getMultiParam(
                  multi, static_cast<n2x::MultiParam>(static_cast<int>(*base) + route_slot(spec.route)), 0) == clamped,
              "per-slot route reaches its slot field");
    } else {
      require(false, "unknown manifest performance route");
    }
  }

  // UI edits are isolated to the selected embedded program.
  auto isolated = fresh_multi();
  std::array<n2x::State::SingleDump, 4> before{};
  for (uint8_t part = 0; part < 4; ++part)
    n2x::State::extractSingleFromMulti(before[part], isolated, part);
  for (uint8_t target = 0; target < 4; ++target) {
    isolated = fresh_multi();
    for (uint8_t part = 0; part < 4; ++part)
      n2x::State::extractSingleFromMulti(before[part], isolated, part);
    require(nodal_patch_parameter(isolated, kNodalUiParameterBase + 1, 99.0f, target),
            "selected part UI edit");
    for (uint8_t part = 0; part < 4; ++part) {
    n2x::State::SingleDump after{};
    n2x::State::extractSingleFromMulti(after, isolated, part);
      if (part != target) require(after == before[part], "unselected part unchanged");
    }
  }

  // Sync, distortion, and ring mod share a packed nibble byte. Each operation
  // must preserve the bits owned by the other controls.
  auto packed = fresh_multi();
  n2x::State::SingleDump packed_single{};
  n2x::State::extractSingleFromMulti(packed_single, packed, 0);
  const auto sync_offset = n2x::State::getOffsetInSingleDump(n2x::Sync);
  n2x::State::packNibbles(packed_single, sync_offset, 0x17);
  n2x::State::copySingleToMulti(packed, packed_single, 0);
  require(nodal_patch_parameter(packed, kNodalUiParameterBase + 19, 0.0f, 0),
          "sync packed edit");
  n2x::State::extractSingleFromMulti(packed_single, packed, 0);
  require(n2x::State::unpackNibbles(packed_single, sync_offset) == 0x16,
          "sync clears only its bit");
  require(nodal_patch_parameter(packed, kNodalUiParameterBase + 19, 1.0f, 0),
          "sync set packed edit");
  n2x::State::extractSingleFromMulti(packed_single, packed, 0);
  require(n2x::State::unpackNibbles(packed_single, sync_offset) == 0x17,
          "sync set preserves unrelated packed bits");
  require(nodal_patch_parameter(packed, kNodalRingModParameter, 0.0f, 0),
          "ring packed edit");
  n2x::State::extractSingleFromMulti(packed_single, packed, 0);
  require(n2x::State::unpackNibbles(packed_single, sync_offset) == 0x15,
          "ring preserves sync and distortion bits");
  require(nodal_patch_parameter(packed, kNodalUiParameterBase + 35, 0.0f, 0),
          "distortion packed edit");
  n2x::State::extractSingleFromMulti(packed_single, packed, 0);
  require(n2x::State::unpackNibbles(packed_single, sync_offset) == 0x05,
          "distortion preserves sync and ring bits");

  // Signed sensitivity fields clamp before conversion to their byte payload.
  auto signed_ui = fresh_multi();
  require(nodal_patch_parameter(signed_ui, kNodalUiParameterBase + 43, std::numeric_limits<float>::max(), 0),
          "signed UI high clamp");
  n2x::State::SingleDump signed_single{};
  n2x::State::extractSingleFromMulti(signed_single, signed_ui, 0);
  require(static_cast<int8_t>(n2x::State::getSingleParam(
              signed_single, static_cast<n2x::SingleParam>(25), 0)) == 127,
          "signed UI high clamp payload");
  require(nodal_patch_parameter(signed_ui, kNodalUiParameterBase + 43, -std::numeric_limits<float>::max(), 0),
          "signed UI low clamp");
  n2x::State::extractSingleFromMulti(signed_single, signed_ui, 0);
  require(static_cast<int8_t>(n2x::State::getSingleParam(
              signed_single, static_cast<n2x::SingleParam>(25), 0)) == -128,
          "signed UI low clamp payload");

  require(nodal_patch_parameter(signed_ui, kNodalUiParameterBase + 43,
                                  -std::numeric_limits<float>::max(), 0),
          "unchanged signed value is a valid patch operation");

  // AB and CD output modes occupy opposite nibbles.
  auto outputs = fresh_multi();
  n2x::State::setMultiParam(outputs, n2x::MultiParam::OutModeABCD, 0, 0xa5);
  require(nodal_patch_parameter(outputs, kNodalPerformanceParameterBase + 53, 2.0f, 0),
          "AB output mode");
  require(n2x::State::getMultiParam(outputs, n2x::MultiParam::OutModeABCD, 0) == 0xa2,
          "AB preserves CD nibble");
  require(nodal_patch_parameter(outputs, kNodalPerformanceParameterBase + 54, 3.0f, 0),
          "CD output mode");
  require(n2x::State::getMultiParam(outputs, n2x::MultiParam::OutModeABCD, 0) == 0x32,
          "CD preserves AB nibble");

  // Slot activity and selected-channel are global MultiParams.
  auto global = fresh_multi();
  for (uint16_t slot = 0; slot < 4; ++slot) {
    require(nodal_patch_parameter(global, kNodalSlotActiveParameterBase + slot,
                                  slot & 1, 0), "slot active route");
    require(n2x::State::getMultiParam(
                global, static_cast<n2x::MultiParam>(static_cast<int>(n2x::MultiParam::SlotAChannelActive) + slot), 0)
                == (slot & 1),
            "slot active value");
  }
  require(nodal_patch_parameter(global, kNodalSelectedPartParameter, 2.0f, 0),
          "selected channel route");
  require(n2x::State::getMultiParam(global, n2x::MultiParam::SelectedChannel, 0) == 2,
          "selected channel value");

  // Invalid and nonfinite inputs are fail-closed and do not mutate the dump.
  const auto original = global;
  for (const auto id : {uint16_t{0}, uint16_t{99}, uint16_t{246}, kNodalMasterVolumeParameter}) {
    require(!nodal_patch_parameter(global, id, 1.0f, 0), "unknown or excluded ID rejected");
    require(global == original, "rejected ID leaves dump unchanged");
  }
  for (const auto value : {std::numeric_limits<float>::quiet_NaN(),
                           std::numeric_limits<float>::infinity(),
                           -std::numeric_limits<float>::infinity()}) {
    require(!nodal_patch_parameter(global, kNodalUiParameterBase, value, 0),
            "nonfinite value rejected");
    require(global == original, "nonfinite value leaves dump unchanged");
  }
  require(!nodal_patch_parameter(global, kNodalUiParameterBase, 1.0f, 4),
          "invalid selected part rejected");
  require(global == original, "invalid selected part leaves dump unchanged");

  std::puts("native Nodal Store parameter patch: PASS");
}
