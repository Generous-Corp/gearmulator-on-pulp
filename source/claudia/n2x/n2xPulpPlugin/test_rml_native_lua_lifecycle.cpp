// Feasibility proof: upstream LuaDocument with the production SDK backend.
// Explicit plugin initialization here is diagnostic, not production wiring.
#include "nodal_test_require.hpp"
#include <pulp/view/rmlui_backend.hpp>
#include <RmlUi/Lua.h>
#include <cstdio>
#include <RmlUi/Core/Factory.h>
#include <RmlUi/Core/Core.h>
#include <RmlUi/Core/Context.h>
#include "nodal_rml_lua_document.hpp"
#include "nodal_rml_lua_sandbox.hpp"
using namespace pulp::view::rmlui;
class ScriptRunner final : public LuaInterface {
 public:
  explicit ScriptRunner(lua_State* state) : state_(state) {}
  Status load(std::string_view source, std::string_view name) override {
    if (luaL_loadbuffer(state_, source.data(), source.size(), std::string(name).c_str()) != LUA_OK ||
        pulp_importer_native_nodal::NodalLuaProtectedCall::run(state_, 0, 0) != LUA_OK) {
      lua_pop(state_, 1); return Status::rejected;
    }
    return Status::ok;
  }
  Status dispatch(std::string_view) override { return Status::rejected; }
 private: lua_State* state_;
};
int main() {
  lua_State* state = luaL_newstate();
  if (!state) return 2;
  pulp_importer_native_nodal::open_nodal_safe_libraries(state);
  Headless assets;
  assets.add_asset("main.rml", "<rml><head>"
      "<script>assert(document ~= nil); sequence='inline'</script>"
      "<script src='second.lua'/></head><body id='Root'>"
      "<button id='trigger' onclick=\"assert(document ~= nil); "
      "document:GetElementById('trigger').inner_rml='clicked'; "
      "sequence=sequence..':click'\">ready</button></body></rml>");
  assets.add_asset("second.lua", "assert(document ~= nil); sequence=sequence..':external'");
  assets.add_asset("unreferenced.lua", "error('unreferenced script executed')");
  Backend backend(assets, assets, assets);
  if (backend.open(100, 100) != Status::ok) { lua_close(state); return 2; }
  Rml::Lua::Initialise(state);
  ScriptRunner scripts(state);
  bool failed = false;
  pulp_importer_native_nodal::NodalLuaDocumentInstancer instancer(state, assets, scripts, failed);
  Rml::Factory::RegisterElementInstancer("body", &instancer);
  const auto loaded = backend.load_document("main.rml");
  lua_getglobal(state, "sequence");
  const char* sequence = lua_tostring(state, -1);
  bool pass = !failed && loaded == Status::ok && sequence &&
      std::string_view(sequence) == "inline:external";
  lua_pop(state, 1);
  auto* context = Rml::GetContext(0);
  auto* document = context ? context->GetDocument(0) : nullptr;
  auto* button = document ? document->GetElementById("trigger") : nullptr;
  if (!button) pass = false;
  else {
    button->DispatchEvent("click", {});
    lua_getglobal(state, "sequence");
    const char* after = lua_tostring(state, -1);
    pass = pass && after && std::string_view(after) == "inline:external:click" &&
           button->GetInnerRML() == "clicked";
    lua_pop(state, 1);
  }
  assets.add_asset("invalid.rml", "<rml><head><script>error('intentional')</script>"
      "<script>after_failure=true</script></head><body/></rml>");
  backend.load_document("invalid.rml");
  lua_getglobal(state, "after_failure");
  pass = pass && failed && lua_isnil(state, -1);
  lua_pop(state, 1);
  failed = false;
  assets.add_asset("missing.rml", "<rml><head><script src='absent.lua'/></head><body/></rml>");
  backend.load_document("missing.rml");
  pass = pass && failed;
  backend.close(); // Rml::Shutdown must precede externally owned lua_close.
  lua_getglobal(state, "document");
  pass = pass && lua_isnil(state, -1);
  lua_pop(state, 1);
  lua_close(state);
  std::fprintf(stdout, "RML_NATIVE_LUA_LIFECYCLE_%s scripts DOM click missing error\n",
               pass ? "PASS" : "FAIL");
  return pass ? 0 : 1;
}
