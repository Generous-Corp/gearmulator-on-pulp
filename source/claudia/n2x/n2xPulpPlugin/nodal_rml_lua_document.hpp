#pragma once

#include <pulp/view/rmlui_backend.hpp>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/ElementInstancer.h>
#include <RmlUi/Lua.h>

namespace pulp_importer_native_nodal {
// Matches the TUS fork's document global without executing unrelated assets.
// The caller initializes RmlUi Lua bindings first and owns every dependency
// until all documents have been destroyed by Rml::Shutdown().
class NodalLuaDocument final : public Rml::ElementDocument {
 public:
  NodalLuaDocument(const Rml::String& tag, lua_State* state,
                   pulp::view::rmlui::AssetProvider& assets,
                   pulp::view::rmlui::LuaInterface& scripts, bool& failed)
      : Rml::ElementDocument(tag), state_(state), assets_(assets),
        scripts_(scripts), failed_(failed) {}

  ~NodalLuaDocument() override {
    if (!state_) return;
    // Closing an older document must not clear a newer document's binding.
    lua_getglobal(state_, "document");
    auto** bound = static_cast<Rml::ElementDocument**>(luaL_testudata(
        state_, -1, Rml::Lua::GetTClassName<Rml::ElementDocument>()));
    const bool current = bound && *bound == this;
    lua_pop(state_, 1);
    if (current) { lua_pushnil(state_); lua_setglobal(state_, "document"); }
  }

  void LoadInlineScript(const Rml::String& source, const Rml::String& path,
                        int) override {
    execute(source, path);
  }
  void LoadExternalScript(const Rml::String& path) override {
    pulp::view::rmlui::Asset asset;
    if (assets_.load(path, asset) != pulp::view::rmlui::Status::ok) {
      failed_ = true;
      return;
    }
    execute(asset.bytes, asset.path);
  }
 private:
  void execute(std::string_view source, std::string_view path) {
    if (failed_ || !state_) { failed_ = true; return; }
    Rml::Lua::LuaType<Rml::ElementDocument>::push(state_, this, false);
    lua_setglobal(state_, "document");
    if (scripts_.load(source, path) != pulp::view::rmlui::Status::ok)
      failed_ = true;
  }
  lua_State* state_;
  pulp::view::rmlui::AssetProvider& assets_;
  pulp::view::rmlui::LuaInterface& scripts_;
  bool& failed_;
};

class NodalLuaDocumentInstancer final : public Rml::ElementInstancer {
 public:
  NodalLuaDocumentInstancer(lua_State* state,
      pulp::view::rmlui::AssetProvider& assets,
      pulp::view::rmlui::LuaInterface& scripts, bool& failed)
      : state_(state), assets_(assets), scripts_(scripts), failed_(failed) {}
  Rml::ElementPtr InstanceElement(Rml::Element*, const Rml::String& tag,
                                  const Rml::XMLAttributes&) override {
    return Rml::ElementPtr(new NodalLuaDocument(tag, state_, assets_, scripts_, failed_));
  }
  void ReleaseElement(Rml::Element* element) override { delete element; }
 private:
  lua_State* state_;
  pulp::view::rmlui::AssetProvider& assets_;
  pulp::view::rmlui::LuaInterface& scripts_;
  bool& failed_;
};
} // namespace pulp_importer_native_nodal
