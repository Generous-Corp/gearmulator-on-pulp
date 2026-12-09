#include "nodal_rml_lua_assets.hpp"

#include "nodal_test_require.hpp"
#include <map>
#include <string>
#include <string_view>
#include <vector>

using pulp::view::rmlui::Asset;
using pulp::view::rmlui::AssetManifestEntry;
using pulp::view::rmlui::AssetProvider;
using pulp::view::rmlui::LuaInterface;
using pulp::view::rmlui::Status;

namespace {
class Assets final : public AssetProvider {
 public:
  Status load(std::string_view path, Asset& out) override {
    const auto it = files.find(std::string(path));
    if (it == files.end()) return Status::missing_asset;
    out = {it->first, it->second};
    ++loads;
    return Status::ok;
  }
  std::map<std::string, std::string> files;
  int loads = 0;
};

class Lua final : public LuaInterface {
 public:
  Status load(std::string_view source, std::string_view name) override {
    loaded.emplace_back(std::string(name) + ":" + std::string(source));
    return reject ? Status::rejected : Status::ok;
  }
  Status dispatch(std::string_view) override { return Status::ok; }
  bool reject = false;
  std::vector<std::string> loaded;
};
}  // namespace

int main() {
  using pulp_importer_native_nodal::load_manifest_lua_assets;
  std::vector<AssetManifestEntry> manifest{{"main.rml", "rml"},
                                            {"skin.lua", "lua"},
                                            {"theme.rcss", "rcss"},
                                            {"callbacks/extra.lua", "lua"}};
  Assets assets;
  assets.files = {{"skin.lua", "skin_loaded = true\n"},
                  {"callbacks/extra.lua", "extra_loaded = true\n"}};
  Lua lua;
  NODAL_REQUIRE(load_manifest_lua_assets(assets, lua, manifest) == Status::ok);
  NODAL_REQUIRE(assets.loads == 2);
  NODAL_REQUIRE(lua.loaded.size() == 2);
  NODAL_REQUIRE(lua.loaded[0].starts_with("skin.lua:"));
  NODAL_REQUIRE(lua.loaded[1].starts_with("callbacks/extra.lua:"));

  Lua rejected;
  rejected.reject = true;
  NODAL_REQUIRE(load_manifest_lua_assets(assets, rejected, manifest) == Status::rejected);
  NODAL_REQUIRE(rejected.loaded.size() == 1);

  Assets missing;
  Lua missing_lua;
  NODAL_REQUIRE(load_manifest_lua_assets(missing, missing_lua, manifest) == Status::rejected);
  NODAL_REQUIRE(missing_lua.loaded.empty());
}
