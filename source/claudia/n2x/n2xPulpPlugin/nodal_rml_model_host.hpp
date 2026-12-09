#pragma once

#include "nodal_rml_host_access.hpp"

#include <pulp/view/rmlui_backend.hpp>

#include <cmath>
#include <string>
#include <string_view>

namespace pulp_importer_native_nodal {

// Adapts the authoritative Nodal product projection to Pulp's renderer-neutral
// RmlUi model seam. Missing snapshots and unknown fields fail closed; writes
// remain routed through NodalRmlHostAccess and therefore retain worker/DSP
// admission and stale-selection checks.
class NodalRmlModelHost final : public pulp::view::rmlui::ModelHost {
public:
  explicit NodalRmlModelHost(NodalRmlHostAccess &access) : access_(access) {}

  void set_patch_manager_page(const NodalRmlPatchManagerPage* page) { patch_manager_page_ = page; }

  pulp::view::rmlui::Status read(std::string_view field,
                                 pulp::view::rmlui::ModelValue &out) override {
    if (field == "patchRows") {
      // the patch manager page's list owns the rows (from the patch database)
      out = pulp::view::rmlui::ModelValue::string_value(patch_manager_page_ ? "[]" : browser_rows_json());
      return pulp::view::rmlui::Status::ok;
    }
    // with the patch manager page attached, its info panel and status own these fields
    if (patch_manager_page_) {
      if (const auto* value = patch_manager_page_->model_field(field))
        return text(out, *value);
    }
    const auto snapshot = access_.rml_snapshot();
    // Performance controls are StateStore-backed and remain readable while
    // the browser has no selected patch. Keep that source behavior available
    // without manufacturing a main-page snapshot.
    if (!snapshot) {
      if (const auto parameter = value_field_parameter(field);
          !parameter.empty()) {
        if (const auto value = access_.rml_read_parameter(parameter)) {
          out = pulp::view::rmlui::ModelValue::number_value(*value);
          return pulp::view::rmlui::Status::ok;
        }
      }
      return pulp::view::rmlui::Status::rejected;
    }
    const auto number = [&](int value) {
      out = pulp::view::rmlui::ModelValue::number_value(value);
      return pulp::view::rmlui::Status::ok;
    };
    const auto number_field = [&](std::string_view name, int value) {
      return field == name ? number(value)
                           : pulp::view::rmlui::Status::rejected;
    };
    // During the ARP/LFO toggle the StateStore write is synchronous while the
    // emulator feedback snapshot is published on the next audio block. Read
    // this selector from the host-facing authority so a stale worker snapshot
    // cannot briefly flip the authored conditional panel back to the opposite
    // mode.
    if (field == "Lfo2Dest_value") {
      if (const auto value = access_.rml_read_parameter("Lfo2Dest"))
        return number(*value);
    }
    if (field == "part")
      return number(snapshot->part);
    for (const auto [name, value] :
         {std::pair{"Lfo2Dest_value", snapshot->lfo2_dest_value},
          std::pair{"Cutoff_value", snapshot->cutoff_value},
          std::pair{"Osc2Pitch_value", snapshot->osc2_pitch_value},
          std::pair{"Osc1Waveform_value", snapshot->osc1_waveform_value},
          std::pair{"OctaveShift_value", snapshot->octave_shift_value},
          std::pair{"ArpRange_value", snapshot->arp_range_value},
          std::pair{"FilterEnvA_value", snapshot->filter_env_attack_value},
          std::pair{"Lfo1Rate_value", snapshot->lfo1_rate_value},
          std::pair{"Lfo1Waveform_value", snapshot->lfo1_waveform_value},
          std::pair{"Lfo1Dest_value", snapshot->lfo1_dest_value},
          std::pair{"Resonance_value", snapshot->resonance_value},
          std::pair{"FilterType_value", snapshot->filter_type_value},
          std::pair{"FilterEnvAmount_value", snapshot->filter_env_amount_value},
          std::pair{"Sync_value", snapshot->sync_value},
          std::pair{"AmpEnvA_value", snapshot->amp_env_a_value},
          std::pair{"AmpEnvD_value", snapshot->amp_env_d_value},
          std::pair{"AmpEnvS_value", snapshot->amp_env_s_value},
          std::pair{"AmpEnvR_value", snapshot->amp_env_r_value},
          std::pair{"FilterEnvD_value", snapshot->filter_env_d_value},
          std::pair{"FilterEnvS_value", snapshot->filter_env_s_value},
          std::pair{"FilterEnvR_value", snapshot->filter_env_r_value},
          std::pair{"ModEnvA_value", snapshot->mod_env_a_value},
          std::pair{"ModEnvD_value", snapshot->mod_env_d_value},
          std::pair{"ModEnvLevel_value", snapshot->mod_env_level_value},
          std::pair{"Lfo2Rate_value", snapshot->lfo2_rate_value},
          std::pair{"Lfo1Level_value", snapshot->lfo1_level_value},
          std::pair{"Osc2Waveform_value", snapshot->osc2_waveform_value},
          std::pair{"Osc2PitchFine_value", snapshot->osc2_pitch_fine_value},
          std::pair{"FmDepth_value", snapshot->fm_depth_value},
          std::pair{"PulseWidth_value", snapshot->pulse_width_value},
          std::pair{"Mix_value", snapshot->mix_value},
          std::pair{"Gain_value", snapshot->gain_value},
          std::pair{"FilterKeytrack_value", snapshot->filter_keytrack_value},
          std::pair{"FilterVelocity_value", snapshot->filter_velocity_value},
          std::pair{"Distortion_value", snapshot->distortion_value},
          std::pair{"Auto_value", snapshot->auto_value},
          std::pair{"ModEnvDest_value", snapshot->mod_env_dest_value},
          std::pair{"Osc2Keytrack_value", snapshot->osc2_keytrack_value},
          std::pair{"Portamento_value", snapshot->portamento_value},
          std::pair{"VoiceMode_value", snapshot->voice_mode_value},
          std::pair{"Unison_value", snapshot->unison_value},
          std::pair{"ModwheelDest_value", snapshot->modwheel_dest_value}}) {
      const auto status = number_field(name, value);
      if (status == pulp::view::rmlui::Status::ok)
        return status;
    }
    if (field == "Lfo2Dest_value")
      return number(snapshot->lfo2_dest_value);
    if (field == "Lfo2Dest_text") {
      out = pulp::view::rmlui::ModelValue::string_value(
          std::to_string(snapshot->lfo2_dest_value));
      return pulp::view::rmlui::Status::ok;
    }
    // Keep the model seam extensible for the source performance page. The
    // processor's rml_read_parameter() is the authoritative typed allowlist;
    // using it here avoids duplicating the 71-entry performance manifest in
    // this renderer adapter while still rejecting unknown fields.
    if (const auto parameter = value_field_parameter(field);
        !parameter.empty()) {
      if (const auto value = access_.rml_read_parameter(parameter))
        return number(*value);
    }
    if (field == "patchName")
      return text(out, snapshot->patch_name);
    if (field == "patchDatasource")
      return text(out, snapshot->patch_datasource);
    if (field == "patchCategories")
      return text(out, snapshot->patch_categories);
    if (field == "patchTags")
      return text(out, snapshot->patch_tags);
    if (field == "status")
      return text(out, snapshot->status);
    return pulp::view::rmlui::Status::rejected;
  }

