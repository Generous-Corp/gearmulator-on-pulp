#include "nodal_test_require.hpp"
#include "nodal_rml_backend_view.hpp"
#include "nodal_rml_lua_interface.hpp"
#include "nodal_rml_view.hpp"
#include <RmlUi/Core/Core.h>
#include <cstdio>
#include <fstream>
#include <pulp/canvas/recording_canvas.hpp>
using namespace pulp_importer_native_nodal;
using pulp::view::rmlui::Status;
#define CHECK(x)                                                               \
  do {                                                                         \
    if (!(x)) {                                                                \
      std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x);                \
      return 1;                                                                \
    }                                                                          \
  } while (false)
struct Access : NodalRmlHostAccess {
  NodalProductModelSnapshot snapshot{};
  std::optional<NodalProductModelSnapshot> rml_snapshot() const override {
    return snapshot;
  }
  NodalStoreSelectionState::Snapshot rml_selection() const override {
    return {};
  }
  bool rml_write_lfo2_dest(int v) override {
    snapshot.lfo2_dest_value = v;
    return true;
  }
  std::optional<int> rml_read_parameter(std::string_view name) const override {
    return name == "Lfo2Dest" ? std::optional<int>(snapshot.lfo2_dest_value)
                              : std::nullopt;
  }
  bool rml_write_parameter(std::string_view name, int value) override {
    return name == "Lfo2Dest" && rml_write_lfo2_dest(value);
  }
  bool rml_select_row(uint32_t, bool) override { return true; }
  bool rml_step_preset(bool) override { return true; }
  std::optional<NodalRmlMidiNote> rml_poll_midi_note() override { return {}; }
  void rml_deselect() override {}
};
int main() {
  Access access;
  pulp::view::rmlui::Headless assets;
  NodalRmlLuaInterface lua(access);
  NodalRmlBackendView backend(assets, assets, lua, nullptr, access);
  assets.add_asset("main.rml", R"RML(<rml><head>
<script>assert(document); assert(sequence==nil); sequence='a'</script>
<script src='second.lua'/><script>assert(sequence=='ab');sequence=sequence..'c'</script>
</head><body id='Root' onload="assert(sequence=='abc');document:GetElementById('button'):AddEventListener('custom', function(event,element,doc) assert(doc==document); element.inner_rml='dynamic' end); document:GetElementById('button'):AddEventListener('string','element.inner_rml=\'string\''); document:AddEventListener('doc','document.title=\'document\'')">
<button id='button' onclick="assert(document);params.set('Lfo2Dest', 4);element.inner_rml='authored'">ready</button>
</body></rml>)RML");
  assets.add_asset(
      "second.lua",
      "assert(document);document.title='external';sequence=sequence..'b'");
  assets.add_asset("unused.lua", "error('must not execute')");
  CHECK(backend.open(200, 100, "main.rml") == Status::ok);
  auto *document = Rml::GetContext(0)->GetDocument(0);
  auto *button = document->GetElementById("button");
  CHECK(button);
  CHECK(document->GetTitle() == "external");
  button->DispatchEvent("click", {});
  CHECK(!lua.script_failed());
  CHECK(button->GetInnerRML() == "authored");
  CHECK(access.snapshot.lfo2_dest_value == 4);
  button->DispatchEvent("custom", {});
  CHECK(!lua.script_failed());
  CHECK(button->GetInnerRML() == "dynamic");
  button->DispatchEvent("string", {});
  CHECK(!lua.script_failed());
  CHECK(button->GetInnerRML() == "string");
  document->DispatchEvent("doc", {});
  CHECK(!lua.script_failed());
  CHECK(document->GetTitle() == "document");
  CHECK(lua.load("document.context:AddEventListener('contextEvent', "
                 "function(event,element,doc) document.title='context' end)",
                 "context-test") == Status::ok);
  button->DispatchEvent("contextEvent", {});
  CHECK(!lua.script_failed());
  CHECK(document->GetTitle() == "context");
  CHECK(lua.load(R"(
    document.context:AddEventListener('derivedDocument',function(event,element,doc)
      assert(element==document and doc==document);document.title='derived'
    end,document)
    local text=document:AppendChild(document:CreateTextNode('text'))
    document.context:AddEventListener('derivedText',function(event,element,doc)
      assert(element==text and doc==document);document.title='derived-text'
    end,text)
  )",
                 "derived-targets") == Status::ok);
  document->DispatchEvent("derivedDocument", {});
  CHECK(!lua.script_failed());
  CHECK(document->GetTitle() == "derived");
  document->GetLastChild()->DispatchEvent("derivedText", {});
  CHECK(!lua.script_failed());
  CHECK(document->GetTitle() == "derived-text");
  assets.add_asset(
      "other-event.rml",
      "<rml><head><script>document.title='other'</script></head><body/></rml>");
  auto *other = Rml::GetContext(0)->LoadDocument("other-event.rml");
  CHECK(other);
  CHECK(lua.load("assert(document.title=='other')", "before-other-event") ==
        Status::ok);
  document->DispatchEvent("derivedDocument", {});
  CHECK(!lua.script_failed());
  CHECK(lua.load("assert(document.title=='other')", "after-other-event") ==
        Status::ok);
  CHECK(lua.load("assert(getmetatable(document)==Document); "
                 "Document.__gc=function() while true do end end",
                 "metatable-test") == Status::ok);
  backend.close();
  CHECK(backend.open(200, 100, "main.rml") ==
        Status::ok); // fresh sequence, new bindings
  backend.close();
  assets.add_asset("nested/main.rml",
                   "<rml><head><script src='second.lua'/></head><body/></rml>");
  assets.add_asset("nested/second.lua", "document.title='relative'");
  CHECK(backend.open(200, 100, "nested/main.rml") == Status::ok);
  CHECK(Rml::GetContext(0)->GetDocument(0)->GetTitle() == "relative");
  assets.add_asset("another.rml",
                   "<rml><head><script>assert(document);document.title='"
                   "another'</script></head><body/></rml>");
  CHECK(backend.load_document("another.rml") == Status::ok);
  CHECK(lua.load("assert(document.title=='another')", "new-document") ==
        Status::ok);
  backend.close();
  assets.add_asset(
      "authored-fail.rml",
      "<rml><body><button id='bad' onclick='while true do end'/></body></rml>");
  CHECK(backend.open(200, 100, "authored-fail.rml") == Status::ok);
  Rml::GetContext(0)->GetDocument(0)->GetElementById("bad")->DispatchEvent(
      "click", {});
  CHECK(lua.script_failed());
  CHECK(backend.sync_model() == Status::rejected);
  backend.close();
  const char *failures[] = {"error('runtime')", "this is invalid syntax",
                            "while true do end", "ElementInstancer.new()"};
  for (auto script : failures) {
    assets.add_asset(
        "fail.rml",
        std::string("<rml><head><script>") + script +
            "</script><script>error('later')</script></head><body/></rml>");
    CHECK(backend.open(200, 100, "fail.rml") == Status::rejected);
    CHECK(lua.script_failed());
    CHECK(!backend.is_open());
  }
  assets.add_asset("missing.rml",
                   "<rml><head><script src='absent.lua'/></head><body/></rml>");
  CHECK(backend.open(200, 100, "missing.rml") == Status::rejected);
  CHECK(lua.script_failed());
  const char *callbacks[] = {
      "document:GetElementById('button'):AddEventListener('bad', function() "
      "while true do end end)",
      "document:GetElementById('button'):AddEventListener('bad','while true do "
      "end')",
      "document.context:AddEventListener('bad', function() while true do end "
      "end)",
      "document.context:AddEventListener('bad','while true do end')"};
  for (auto callback : callbacks) {
    CHECK(backend.open(200, 100, "main.rml") == Status::ok);
    CHECK(lua.load(callback, "callback-test") == Status::ok);
    Rml::GetContext(0)->GetDocument(0)->GetElementById("button")->DispatchEvent(
        "bad", {});
    CHECK(lua.script_failed());
    CHECK(backend.mouse_down(0) == Status::rejected);
    CHECK(lua.load("error('must not run')", "after") == Status::rejected);
    backend.close();
  }
  CHECK(backend.open(200, 100, "main.rml") == Status::ok);
  CHECK(
      lua.load("params.onChange('Lfo2Dest', function() while true do end end)",
               "bridge-test") == Status::ok);
  access.snapshot.lfo2_dest_value = 3;
  CHECK(backend.sync_model() == Status::rejected);
  CHECK(lua.script_failed());
  backend.close();
  CHECK(backend.open(200, 100, "main.rml") == Status::ok);
  CHECK(lua.load("params.onChange('Lfo2Dest',function() end);for i=1,300 do "
                 "params.set('Lfo2Dest',i%2) end",
                 "queue-overflow") == Status::rejected);
  CHECK(lua.script_failed());
  backend.close();
  assets.add_asset("frame.rml", "<rml><body onframe=\"frames=(frames or 0)+1; "
                                "last_time=event.parameters.time; "
                                "last_delta=event.parameters.delta\"/></rml>");
  CHECK(backend.open(200, 100, "frame.rml") == Status::ok);
  CHECK(backend.wants_render_frame());
  CHECK(backend.sync_model() == Status::ok);
  CHECK(backend.sync_model() == Status::ok);
  CHECK(lua.load("assert(frames==nil)", "no-input-frames") == Status::ok);
  lua.render_frame(Rml::GetContext(0), 10.0);
  CHECK(lua.load("assert(frames==1 and last_time==10 and last_delta==0)",
                 "first-frame") == Status::ok);
  lua.render_frame(Rml::GetContext(0), 10.25);
  CHECK(lua.load("assert(frames==2 and last_delta==0.25)", "second-frame") ==
        Status::ok);
  Rml::GetContext(0)->GetDocument(0)->RemoveAttribute("onframe");
  // Removing the listener stops Lua frame demand at once. The attribute edit
  // itself leaves the RmlUi context needing one update, which the backend
  // also reports as frame demand (c3d9e881b); once that update is rendered
  // the backend is idle.
  CHECK(!lua.wants_render_frame(Rml::GetContext(0)));
  backend.render();
  CHECK(!backend.wants_render_frame());
  lua.render_frame(Rml::GetContext(0), 11.0);
  Rml::GetContext(0)->GetDocument(0)->SetAttribute(
      "onframe", "frames=(frames or 0)+1; last_time=event.parameters.time; "
                 "last_delta=event.parameters.delta");
  lua.render_frame(Rml::GetContext(0), 12.0);
  CHECK(lua.load("assert(frames==3 and last_delta==0)", "reset-frame") ==
        Status::ok);
  backend.close();
  assets.add_asset("frame-fail.rml",
                   "<rml><body onframe='while true do end'/></rml>");
  CHECK(backend.open(200, 100, "frame-fail.rml") == Status::ok);
  backend.render();
  CHECK(lua.script_failed());
  CHECK(!backend.wants_render_frame());
  backend.close();
  for (const char *name :
       {"DSEG14Classic-BoldItalic.ttf", "DSEG7Classic-BoldItalic.ttf",
        "Roboto-VariableFont_wdth_wght.ttf",
        "Roboto-Italic-VariableFont_wdth_wght.ttf"}) {
    const std::string base =
        std::string(N2X_ROOT_PATH) +
        (std::string_view(name).starts_with("Roboto")
             ? "/source/framework/juce/jucePluginData/"
             : "/source/claudia/n2x/n2xJucePlugin/skins/n2xTrancy/");
    std::ifstream input(base + name, std::ios::binary);
    CHECK(input.good());
    assets.add_asset(name,
                     std::string(std::istreambuf_iterator<char>(input), {}));
  }
  {
    NodalRmlView view(assets, assets, lua, nullptr, access, 200, 100,
                      "frame.rml");
    CHECK(view.document_open());
    pulp::canvas::RecordingCanvas canvas;
    view.paint(canvas);
    CHECK(lua.load("assert(frames==1)", "visible-frame") == Status::ok);
    view.set_visible(false);
    view.paint(canvas);
    CHECK(lua.load("assert(frames==1)", "hidden-frame") == Status::ok);
    view.set_visible(true);
    view.paint(canvas);
    CHECK(lua.load("assert(frames==2)", "reshown-frame") == Status::ok);
  }
  std::puts("RML_PRODUCTION_LUA_PASS scripts ordering DOM authored dynamic "
            "context bridge budgets reopen failure");
}
