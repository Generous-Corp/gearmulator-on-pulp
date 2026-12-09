#pragma once
// Routing between the host-visible parameter surface and the editor's store
// parameters. Header-only and free of emulator types so probes can resolve
// the host parameter an editor control lands on.
#include "nodal_host_surface.hpp"
#include "nodal_performance_manifest.hpp"
#include "nodal_ui_manifest.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace pulp_importer_native_nodal {

// How a host-visible parameter reaches the emulator. Part parameters of the
// selected part, and the performance values the editor owns, are written
// through the editor's own store parameter so a single admission path (and
// its revision ledger) applies them. Part parameters of other parts are
// lowered to explicit-part controls; multi parameters the editor does not own
// are written straight into the multi dump.
struct NodalHostRoute {
  enum class Kind : uint8_t { None, Ui, Ring, Performance, SelectedPart, SlotActive, OutMode, Multi };
  Kind kind = Kind::None;
  uint16_t index = 0;
};

// Explicit performance routes for multi parameters without an editor control.
// Kept above the established 0..76 range; value is 128 + (multi index - 264).
inline constexpr uint8_t kNodalMultiRouteBase = 128;

struct NodalHostRouting {
  std::array<NodalHostRoute, kNodalHostSurface.size()> routes{};
  std::array<std::array<int16_t, 4>, kNodalUiManifest.size()> of_ui{};
  std::array<int16_t, kNodalPerformanceManifest.size()> of_performance{};
  std::array<int16_t, 4> of_ring{}, of_slot_active{};
  int16_t of_selected_part = -1, of_out_mode = -1;
  std::size_t unrouted = 0;

  NodalHostRouting() {
    for (auto& row : of_ui) row.fill(-1);
    of_performance.fill(-1);
    of_ring.fill(-1);
    of_slot_active.fill(-1);
    const auto performance_index = [](std::string_view route) -> int {
      for (std::size_t i = 0; i < kNodalPerformanceManifest.size(); ++i)
        if (route == kNodalPerformanceManifest[i].route) return static_cast<int>(i);
      return -1;
    };
    for (std::size_t k = 0; k < kNodalHostSurface.size(); ++k) {
      const auto& spec = kNodalHostSurface[k];
      auto& route = routes[k];
      const auto slot = static_cast<int16_t>(k);
      if (spec.part < 4) {
        if (spec.source == "RingMod") {
          route = {NodalHostRoute::Kind::Ring, 0};
          of_ring[spec.part] = slot;
          continue;
        }
        const bool sensitivity = spec.source_index >= 25 && spec.source_index <= 49;
        bool forward = false;
        for (std::size_t m = 0; m < kNodalUiManifest.size(); ++m) {
          const auto& ui = kNodalUiManifest[m];
          const bool match = sensitivity ? ui.single_param == spec.source_index
                                         : (ui.single_param < 0 && spec.cc != 0 && ui.cc == spec.cc);
          if (!match) continue;
          // Every editor alias of the same source byte mirrors back to it;
          // writes use the first (authored) control.
          of_ui[m][spec.part] = slot;
          if (!forward) route = {NodalHostRoute::Kind::Ui, static_cast<uint16_t>(m)};
          forward = true;
        }
        if (!forward) ++unrouted;
        continue;
      }
      const int index = spec.source_index;
      const char suffix = static_cast<char>('a' + (index - 264) % 4);
      const auto quad = [&](int base, const char* prefix) -> bool {
        if (index < base || index >= base + 4) return false;
        const auto found = performance_index(std::string(prefix) + suffix);
        if (found < 0) return false;
        route = {NodalHostRoute::Kind::Performance, static_cast<uint16_t>(found)};
        of_performance[static_cast<std::size_t>(found)] = slot;
        return true;
      };
      const auto single = [&](const char* name) -> bool {
        const auto found = performance_index(name);
        if (found < 0) return false;
        route = {NodalHostRoute::Kind::Performance, static_cast<uint16_t>(found)};
        of_performance[static_cast<std::size_t>(found)] = slot;
        return true;
      };
      bool mapped = quad(264, "midi_channel_") || quad(268, "lfo1_sync_") ||
          quad(272, "lfo2_sync_") || quad(276, "filter_trigger_") ||
          quad(280, "filter_trigger_midi_channel_") || quad(284, "filter_trigger_note_") ||
          quad(288, "amp_trigger_") || quad(292, "amp_trigger_midi_channel_") ||
          quad(296, "amp_trigger_note_") || quad(300, "morph_trigger_") ||
          quad(304, "morph_trigger_midi_channel_") || quad(308, "morph_trigger_note_") ||
          quad(336, "channel_pressure_amount_") || quad(340, "channel_pressure_dest_") ||
          quad(344, "expression_pedal_amount_") || quad(348, "expression_pedal_dest_");
      if (!mapped && index == 312) mapped = single("bend_range");
      if (!mapped && index == 313) mapped = single("unison_detune");
      if (!mapped && index == 318) mapped = single("master_tune");
      if (!mapped && spec.source == "PerfKeyboardSplit") mapped = single("keyboard_split");
      if (!mapped && spec.source == "PerfSplitPoint") mapped = single("keyboard_split_point");
      if (!mapped && index == 314) {
        route = {NodalHostRoute::Kind::OutMode, 0};
        of_out_mode = slot;
        mapped = true;
      }
      if (!mapped && index == 322) {
        route = {NodalHostRoute::Kind::SelectedPart, 0};
        of_selected_part = slot;
        mapped = true;
      }
      if (!mapped && index >= 324 && index <= 327) {
        route = {NodalHostRoute::Kind::SlotActive, static_cast<uint16_t>(index - 324)};
        of_slot_active[static_cast<std::size_t>(index - 324)] = slot;
        mapped = true;
      }
      if (!mapped && index >= 264 && index <= 353) {
        route = {NodalHostRoute::Kind::Multi, static_cast<uint16_t>(index - 264)};
        mapped = true;
      }
      if (!mapped) ++unrouted;
    }
  }
};

constexpr int nodal_find_performance_route(std::string_view route) {
  for (std::size_t i = 0; i < kNodalPerformanceManifest.size(); ++i)
    if (std::string_view(kNodalPerformanceManifest[i].route) == route) return static_cast<int>(i);
  return -1;
}
inline constexpr int kNodalOutModeAbIndex = nodal_find_performance_route("output_mode_ab");
inline constexpr int kNodalOutModeCdIndex = nodal_find_performance_route("output_mode_cd");
static_assert(kNodalOutModeAbIndex >= 0 && kNodalOutModeCdIndex >= 0);

inline const NodalHostRouting& nodal_host_routing() {
  static const NodalHostRouting routing;
  return routing;
}

}  // namespace pulp_importer_native_nodal