  pulp::view::rmlui::Status
  write(std::string_view field,
        const pulp::view::rmlui::ModelValue &value) override {
    if (value.kind != pulp::view::rmlui::ModelValue::Kind::number ||
        !std::isfinite(value.number) || value.number < -2147483648.0 ||
        value.number > 2147483647.0)
      return pulp::view::rmlui::Status::rejected;
    const auto parameter = parameter_name(field);
    const auto resolved = parameter.empty() ? value_field_parameter(field)
                                            : parameter;
    if (resolved.empty())
      return pulp::view::rmlui::Status::rejected;
    return access_.rml_write_parameter(
               resolved, static_cast<int>(std::lround(value.number)))
               ? pulp::view::rmlui::Status::ok
               : pulp::view::rmlui::Status::rejected;
  }

private:
  const NodalRmlPatchManagerPage* patch_manager_page_ = nullptr;

  static std::string json_escape(std::string_view value) {
    std::string result;
    result.reserve(value.size() + 2);
    for (const auto ch : value) {
      switch (ch) {
        case '\\': result += "\\\\"; break;
        case '"': result += "\\\""; break;
        case '\n': result += "\\n"; break;
        case '\r': result += "\\r"; break;
        case '\t': result += "\\t"; break;
        default: result += ch; break;
      }
    }
    return result;
  }

