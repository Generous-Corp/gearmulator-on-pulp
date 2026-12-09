#pragma once

#include "nodal_preset_catalog.hpp"
#include "nodal_store_menu.hpp"
#include "n2xLib/n2xstate.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace pulp_importer_native_nodal {

// Adapter-neutral, read-only projection of the real n2x state used by a future
// RmlUi data-model adapter.  This type deliberately contains no renderer or
// Framework types.  An absent result is a hard failure: callers must not install
// synthetic/default values into an external product data model.
struct NodalProductModelSnapshot final {
  uint8_t part = 0;
  int lfo2_dest_value = 0;
  int cutoff_value = 0;
  int osc2_pitch_value = 0;
  int osc1_waveform_value = 0;
  int octave_shift_value = 0;
  int arp_range_value = 0;
  int filter_env_attack_value = 0;
  int lfo1_rate_value = 0;
  int lfo1_waveform_value = 0;
  int lfo1_dest_value = 0;
  int resonance_value = 0;
  int filter_type_value = 0;
  int filter_env_amount_value = 0;
  int sync_value = 0;
  int amp_env_a_value = 0;
  int amp_env_d_value = 0;
  int amp_env_s_value = 0;
  int amp_env_r_value = 0;
  int filter_env_d_value = 0;
  int filter_env_s_value = 0;
  int filter_env_r_value = 0;
  int mod_env_a_value = 0;
  int mod_env_d_value = 0;
  int mod_env_level_value = 0;
  int lfo2_rate_value = 0;
  int lfo1_level_value = 0;
  int osc2_waveform_value = 0;
  int osc2_pitch_fine_value = 0;
  int fm_depth_value = 0;
  int pulse_width_value = 0;
  int mix_value = 0;
  int gain_value = 0;
  int filter_keytrack_value = 0;
  int filter_velocity_value = 0;
  int distortion_value = 0;
  int auto_value = 0;
  int mod_env_dest_value = 0;
  int osc2_keytrack_value = 0;
  int portamento_value = 0;
  int voice_mode_value = 0;
  int unison_value = 0;
  int modwheel_dest_value = 0;
  std::string patch_name;
  std::string patch_datasource;
  std::string patch_categories;
  std::string patch_tags;
  std::string status;
  bool patch_performance = false;
  NodalStoreSelectionKind patch_selection_kind =
      NodalStoreSelectionKind::LocalStorage;
  bool patch_overwrite_allowed = false;
  std::vector<uint8_t> selected_identity;
};

inline std::string nodal_join_model_labels(const std::vector<std::string>& labels) {
  std::string joined;
  for (const auto& label : labels) {
    if (label.empty()) continue;
    if (!joined.empty()) joined += ", ";
    joined += label;
  }
  return joined;
}

