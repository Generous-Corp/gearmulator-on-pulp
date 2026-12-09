#pragma once

#include "nodal_browser_limits.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <cstdlib>
#include <string_view>
#include <vector>

namespace pulp_importer_native_nodal {

using AuProbeBytes = std::vector<uint8_t>;

// Build a valid, synthetic single-program bank from the live emulator dump.
// This keeps the probe independent of proprietary ROM/preset files while still
// exercising the real catalog parser, Browser selection identity, and Store
// overwrite path. The caller must create this before the Cocoa Browser view is
// constructed, because the catalog is intentionally loaded once per process.
inline bool au_probe_write_synthetic_recall_bank(
    const std::filesystem::path& preset_root,
    const AuProbeBytes& device_state,
    uint8_t part,
    uint8_t marker,
    AuProbeBytes& expected_program) {
  constexpr std::size_t header = 6, single_data = 132, multi_size = 715;
  if (part >= 4 || device_state.size() < multi_size) return false;
  const auto bank_path = preset_root / "LocalStorage" / "Recall.syx";
  std::error_code error;
  std::filesystem::create_directories(bank_path.parent_path(), error);
  if (error || std::filesystem::exists(bank_path, error) || error) return false;

  AuProbeBytes program(139, 0);
  std::copy_n(device_state.begin(), header, program.begin());
  program[4] = 0x01; // SingleDumpBankA
  std::copy_n(device_state.begin() + header + part * single_data, single_data,
              program.begin() + header);
  program.back() = device_state[multi_size - 1];
  const auto pack = [&](std::size_t offset, uint8_t value) {
    program[offset] = value & 0x0f;
    program[offset + 1] = (value >> 4) & 0x0f;
  };
  const auto offset = header + 8 * 2;
  // A nonzero marker makes the recall oracle differ from the default state.
  if (offset + 1 >= program.size()) return false;
  pack(offset, marker);
  // Keep a second recalled field untouched by the test edit. This lets the
  // harness prove the queued recall really landed while the newer attack edit
  // wins when both are consumed by the next audio block.
  const auto lfo_offset = header + 21 * 2;
  pack(lfo_offset, static_cast<uint8_t>(marker ^ 0x2d));
  expected_program = std::move(program);
  if (expected_program.size() != 139 || expected_program.front() != 0xf0 ||
      expected_program.back() != 0xf7) return false;

  std::ofstream output(bank_path, std::ios::binary | std::ios::trunc);
  if (!output) return false;
  output.write(reinterpret_cast<const char*>(expected_program.data()),
               static_cast<std::streamsize>(expected_program.size()));
  return output.good();
}

inline bool au_probe_same_payload(const AuProbeBytes& actual,
                                  const AuProbeBytes& expected) {
  constexpr std::size_t header = 6, footer = 1;
  return actual.size() == expected.size() && actual.size() > header + footer &&
         std::equal(actual.begin() + header, actual.end() - footer,
                    expected.begin() + header);
}

} // namespace pulp_importer_native_nodal

