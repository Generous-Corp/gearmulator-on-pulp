#pragma once

#include <algorithm>
#include <utility>
#include <cmath>
#include <cstdio>
#include <string>
#include <string_view>

#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>
#include <pulp/runtime/trace.hpp>
#include "nodal_parameter_text.hpp"

namespace pulp_importer_native_nodal {

// The source binds MasterVolume by element id in n2xMasterVolume.cpp, not
// through a synth parameter attribute. Keep the imported document unchanged.
inline Rml::String nodal_knob_binding(const Rml::Element& element) {
  auto parameter = element.GetAttribute<Rml::String>("param", "");
  if (parameter.empty() && element.GetTagName() == "knob" && element.GetId() == "MasterVolume")
    parameter = "MasterVolume";
  return parameter;
}

// Source names, ranges, and defaults come from the unchanged upstream JSON.
// Unknown metadata produces an empty range so controls fail closed.
inline std::pair<int, int> nodal_authoritative_knob_range(std::string_view parameter) {
  if (parameter == "MasterVolume") return {0, 255};
  if (const auto* spec = nodal_parameter_description(parameter))
    return {spec->minimum, spec->maximum};
  return {0, 0};
}
inline int nodal_knob_min(std::string_view parameter) { return nodal_authoritative_knob_range(parameter).first; }
inline int nodal_knob_max(std::string_view parameter) { return nodal_authoritative_knob_range(parameter).second; }
inline int nodal_knob_default(std::string_view parameter) {
  const auto* spec = nodal_parameter_description(parameter);
  return spec ? spec->default_value : 0;
}

inline void update_nodal_knob_sprite(Rml::Element& element, int value) {
  PULP_TRACE_SCOPE_NAMED("render", "nodal_knob_sprite_update");
  auto prefix = element.GetProperty<Rml::String>("spriteprefix");
  auto frames = element.GetProperty<int>("frames");
  // Production Lua documents can enter OnUpdate before the compatibility
  // stylesheet's custom properties have been materialized. Keep the authored
  // class mapping as a deterministic fallback so the live sprite is never
  // replaced by only the baked panel well.
  if (prefix.empty())
    prefix = element.IsClassSet("knob") ? "knob_big_sens_" : "knob_big_";
  if (frames < 2) frames = 128;
  const auto parameter = nodal_knob_binding(element);
  const auto authored_min = element.GetAttribute<int>("min", 1000000);
  const auto authored_max = element.GetAttribute<int>("max", -1000000);
  const auto minimum = authored_min <= authored_max ? authored_min : nodal_knob_min(parameter);
  const auto maximum = authored_min <= authored_max ? authored_max : nodal_knob_max(parameter);
  if (maximum <= minimum) return;
  const auto current = std::clamp(value, minimum, maximum);
  const auto frame = static_cast<unsigned>(std::lround(
      static_cast<float>(current - minimum) * (frames - 1) /
      static_cast<float>(maximum - minimum)));
  char suffix[32];
  (void)std::snprintf(suffix, sizeof(suffix), "%03u", frame);
  // RmlUi image decorators resolve resource paths, so retain the authored
  // frame stem in the data attribute but include the generated PNG suffix in
  // the decorator value.
  const auto frame_key = std::string(prefix) + suffix;
  const auto frame_asset = frame_key + ".png";
  // OnUpdate runs every frame. Do not dirty the decorator when feedback did
  // not change, matching upstream ElemKnob's m_spriteDirty behavior.
  if (element.GetAttribute<Rml::String>("data-pulp-knob-frame", "") == frame_key)
    return;
  element.SetAttribute("data-pulp-knob-frame", frame_key);
  // Use the same explicit image sizing grammar as the authored panel. The
  // generic `contain` token is not registered by this RmlUi bridge and makes
  // the decorator fail closed, leaving only the baked knob well visible.
  element.SetProperty("decorator", ("image(" + frame_asset + " scale-none left top)").c_str());

  // Keep one image owner. A second fallback <img> whose src changes on every
  // gesture can expose RmlUi's transient replaced-image loading box during
  // rapid reversals. The live decorator is invalidated above and remains in
  // the same paint tree as the authored knob, so it does not need a duplicate
  // asynchronously replaced child.
}

} // namespace pulp_importer_native_nodal