  std::string browser_rows_json() const {
    const auto catalog = access_.rml_browser_catalog();
    std::string result = "[";
    for (std::size_t i = 0; i < catalog.rows.size(); ++i) {
      if (i != 0) result += ',';
      const auto& row = catalog.rows[i];
      result += "{\"row\":" + std::to_string(row.row) +
                ",\"name\":\"" + json_escape(row.name) +
                "\",\"datasource\":\"" + json_escape(row.datasource) +
                "\",\"categories\":\"" + json_escape(row.categories) +
                "\",\"tags\":\"" + json_escape(row.tags) +
                "\",\"performance\":" + (row.performance ? "true" : "false") + "}";
    }
    result += ']';
    return result;
  }

  static std::string_view value_field_parameter(std::string_view field) {
    constexpr std::string_view suffix = "_value";
    if (field.size() <= suffix.size() ||
        field.substr(field.size() - suffix.size()) != suffix)
      return {};
    return field.substr(0, field.size() - suffix.size());
  }

  static pulp::view::rmlui::Status text(pulp::view::rmlui::ModelValue &out,
                                        const std::string &value) {
    out = pulp::view::rmlui::ModelValue::string_value(value);
    return pulp::view::rmlui::Status::ok;
  }

  static std::string_view parameter_name(std::string_view field) {
    if (field == "Lfo2Dest_value")
      return "Lfo2Dest";
    if (field == "Cutoff_value")
      return "Cutoff";
    if (field == "Osc2Pitch_value")
      return "Osc2Pitch";
    if (field == "Osc1Waveform_value")
      return "Osc1Waveform";
    if (field == "OctaveShift_value")
      return "OctaveShift";
    if (field == "ArpRange_value")
      return "ArpRange";
    if (field == "FilterEnvA_value")
      return "FilterEnvA";
    if (field == "Lfo1Rate_value")
      return "Lfo1Rate";
    if (field == "Lfo1Waveform_value")
      return "Lfo1Waveform";
    if (field == "Lfo1Dest_value")
      return "Lfo1Dest";
    if (field == "Resonance_value")
      return "Resonance";
    if (field == "FilterType_value")
      return "FilterType";
    if (field == "FilterEnvAmount_value")
      return "FilterEnvAmount";
    if (field == "Sync_value")
      return "Sync";
    if (field == "AmpEnvA_value")
      return "AmpEnvA";
    if (field == "AmpEnvD_value")
      return "AmpEnvD";
    if (field == "AmpEnvS_value")
      return "AmpEnvS";
    if (field == "AmpEnvR_value")
      return "AmpEnvR";
    if (field == "FilterEnvD_value")
      return "FilterEnvD";
    if (field == "FilterEnvS_value")
      return "FilterEnvS";
    if (field == "FilterEnvR_value")
      return "FilterEnvR";
    if (field == "ModEnvA_value")
      return "ModEnvA";
    if (field == "ModEnvD_value")
      return "ModEnvD";
    if (field == "ModEnvLevel_value")
      return "ModEnvLevel";
    if (field == "Lfo2Rate_value")
      return "Lfo2Rate";
    if (field == "Lfo1Level_value")
      return "Lfo1Level";
    if (field == "Osc2Waveform_value")
      return "Osc2Waveform";
    if (field == "Osc2PitchFine_value")
      return "Osc2PitchFine";
    if (field == "FmDepth_value")
      return "FmDepth";
    if (field == "PulseWidth_value")
      return "PulseWidth";
    if (field == "Mix_value")
      return "Mix";
    if (field == "Gain_value")
      return "Gain";
    if (field == "FilterKeytrack_value")
      return "FilterKeytrack";
    if (field == "FilterVelocity_value")
      return "FilterVelocity";
    if (field == "Distortion_value")
      return "Distortion";
    if (field == "Auto_value")
      return "Auto";
    if (field == "ModEnvDest_value")
      return "ModEnvDest";
    if (field == "Osc2Keytrack_value")
      return "Osc2Keytrack";
    if (field == "Portamento_value")
      return "Portamento";
    if (field == "VoiceMode_value")
      return "VoiceMode";
    if (field == "Unison_value")
      return "Unison";
    if (field == "ModwheelDest_value")
      return "ModwheelDest";
    return {};
  }

  NodalRmlHostAccess &access_;
};

} // namespace pulp_importer_native_nodal