bool run_store_recall_probe(NSWindow* window, AudioUnit unit, AudioUnit peer,
                            const pulp_importer_native_nodal::AuProbeBytes& expected_program,
                            const pulp_importer_native_nodal::AuProbeBytes& initial_device) {
  const auto before_peer = class_info(peer);
  const auto& manifest = pulp_importer_native_nodal::kNodalUiManifest;
  const auto attack = std::find_if(manifest.begin(), manifest.end(), [](const auto& spec) {
    return std::string_view(spec.id) == "filter_env_attack";
  });
  if (attack == manifest.end()) return store_fail("recall_attack_manifest");
  // Host parameters of the selected part (A), as a host automates them.
  const auto* attack_param = pulp_importer_native_nodal::nodal_probe_host_parameter(attack->id);
  const auto& performance = pulp_importer_native_nodal::kNodalPerformanceManifest;
  const auto detune = std::find_if(performance.begin(), performance.end(), [](const auto& spec) {
    return std::string_view(spec.id) == "perf_unison_detune";
  });
  if (detune == performance.end()) return store_fail("recall_detune_manifest");
  const auto* detune_param = pulp_importer_native_nodal::nodal_probe_host_parameter(detune->id);
  const auto lfo1 = std::find_if(manifest.begin(), manifest.end(), [](const auto& spec) {
    return std::string_view(spec.id) == "lfo1_rate";
  });
  if (lfo1 == manifest.end()) return store_fail("recall_lfo_manifest");
  const auto* lfo1_param = pulp_importer_native_nodal::nodal_probe_host_parameter(lfo1->id);
  if (!attack_param || !detune_param || !lfo1_param) return store_fail("recall_host_parameter");
  Float32 initial_host = 0.0f;
  if (!pulp_importer_native_nodal::nodal_probe_get(unit, attack_param, initial_host)) return store_fail("recall_initial_host");

  // The click only publishes a patch request. Without an audio block, the
  // serialized emulator state must remain the pre-recall state; accepting a
  // Store result here would falsely claim that a queued recall was applied.
  const auto capture_step = [&](const char* step) {
    const char* dir = std::getenv("PULP_AU_STORE_RECALL_CAPTURE_DIR");
    if (!dir || !*dir) return;
    [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.25]];
    const auto path = std::string(dir) + "/" + step + ".png";
    (void)capture_window(window, path.c_str());
  };
  // The production browser lists every entry unfiltered: the built-in
  // current-edit and current-performance rows, then imported presets in scan
  // order. The isolated preset directory holds only the synthetic Recall
  // bank, so its patch is the first imported preset; its row is the catalog's
  // own browser id for import 0. No source filter is selected: the source
  // tree is not populated by this browser, and the list is not scrolled.
  const auto recall_row = static_cast<int>(pulp_importer_native_nodal::nodal_browser_preset_id(0));
  if (!click_browser_page(window)) return store_fail("recall_browser_click");
  capture_step("1-browser-page");
  if (!click_browser(window, recall_row)) return store_fail("recall_browser_click");
  capture_step("2-row-clicked");
  [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.35]];
  const bool still_pending = class_info_device_bytes(class_info(unit)) == initial_device;
  Float32 pending_host = 0.0f;
  if (!pulp_importer_native_nodal::nodal_probe_get(unit, attack_param, pending_host)) return store_fail("recall_pending_host");
  const bool pending_value_unchanged = std::abs(pending_host - initial_host) < 0.001f;

  // One block drains the queued Browser request. This separates UI-pending
  // from worker-applied recall before testing a newer edit at the next block.
  if (!pump_silent(unit, 1)) return store_fail("recall_render");
  const auto recalled_device = class_info_device_bytes(class_info(unit));
  if (recalled_device.size() < 715) return store_fail("recall_device_size");
  const auto lfo_offset = std::size_t{6} + 21 * 2;
  const auto recalled_lfo = static_cast<uint8_t>(recalled_device[lfo_offset] |
                                                 (recalled_device[lfo_offset + 1] << 4));
  const bool recalled = recalled_lfo == static_cast<uint8_t>(91 ^ 0x2d);
  Float32 recalled_host = 0.0f;
  if (!pulp_importer_native_nodal::nodal_probe_get(unit, attack_param, recalled_host)) return store_fail("recall_applied_host");
  Float32 recalled_lfo_host = 0.0f;
  if (!pulp_importer_native_nodal::nodal_probe_get(unit, lfo1_param, recalled_lfo_host)) return store_fail("recall_lfo_applied_host");
  const bool feedback_pending = std::abs(recalled_lfo_host - static_cast<Float32>(91 ^ 0x2d)) > 0.001f;
  constexpr Float32 edited_attack = 41.0f;
  if (!pulp_importer_native_nodal::nodal_probe_set(unit, attack_param, edited_attack)) return store_fail("recall_postapply_edit");
  if (!pump_silent(unit, 1)) return store_fail("recall_render");
  Float32 edited_host = 0.0f;
  if (!pulp_importer_native_nodal::nodal_probe_get(unit, attack_param, edited_host)) return store_fail("recall_edit_host");
  const bool edit_won_after_recall = std::abs(edited_host - edited_attack) < 0.001f;
  if (!pulp_importer_native_nodal::nodal_probe_get(unit, lfo1_param, recalled_lfo_host)) return store_fail("recall_lfo_feedback_host");
  const bool lfo_recall_visible = std::abs(recalled_lfo_host - static_cast<Float32>(91 ^ 0x2d)) < 0.001f;
  std::printf("AU_RECALL_FEEDBACK worker_recalled=%d feedback_pending=%d "
      "edited=%.0f observed=%.0f recalled_lfo=%.0f edit_preserved=%d\n",
      recalled ? 1 : 0, feedback_pending ? 1 : 0, edited_attack, edited_host,
      recalled_lfo_host, edit_won_after_recall ? 1 : 0);
  if (!recalled || !feedback_pending) return store_fail("recall_feedback_precondition");

  Float32 initial_detune = 0.0f;
  if (!pulp_importer_native_nodal::nodal_probe_get(unit, detune_param, initial_detune)) return store_fail("recall_initial_detune");

  // Detune intentionally remains audio-idle. The Store path must capture this
  // newest AU host value even though no render follows the edit.
  auto expected_saved = expected_program;
  auto edited_single = expected_saved;
  const auto attack_offset = std::size_t{6} + 8 * 2;
  edited_single[attack_offset] = static_cast<uint8_t>(edited_attack) & 0x0f;
  edited_single[attack_offset + 1] = static_cast<uint8_t>(edited_attack) >> 4;
  expected_saved = edited_single;
  constexpr Float32 edited_detune = 7.0f;
  if (!pulp_importer_native_nodal::nodal_probe_set(unit, detune_param, edited_detune)) return store_fail("recall_idle_detune");

  // The Program Store proves the recalled single patch is the selected
  // identity. The Performance Store then proves the same newest edit and the
  // independent global Detune edit survive in the complete payload.
  auto expected_performance = recalled_device;
  expected_performance.resize(715);
  std::copy(edited_single.begin() + 6, edited_single.end() - 1,
            expected_performance.begin() + 6);
  constexpr std::size_t detune_offset = 6 + 313 * 2;
  expected_performance[detune_offset] = static_cast<uint8_t>(edited_detune) & 0x0f;
  expected_performance[detune_offset + 1] = static_cast<uint8_t>(edited_detune) >> 4;

  const auto* directory = std::getenv("PULP_NODAL_PRESET_DIR");
  if (!directory || !*directory) return store_fail("recall_requires_preset_dir");
  const auto bank = std::filesystem::path(directory) / "LocalStorage" / "Recall.syx";
  auto await_payload = [&](const pulp_importer_native_nodal::AuProbeBytes& expected) {
    for (int i = 0; i < 100; ++i) {
      [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
      const auto current = read_store_bank(bank);
      if (pulp_importer_native_nodal::au_probe_same_payload(current, expected)) return true;
    }
    return false;
  };
  if (!choose_store_action(window, 0) || !await_payload(expected_saved))
    return store_fail("recall_store_overwrite");
  const auto saved = read_store_bank(bank);
  const bool newest_edit_saved = pulp_importer_native_nodal::au_probe_same_payload(saved, expected_saved);
  if (!newest_edit_saved || !choose_store_action(window, 2) || !await_payload(expected_performance))
    return store_fail("recall_store_performance");
  const auto saved_performance = read_store_bank(bank);
  const bool detune_edit_saved = pulp_importer_native_nodal::au_probe_same_payload(
      saved_performance, expected_performance);
  const bool peer_isolated = before_peer == class_info(peer);
  std::printf("AU_STORE_RECALL PASS=%d recall_queued_before_render=%d "
              "pending_host_unchanged=%d recall_applied_after_render=%d "
              "edit_won_after_recall=%d lfo_recall_visible=%d newest_edit_saved=%d detune_edit_saved=%d peer_isolated=%d\n",
              (still_pending && pending_value_unchanged && recalled && edit_won_after_recall &&
               lfo_recall_visible &&
               newest_edit_saved && detune_edit_saved && peer_isolated) ? 1 : 0,
              still_pending ? 1 : 0, pending_value_unchanged ? 1 : 0,
              recalled ? 1 : 0, edit_won_after_recall ? 1 : 0,
              lfo_recall_visible ? 1 : 0,
              newest_edit_saved ? 1 : 0, detune_edit_saved ? 1 : 0,
              peer_isolated ? 1 : 0);
  return still_pending && pending_value_unchanged && recalled && edit_won_after_recall &&
         lfo_recall_visible &&
         newest_edit_saved && detune_edit_saved && peer_isolated;
}

