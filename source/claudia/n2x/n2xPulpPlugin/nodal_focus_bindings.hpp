#pragma once
#include "nodal_focus_activity.hpp"
#include "nodal_host_surface.hpp"
#include "nodal_parameter_text.hpp"
#include "nodal_ui_manifest.hpp"
#include "nodal_rml_combo_text.hpp"
#include <cmath>
#include <memory>
#include <pulp/state/state.hpp>

namespace pulp_importer_native_nodal {
inline constexpr uint16_t kNoFocusParameter = 0xffff;
inline uint16_t nodal_focus_parameter(std::string_view name) noexcept {
  const auto* description = nodal_parameter_description(name);
  return description ? static_cast<uint16_t>(description - nodal_parameter_texts) : kNoFocusParameter;
}
// Construct off the audio thread. All producer lookups afterward are fixed
// array reads; source controller mappings and indices are generated upstream.
struct NodalFocusBindings {
  std::array<uint16_t, 512> host{};
  NodalFocusBindings() {
    host.fill(kNoFocusParameter);
    for (std::size_t i = 0; i < kNodalUiManifest.size(); ++i) {
      const auto& spec = kNodalUiManifest[i];
      if (spec.single_param >= 0) {
        for (const auto& source : nodal_parameter_texts)
          if (source.source_index == spec.single_param) host[100+i] = nodal_focus_parameter(source.name);
      } else {
        for (const auto& source : nodal_source_ccs)
          if (source.cc == spec.cc) { host[100+i] = nodal_focus_parameter(source.parameter); break; }
      }
    }
    for (std::size_t i = 0; i < kNodalPerformanceManifest.size(); ++i)
      for (const auto& source : nodal_parameter_texts)
        if (nodal_rml_performance_id(source.name) == kNodalPerformanceManifest[i].id)
          host[100+kNodalUiManifest.size()+i] = nodal_focus_parameter(source.name);
    host[100+kNodalUiManifest.size()+kNodalPerformanceManifest.size()+2] = nodal_focus_parameter("RingMod");
  }
  bool publish_host(NodalFocusTransport& transport, uint32_t id, float value, uint8_t part, NodalFocusOrigin origin = NodalFocusOrigin::Host) const noexcept {
    if (id >= host.size()) {
      // Host-surface parameter: its own part, or the performance page.
      const auto* surface = nodal_host_parameter(id);
      if (!surface || !std::isfinite(value)) return false;
      const auto index = nodal_focus_parameter(surface->source);
      if (index == kNoFocusParameter) return false;
      const auto& source = nodal_parameter_texts[index];
      const auto bounded = std::clamp(value, static_cast<float>(source.minimum), static_cast<float>(source.maximum));
      return transport.publish(index, static_cast<int>(std::lround(bounded)),
          surface->part < 4 ? surface->part : 0xff, origin);
    }
    if (host[id] == kNoFocusParameter || !std::isfinite(value)) return false;
    const auto index = host[id];
    const auto& source = nodal_parameter_texts[index];
    const auto bounded = std::clamp(value, static_cast<float>(source.minimum), static_cast<float>(source.maximum));
    return transport.publish(index, static_cast<int>(std::lround(bounded)),
        source.name.starts_with("Perf") ? 0xff : part, origin);
  }
  // Same decode order as n2xController::parseControllerMessage. The caller
  // has already proved this is the selected part's actual MIDI channel.
  void publish_midi(NodalFocusTransport& transport, uint8_t cc, uint8_t value, uint8_t part) const noexcept {
    for (const auto& controller : nodal_source_ccs) {
      if (controller.cc != cc) continue;
      const auto index = nodal_focus_parameter(controller.parameter);
      if (index == kNoFocusParameter) continue;
      const auto& description = nodal_parameter_texts[index];
      const int decoded = cc == 35 ? (controller.parameter == "RingMod" ? (value >> 1) & 1 : value & 1) : value;
      transport.publish(index, std::clamp(decoded, description.minimum, description.maximum), part, NodalFocusOrigin::Midi);
    }
  }
};

// Captured shared state survives a listener snapshot already in flight when
// its token is retired. No callback dereferences the processor or editor.
template <typename PartReader>
pulp::state::ListenerToken nodal_focus_host_listener(
    pulp::state::StateStore& store, std::shared_ptr<NodalFocusTransport> transport,
    std::shared_ptr<const NodalFocusBindings> bindings, bool (*is_host_write)() noexcept,
    PartReader part) {
  return store.add_listener(
      [transport = std::move(transport), bindings = std::move(bindings), is_host_write, part](auto id, float value) {
        if (is_host_write && is_host_write()) bindings->publish_host(*transport, id, value, part());
      }, pulp::state::ListenerThread::Audio, pulp::state::ListenerRestoreBehavior::Silent);
}
} // namespace pulp_importer_native_nodal
