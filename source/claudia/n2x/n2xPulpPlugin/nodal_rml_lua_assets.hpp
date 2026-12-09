#pragma once

#include <pulp/view/rmlui_backend.hpp>

#include <string_view>
#include <vector>

namespace pulp_importer_native_nodal {

// Load the Lua files admitted by the content manifest before the RmlUi
// document is parsed. Keeping this seam independent of the concrete bundle
// provider makes script admission testable without manufacturing a product
// skin or executing a host.
inline pulp::view::rmlui::Status load_manifest_lua_assets(
    pulp::view::rmlui::AssetProvider& assets,
    pulp::view::rmlui::LuaInterface& lua,
    const std::vector<pulp::view::rmlui::AssetManifestEntry>& manifest) {
  for (const auto& entry : manifest) {
    if (entry.path.size() < 4 ||
        entry.path.substr(entry.path.size() - 4) != ".lua")
      continue;
    pulp::view::rmlui::Asset script;
    if (assets.load(entry.path, script) != pulp::view::rmlui::Status::ok)
      return pulp::view::rmlui::Status::rejected;
    if (lua.load(script.bytes, entry.path) != pulp::view::rmlui::Status::ok)
      return pulp::view::rmlui::Status::rejected;
  }
  return pulp::view::rmlui::Status::ok;
}

}  // namespace pulp_importer_native_nodal
