#pragma once
// The one place AU probes resolve parameters. Probes name an editor control
// (a UI or performance manifest id, "ring_mod", "selected_part" or
// "perf_slot_active_<a-d>") and get the host-visible parameter it lands on
// for a part, then read and write it in source units. Hosts address only the
// host surface, so probes do too; no probe spells a numeric parameter ID.
#include <AudioToolbox/AudioToolbox.h>

#include "nodal_host_routing.hpp"

#include <cmath>
#include <cstdint>
#include <string_view>

namespace pulp_importer_native_nodal {

inline const NodalHostParamSpec* nodal_probe_host_parameter(std::string_view name, uint8_t part = 0) {
  const auto& routing = nodal_host_routing();
  part = part > 3 ? 3 : part;
  int slot = -1;
  for (std::size_t m = 0; m < kNodalUiManifest.size() && slot < 0; ++m)
    if (name == kNodalUiManifest[m].id) slot = routing.of_ui[m][part];
  for (std::size_t i = 0; i < kNodalPerformanceManifest.size() && slot < 0; ++i) {
    if (name != kNodalPerformanceManifest[i].id) continue;
    slot = static_cast<int>(i) == kNodalOutModeAbIndex || static_cast<int>(i) == kNodalOutModeCdIndex
               ? routing.of_out_mode : routing.of_performance[i];
  }
  if (slot < 0 && name == "ring_mod") slot = routing.of_ring[part];
  if (slot < 0 && name == "selected_part") slot = routing.of_selected_part;
  if (slot < 0 && name.starts_with("perf_slot_active_") && name.size() == 18 && name.back() >= 'a' &&
      name.back() <= 'd')
    slot = routing.of_slot_active[static_cast<std::size_t>(name.back() - 'a')];
  return slot < 0 ? nullptr : &kNodalHostSurface[static_cast<std::size_t>(slot)];
}

inline AudioUnitParameterID nodal_probe_host_id(std::string_view name, uint8_t part = 0) {
  const auto* spec = nodal_probe_host_parameter(name, part);
  return spec ? spec->id : 0;
}

// Read a host parameter in source units (AU units converted back).
inline bool nodal_probe_get(AudioUnit unit, const NodalHostParamSpec* spec, Float32& value) {
  Float32 au = 0.0f;
  if (!spec || AudioUnitGetParameter(unit, spec->id, kAudioUnitScope_Global, 0, &au) != noErr) return false;
  value = static_cast<Float32>(nodal_host_from_au(*spec, au));
  return true;
}

// Write a host parameter in source units, as a host would (AU units).
inline bool nodal_probe_set(AudioUnit unit, const NodalHostParamSpec* spec, Float32 value) {
  return spec && AudioUnitSetParameter(unit, spec->id, kAudioUnitScope_Global, 0,
                                       nodal_host_to_au(*spec, value), 0) == noErr;
}

inline bool nodal_probe_get(AudioUnit unit, std::string_view name, Float32& value, uint8_t part = 0) {
  return nodal_probe_get(unit, nodal_probe_host_parameter(name, part), value);
}

inline bool nodal_probe_set(AudioUnit unit, std::string_view name, Float32 value, uint8_t part = 0) {
  return nodal_probe_set(unit, nodal_probe_host_parameter(name, part), value);
}

}  // namespace pulp_importer_native_nodal
