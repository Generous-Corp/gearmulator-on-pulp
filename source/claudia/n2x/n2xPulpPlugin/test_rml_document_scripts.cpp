// Production SDK path: document-referenced scripts must reach the Lua provider
// in authored order; unreferenced assets must never execute implicitly.
#include <pulp/view/rmlui_backend.hpp>
#include <cstdio>
#include <string>
#include <vector>

using namespace pulp::view::rmlui;
class RecordingLua final : public LuaInterface {
 public:
  Status load(std::string_view source, std::string_view) override {
    scripts.emplace_back(source);
    return Status::ok;
  }
  Status dispatch(std::string_view) override { return Status::ok; }
  std::vector<std::string> scripts;
};
int main() {
  Headless assets;
  assets.add_asset("main.rml", "<rml><head><script>inline_first()</script>"
      "<script src='second.lua'/></head><body/></rml>");
  assets.add_asset("second.lua", "external_second()");
  assets.add_asset("unreferenced.lua", "must_not_execute()");
  RecordingLua lua;
  Backend backend(assets, assets, lua);
  if (backend.open(100, 100) != Status::ok ||
      backend.load_document("main.rml") != Status::ok) return 2;
  backend.close();
  if (lua.scripts.size() != 2 ||
      lua.scripts[0].find("inline_first()") == std::string::npos ||
      lua.scripts[1] != "external_second()") {
    std::fprintf(stderr, "RML_DOCUMENT_SCRIPTS_FAIL expected=2 actual=%zu\n", lua.scripts.size());
    return 1;
  }
  std::puts("RML_DOCUMENT_SCRIPTS_PASS authored-order referenced-only");
}