// Build the product model from the authoritative serialized device state and
// the instance-owned PatchManager selection.  The state is copied into the
// fixed-size n2x dump before any reads; no fallback fixture or guessed value is
// ever introduced.  Selection identity is validated independently so a stale
// browser row cannot make the UI report a patch that was not selected.
inline std::optional<NodalProductModelSnapshot> nodal_product_model_snapshot(
    std::span<const uint8_t> global_state, uint8_t part,
    const std::optional<NodalStoreSelection>& selected) {
  if (part >= 4 || global_state.size() < n2x::g_multiDumpSize || !selected)
    return std::nullopt;

  std::vector<uint8_t> state(global_state.begin(),
                             global_state.begin() + n2x::g_multiDumpSize);
  if (!n2x::State::isMultiDump(state) || !nodal_valid_preset_dump(state)) {
    return std::nullopt;
  }

  const auto& selection = *selected;
  if (selection.kind == NodalStoreSelectionKind::Deselected)
    return std::nullopt;
  // A non-file source must publish its display name explicitly. Do not invent
  // a datasource from the patch label when a browser row has no source.
  if (selection.path.empty() && selection.datasource.empty())
    return std::nullopt;
  const auto& identity = selection.patch.identity;
  if (selection.patch.name.empty() || !nodal_valid_preset_dump(identity)) {
    return std::nullopt;
  }

  const bool identity_performance = n2x::State::isMultiDump(identity);
  if (identity_performance != selection.patch.performance ||
      identity.size() <= n2x::IdxMsgSpec ||
      identity[n2x::IdxMsgSpec] != selection.patch.program) {
    return std::nullopt;
  }

  n2x::State::MultiDump multi{};
  std::copy_n(state.begin(), n2x::g_multiDumpSize, multi.begin());
  n2x::State::SingleDump single{};
  n2x::State::extractSingleFromMulti(single, multi, part);
  const auto destination = n2x::State::getSingleParam(single, n2x::Lfo2Dest, 0);
  const auto cutoff = n2x::State::getSingleParam(single, n2x::Cutoff, 0);
  const auto osc2_pitch = n2x::State::getSingleParam(single, n2x::O2Pitch, 0);
  const auto osc1_waveform = n2x::State::getSingleParam(single, n2x::O1Waveform, 0);
  const auto octave_shift = n2x::State::getSingleParam(single, n2x::OctaveShift, 0);
  const auto arp_range = n2x::State::getSingleParam(single, n2x::ArpRange, 0);
  const auto filter_env_attack = n2x::State::getSingleParam(single, n2x::FilterEnvA, 0);
  const auto lfo1_rate = n2x::State::getSingleParam(single, n2x::Lfo1Rate, 0);
  const auto lfo1_waveform = n2x::State::getSingleParam(single, n2x::Lfo1Waveform, 0);
  const auto lfo1_dest = n2x::State::getSingleParam(single, n2x::Lfo1Dest, 0);
  const auto resonance = n2x::State::getSingleParam(single, n2x::Resonance, 0);
  const auto filter_type = n2x::State::getSingleParam(single, n2x::FilterType, 0);
  const auto filter_env_amount = n2x::State::getSingleParam(single, n2x::FilterEnvAmount, 0);
  const auto sync = n2x::State::getSingleParam(single, n2x::Sync, 0);
  const auto amp_env_a = n2x::State::getSingleParam(single, n2x::AmpEnvA, 0);
  const auto amp_env_d = n2x::State::getSingleParam(single, n2x::AmpEnvD, 0);
  const auto amp_env_s = n2x::State::getSingleParam(single, n2x::AmpEnvS, 0);
  const auto amp_env_r = n2x::State::getSingleParam(single, n2x::AmpEnvR, 0);
  const auto filter_env_d = n2x::State::getSingleParam(single, n2x::FilterEnvD, 0);
  const auto filter_env_s = n2x::State::getSingleParam(single, n2x::FilterEnvS, 0);
  const auto filter_env_r = n2x::State::getSingleParam(single, n2x::FilterEnvR, 0);
  const auto mod_env_a = n2x::State::getSingleParam(single, n2x::ModEnvA, 0);
  const auto mod_env_d = n2x::State::getSingleParam(single, n2x::ModEnvD, 0);
  const auto mod_env_level = n2x::State::getSingleParam(single, n2x::ModEnvLevel, 0);
  const auto lfo2_rate = n2x::State::getSingleParam(single, n2x::Lfo2Rate, 0);
  const auto lfo1_level = n2x::State::getSingleParam(single, n2x::Lfo1Level, 0);
  const auto osc2_waveform = n2x::State::getSingleParam(single, n2x::O2Waveform, 0);
  const auto osc2_pitch_fine = n2x::State::getSingleParam(single, n2x::O2PitchFine, 0);
  const auto fm_depth = n2x::State::getSingleParam(single, n2x::FmDepth, 0);
  const auto pulse_width = n2x::State::getSingleParam(single, n2x::PW, 0);
  const auto mix = n2x::State::getSingleParam(single, n2x::Mix, 0);
  const auto gain = n2x::State::getSingleParam(single, n2x::Gain, 0);
  const auto filter_keytrack = n2x::State::getSingleParam(single, n2x::FilterKeytrack, 0);
  const auto filter_velocity = n2x::State::getSingleParam(single, n2x::FilterVelocity, 0);
  const auto distortion_packed = n2x::State::getSingleParam(single, n2x::Distortion, 0);
  const auto auto_value = n2x::State::getSingleParam(single, n2x::Auto, 0);
  const auto mod_env_dest = n2x::State::getSingleParam(single, n2x::ModEnvDest, 0);
  const auto osc2_keytrack = n2x::State::getSingleParam(single, n2x::O2Keytrack, 0);
  const auto portamento = n2x::State::getSingleParam(single, n2x::Portamento, 0);
  const auto voice_mode = n2x::State::getSingleParam(single, n2x::VoiceMode, 0);
  const auto unison = n2x::State::getSingleParam(single, n2x::Unison, 0);
  const auto modwheel_dest = n2x::State::getSingleParam(single, n2x::ModWheelDest, 0);
  if (destination > 8 || cutoff > 127 || osc2_pitch > 127 ||
      osc1_waveform > 127 || octave_shift > 127 || arp_range > 127 ||
      filter_env_attack > 127 || lfo1_rate > 127 || lfo1_waveform > 127 ||
      lfo1_dest > 127 || resonance > 127 || filter_type > 127 ||
      filter_env_amount > 127 || sync > 127 || amp_env_a > 127 ||
      amp_env_d > 127 || amp_env_s > 127 || amp_env_r > 127 ||
      filter_env_d > 127 || filter_env_s > 127 || filter_env_r > 127 ||
      mod_env_a > 127 || mod_env_d > 127 || mod_env_level > 127 ||
      lfo2_rate > 127 || lfo1_level > 127 || osc2_waveform > 127 ||
      osc2_pitch_fine > 127 || fm_depth > 127 || pulse_width > 127 ||
      mix > 127 || gain > 127 || filter_keytrack > 127 ||
      filter_velocity > 127 || distortion_packed > 255 || auto_value > 127 ||
      mod_env_dest > 127 || osc2_keytrack > 127 || portamento > 127 ||
      voice_mode > 127 || unison > 127 || modwheel_dest > 127)
    return std::nullopt;

  // Derive browser metadata from the selected identity.  The selection name
  // remains authoritative (it may be supplied by a user bank), while tags and
  // category are computed from the real dump bytes exactly as the native
  // browser does.
  const auto derived = nodal_make_preset(identity, selection.path,
                                          selection.path.string());
  if (derived.sysex.empty()) return std::nullopt;

  NodalProductModelSnapshot snapshot;
  snapshot.part = part;
  snapshot.lfo2_dest_value = static_cast<int>(destination);
  snapshot.cutoff_value = static_cast<int>(cutoff);
  snapshot.osc2_pitch_value = static_cast<int>(osc2_pitch);
  snapshot.osc1_waveform_value = static_cast<int>(osc1_waveform);
  snapshot.octave_shift_value = static_cast<int>(octave_shift);
  snapshot.arp_range_value = static_cast<int>(arp_range);
  snapshot.filter_env_attack_value = static_cast<int>(filter_env_attack);
  snapshot.lfo1_rate_value = static_cast<int>(lfo1_rate);
  snapshot.lfo1_waveform_value = static_cast<int>(lfo1_waveform);
  snapshot.lfo1_dest_value = static_cast<int>(lfo1_dest);
  snapshot.resonance_value = static_cast<int>(resonance);
  snapshot.filter_type_value = static_cast<int>(filter_type);
  snapshot.filter_env_amount_value = static_cast<int>(filter_env_amount);
  snapshot.sync_value = static_cast<int>(sync & 0x01);
  snapshot.amp_env_a_value = static_cast<int>(amp_env_a);
  snapshot.amp_env_d_value = static_cast<int>(amp_env_d);
  snapshot.amp_env_s_value = static_cast<int>(amp_env_s);
  snapshot.amp_env_r_value = static_cast<int>(amp_env_r);
  snapshot.filter_env_d_value = static_cast<int>(filter_env_d);
  snapshot.filter_env_s_value = static_cast<int>(filter_env_s);
  snapshot.filter_env_r_value = static_cast<int>(filter_env_r);
  snapshot.mod_env_a_value = static_cast<int>(mod_env_a);
  snapshot.mod_env_d_value = static_cast<int>(mod_env_d);
  snapshot.mod_env_level_value = static_cast<int>(mod_env_level);
  snapshot.lfo2_rate_value = static_cast<int>(lfo2_rate);
  snapshot.lfo1_level_value = static_cast<int>(lfo1_level);
  snapshot.osc2_waveform_value = static_cast<int>(osc2_waveform);
  snapshot.osc2_pitch_fine_value = static_cast<int>(osc2_pitch_fine);
  snapshot.fm_depth_value = static_cast<int>(fm_depth);
  snapshot.pulse_width_value = static_cast<int>(pulse_width);
  snapshot.mix_value = static_cast<int>(mix);
  snapshot.gain_value = static_cast<int>(gain);
  snapshot.filter_keytrack_value = static_cast<int>(filter_keytrack);
  snapshot.filter_velocity_value = static_cast<int>(filter_velocity);
  snapshot.distortion_value = static_cast<int>((distortion_packed >> 4) & 0x01);
  snapshot.auto_value = static_cast<int>(auto_value);
  snapshot.mod_env_dest_value = static_cast<int>(mod_env_dest);
  snapshot.osc2_keytrack_value = static_cast<int>(osc2_keytrack);
  snapshot.portamento_value = static_cast<int>(portamento);
  snapshot.voice_mode_value = static_cast<int>(voice_mode);
  snapshot.unison_value = static_cast<int>(unison);
  snapshot.modwheel_dest_value = static_cast<int>(modwheel_dest);
  snapshot.patch_name = selection.patch.name;
  // Gearmulator Info::setPatch displays a source name, not an absolute file
  // path: local/ROM/folder sources use their source name, while imported
  // files use the basename.  The adapter may provide the exact display text;
  // the bounded fallback keeps old selections faithful and deterministic.
  if (!selection.datasource.empty()) {
    snapshot.patch_datasource = selection.datasource;
  } else if (selection.kind == NodalStoreSelectionKind::ImportedFile) {
    snapshot.patch_datasource = selection.path.filename().string();
  } else if (!selection.path.empty()) {
    snapshot.patch_datasource = selection.path.stem().string();
  } else {
    snapshot.patch_datasource = selection.patch.name;
  }
  snapshot.patch_categories = selection.categories.empty()
      ? nodal_join_model_labels(derived.categories)
      : nodal_join_model_labels(selection.categories);
  snapshot.patch_tags = selection.tags.empty()
      ? nodal_join_model_labels(derived.tags)
      : nodal_join_model_labels(selection.tags);
  snapshot.status = "selected";
  snapshot.patch_performance = identity_performance;
  snapshot.patch_selection_kind = selection.kind;
  snapshot.patch_overwrite_allowed = selection.overwrite_allowed &&
      selection.kind == NodalStoreSelectionKind::LocalStorage;
  snapshot.selected_identity = identity;
  return snapshot;
}

} // namespace pulp_importer_native_nodal
