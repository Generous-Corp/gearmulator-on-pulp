#pragma once

#include "nodal_performance_manifest.hpp"
#include "nodal_ui_manifest.hpp"
#include "n2xLib/n2xstate.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string_view>

namespace pulp_importer_native_nodal {

// Store parameter IDs are deliberately kept in the same stable ranges as the
// native editor manifest.  Master volume is an independent knob SysEx and is
// intentionally outside this patch helper.
inline constexpr uint16_t kNodalUiParameterBase = 100;
inline constexpr uint16_t kNodalPerformanceParameterBase =
    kNodalUiParameterBase + static_cast<uint16_t>(kNodalUiManifest.size());
inline constexpr uint16_t kNodalSelectedPartParameter =
    kNodalPerformanceParameterBase + static_cast<uint16_t>(kNodalPerformanceManifest.size());
inline constexpr uint16_t kNodalMasterVolumeParameter = kNodalSelectedPartParameter + 1;
inline constexpr uint16_t kNodalRingModParameter = kNodalSelectedPartParameter + 2;
inline constexpr uint16_t kNodalSlotActiveParameterBase = kNodalSelectedPartParameter + 3;

inline std::optional<n2x::SingleParam> nodal_patch_single_param_for_cc(uint8_t cc) {
  switch (cc) {
    case n2x::CCGain: return n2x::Gain;
    case n2x::CCOctaveShift: return n2x::OctaveShift;
    case n2x::CCModWheelDest: return n2x::ModWheelDest;
    case n2x::CCUnison: return n2x::Unison;
    case n2x::CCVoiceMode: return n2x::VoiceMode;
    case n2x::CCAuto: return n2x::Auto;
    case n2x::CCPortamento: return n2x::Portamento;
    case n2x::CCLfo1Rate: return n2x::Lfo1Rate;
    case n2x::CCLfo1Waveform: return n2x::Lfo1Waveform;
    case n2x::CCLfo1Dest: return n2x::Lfo1Dest;
    case n2x::CCLfo1Level: return n2x::Lfo1Level;
    case n2x::CCLfo2Rate: return n2x::Lfo2Rate;
    case n2x::CCLfo2Dest: return n2x::Lfo2Dest;
    case n2x::CCArpRange: return n2x::ArpRange;
    case n2x::CCModEnvA: return n2x::ModEnvA;
    case n2x::CCModEnvD: return n2x::ModEnvD;
    case n2x::CCModEnvDest: return n2x::ModEnvDest;
    case n2x::CCModEnvLevel: return n2x::ModEnvLevel;
    case n2x::CCO1Waveform: return n2x::O1Waveform;
    case n2x::CCO2Waveform: return n2x::O2Waveform;
    case n2x::CCO2Pitch: return n2x::O2Pitch;
    case n2x::CCO2PitchFine: return n2x::O2PitchFine;
    case n2x::CCFmDepth: return n2x::FmDepth;
    case n2x::CCO2Keytrack: return n2x::O2Keytrack;
    case n2x::CCPW: return n2x::PW;
    case n2x::CCSync: return n2x::Sync;
    case n2x::CCMix: return n2x::Mix;
    case n2x::CCAmpEnvA: return n2x::AmpEnvA;
    case n2x::CCAmpEnvD: return n2x::AmpEnvD;
    case n2x::CCAmpEnvS: return n2x::AmpEnvS;
    case n2x::CCAmpEnvR: return n2x::AmpEnvR;
    case n2x::CCFilterEnvA: return n2x::FilterEnvA;
    case n2x::CCFilterEnvD: return n2x::FilterEnvD;
    case n2x::CCFilterEnvS: return n2x::FilterEnvS;
    case n2x::CCFilterEnvR: return n2x::FilterEnvR;
    case n2x::CCFilterType: return n2x::FilterType;
    case n2x::CCCutoff: return n2x::Cutoff;
    case n2x::CCResonance: return n2x::Resonance;
    case n2x::CCFilterEnvAmount: return n2x::FilterEnvAmount;
    case n2x::CCFilterVelocity: return n2x::FilterVelocity;
    case n2x::CCFilterKeytrack: return n2x::FilterKeytrack;
    case n2x::CCDistortion: return n2x::Distortion;
    default: return std::nullopt;
  }
}

inline uint8_t nodal_patch_clamp(float value, float lo, float hi) {
  return static_cast<uint8_t>(std::lround(std::clamp(value, lo, hi)));
}

inline bool nodal_patch_set_performance(n2x::State::MultiDump& multi,
                                        std::string_view route, uint8_t value) {
  const auto suffix = route.empty() ? '\0' : route.back();
  const auto slot = suffix >= 'a' && suffix <= 'd' ? static_cast<uint8_t>(suffix - 'a') : 0;
  const auto four = [&](n2x::MultiParam base) {
    n2x::State::setMultiParam(multi,
        static_cast<n2x::MultiParam>(static_cast<int>(base) + slot), 0, value);
  };
  if (route == "master_tune") n2x::State::setMultiParam(multi, n2x::MultiParam::MasterTune, 0, value);
  else if (route == "bend_range") n2x::State::setMultiParam(multi, n2x::MultiParam::BendRange, 0, value);
  else if (route == "unison_detune") n2x::State::setMultiParam(multi, n2x::MultiParam::UnisonDetune, 0, value);
  else if (route == "keyboard_split") n2x::State::setMultiParam(multi, n2x::MultiParam::KeyboardSplitActive, 0, value);
  else if (route == "keyboard_split_point") n2x::State::setMultiParam(multi, n2x::MultiParam::KeyboardSplitPointPoint, 0, value);
  else if (route.rfind("midi_channel_", 0) == 0) four(n2x::MultiParam::SlotAMidiChannel);
  else if (route.rfind("filter_trigger_midi_channel_", 0) == 0) four(n2x::MultiParam::SlotAFilterEnvTrigMidiChannel);
  else if (route.rfind("filter_trigger_note_", 0) == 0) four(n2x::MultiParam::SlotAFilterEnvTrigMidiNoteNumber);
  else if (route.rfind("filter_trigger_", 0) == 0) four(n2x::MultiParam::SlotAFilterEnvTrigger);
  else if (route.rfind("amp_trigger_midi_channel_", 0) == 0) four(n2x::MultiParam::SlotAAmpEnvTrigMidiChannel);
  else if (route.rfind("amp_trigger_note_", 0) == 0) four(n2x::MultiParam::SlotAAmpEnvTrigMidiNoteNumber);
  else if (route.rfind("amp_trigger_", 0) == 0) four(n2x::MultiParam::SlotAAmpEnvTrigger);
  else if (route.rfind("lfo1_sync_", 0) == 0) four(n2x::MultiParam::SlotALfo1Sync);
  else if (route.rfind("lfo2_sync_", 0) == 0) four(n2x::MultiParam::SlotALfo2Sync);
  else if (route.rfind("morph_trigger_midi_channel_", 0) == 0) four(n2x::MultiParam::SlotAMorphTrigMidiChannel);
  else if (route.rfind("morph_trigger_note_", 0) == 0) four(n2x::MultiParam::SlotAMorphTrigMidiNoteNumber);
  else if (route.rfind("morph_trigger_", 0) == 0) four(n2x::MultiParam::SlotAMorphTrigger);
  else if (route.rfind("channel_pressure_amount_", 0) == 0) four(n2x::MultiParam::SlotAChannelPressureAmount);
  else if (route.rfind("channel_pressure_dest_", 0) == 0) four(n2x::MultiParam::SlotAChannelPressureDest);
  else if (route.rfind("expression_pedal_amount_", 0) == 0) four(n2x::MultiParam::SlotAExpressionPedalAmount);
  else if (route.rfind("expression_pedal_dest_", 0) == 0) four(n2x::MultiParam::SlotAExpressionPedalDest);
  else if (route == "output_mode_ab" || route == "output_mode_cd") {
    auto packed = n2x::State::getMultiParam(multi, n2x::MultiParam::OutModeABCD, 0);
    packed = route == "output_mode_ab" ? static_cast<uint8_t>((packed & 0xf0) | (value & 0x0f))
                                       : static_cast<uint8_t>((packed & 0x0f) | ((value & 0x0f) << 4));
    n2x::State::setMultiParam(multi, n2x::MultiParam::OutModeABCD, 0, packed);
  } else return false;
  return true;
}

// Apply one captured host value to a MultiDump. The dump is changed only when
// the ID and value are valid; callers can therefore safely reject false.
inline bool nodal_patch_parameter(n2x::State::MultiDump& multi, uint16_t id,
                                  float value, uint8_t selected_part) {
  if (selected_part >= 4 || !std::isfinite(value) || id == kNodalMasterVolumeParameter)
    return false;
  auto edited = multi;
  if (id >= kNodalUiParameterBase && id < kNodalPerformanceParameterBase) {
    const auto& spec = kNodalUiManifest[id - kNodalUiParameterBase];
    const auto raw = nodal_patch_clamp(value, static_cast<float>(spec.value_min),
                                       static_cast<float>(spec.value_max));
    n2x::State::SingleDump single{};
    n2x::State::extractSingleFromMulti(single, edited, selected_part);
    if (spec.single_param >= 0) {
      n2x::State::changeDumpParameter(single,
          n2x::State::getOffsetInSingleDump(static_cast<n2x::SingleParam>(spec.single_param)), raw);
    } else if (spec.cc == n2x::CCSync || spec.cc == n2x::CCDistortion) {
      const auto offset = n2x::State::getOffsetInSingleDump(n2x::Sync);
      const auto mask = static_cast<uint8_t>(spec.cc == n2x::CCSync ? 0x01 : 0x10);
      const auto old = n2x::State::unpackNibbles(single, offset);
      n2x::State::packNibbles(single, offset, static_cast<uint8_t>((old & ~mask) | (raw ? mask : 0)));
    } else if (const auto param = nodal_patch_single_param_for_cc(spec.cc)) {
      n2x::State::changeSingleParameter(single, *param, raw);
    } else return false;
    n2x::State::copySingleToMulti(edited, single, selected_part);
  } else if (id >= kNodalPerformanceParameterBase &&
             id < kNodalSelectedPartParameter) {
    const auto& spec = kNodalPerformanceManifest[id - kNodalPerformanceParameterBase];
    if (!nodal_patch_set_performance(edited, spec.route,
          nodal_patch_clamp(value, spec.min_value, spec.max_value))) return false;
  } else if (id == kNodalSelectedPartParameter) {
    n2x::State::setMultiParam(edited, n2x::MultiParam::SelectedChannel, 0,
                              nodal_patch_clamp(value, 0.0f, 3.0f));
  } else if (id == kNodalRingModParameter) {
    n2x::State::SingleDump single{};
    n2x::State::extractSingleFromMulti(single, edited, selected_part);
    const auto offset = n2x::State::getOffsetInSingleDump(n2x::Sync);
    const auto old = n2x::State::unpackNibbles(single, offset);
    n2x::State::packNibbles(single, offset, static_cast<uint8_t>((old & ~uint8_t{0x02}) |
                                                                  (value >= 0.5f ? 0x02 : 0)));
    n2x::State::copySingleToMulti(edited, single, selected_part);
  } else if (id >= kNodalSlotActiveParameterBase && id < kNodalSlotActiveParameterBase + 4) {
    n2x::State::setMultiParam(edited,
      static_cast<n2x::MultiParam>(static_cast<int>(n2x::MultiParam::SlotAChannelActive) +
                                   (id - kNodalSlotActiveParameterBase)),
      0, value >= 0.5f ? 1 : 0);
  } else return false;
  multi = edited;
  return true;
}

} // namespace pulp_importer_native_nodal
