#include "nodal_rml_backend_view.hpp"
#include "nodal_rml_input_router.hpp"
#include <RmlUi/Core/Core.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>

using namespace pulp_importer_native_nodal;

#define REQUIRE(condition)                                                     \
  do {                                                                         \
    if (!(condition)) {                                                        \
      std::fprintf(stderr, "NODAL_RML_BACKEND_VIEW_FAIL line=%d: %s\n",       \
                   __LINE__, #condition);                                    \
      return 1;                                                                \
    }                                                                          \
  } while (false)

namespace {
class FakeAccess final : public NodalRmlHostAccess {
public:
  NodalMidiPorts midi_input{{{"first", "Same name"}, {"second", "Same name"}}, {}, {}};
  NodalMidiPorts midi_output{{{"out", "Output device"}}, {}, {}};
  unsigned midi_enumerations = 0;
  bool midi_fail = false;
  std::vector<std::string> gestures;
  void rml_begin_parameter_gesture(std::string_view name) override {
    gestures.emplace_back("begin:"); gestures.back() += name;
  }
  void rml_end_parameter_gesture(std::string_view name) override {
    gestures.emplace_back("end:"); gestures.back() += name;
  }
  NodalMidiPorts rml_midi_ports(NodalMidiDirection direction, bool refresh) override {
    if (refresh) ++midi_enumerations;
    return direction == NodalMidiDirection::Input ? midi_input : midi_output;
  }
  bool rml_select_midi_port(NodalMidiDirection direction, std::string_view id) override {
    auto& state = direction == NodalMidiDirection::Input ? midi_input : midi_output;
    state.selected_id.clear(); state.error.clear();
    if (id.empty()) return true;
    for (const auto& port : state.ports) if (port.id == id && !midi_fail) {
      state.selected_id = id; return true;
    }
    state.error = "Failed to open MIDI <device>.";
    return false;
  }
  std::optional<NodalProductModelSnapshot> rml_snapshot() const override {
    return snapshot;
  }
  NodalStoreSelectionState::Snapshot rml_selection() const override {
    return {};
  }
  bool rml_write_lfo2_dest(int value) override {
    return rml_write_parameter("Lfo2Dest", value);
  }
  bool rml_write_parameter(std::string_view name, int value) override {
    ++parameter_writes;
    last_name = name;
    last_value = value;
    if (name == "perf_output_mode_ab" && value >= 0 && value <= 3) { output_ab = value; return true; }
    if (name == "perf_output_mode_cd" && value >= 0 && value <= 4) { output_cd = value; return true; }
    if (name == "MasterVolume") return value >= 0 && value <= 255;
    if (name == "Cutoff" || name == "CutoffSens" || name == "O2Pitch" ||
        name == "PerfUnisonDetune" || name == "PerfMasterTune" || name == "PerfBendRange") {
      const auto* metadata = nodal_parameter_description(name);
      return metadata && value >= metadata->minimum && value <= metadata->maximum;
    }
    return (name == "Lfo2Dest" && value >= 0 && value <= 8) ||
           (name == "PerfMidiChannelA" && value >= 0 && value <= 16) ||
           (name == "PerfSplitPoint" && value >= 0 && value <= 127);
  }
  std::optional<int> rml_read_parameter(std::string_view name) const override {
    if (name == "perf_output_mode_ab") return output_ab;
    if (name == "perf_output_mode_cd") return output_cd;
    if (name == "Cutoff") return cutoff;
    if (name == "CutoffSens") return cutoff_sens;
    if (name == "MasterVolume") return 255;
    if (name == "Auto") return auto_value;
    if (name == "VoiceMode") return voice_mode;
    if (name == "Lfo2Dest") return lfo2_dest;
    if (nodal_rml_channel_lamp(name)) return midi_channel;
    if (name == "PerfSplitPoint") return 0;
    return std::nullopt;
  }
  bool rml_select_row(std::uint32_t row, bool program_mode) override {
    ++row_selections;
    last_row = row;
    last_program_mode = program_mode;
    return row == 3;
  }
  bool rml_step_preset(bool next) override {
    last_action = next ? "PresetNext" : "PresetPrev";
    return true;
  }
  NodalRmlBrowserCatalog rml_browser_catalog() const override {
    return NodalRmlBrowserCatalog{
        1, {{3, "Generated Patch", "Factory", "Lead", "Bright", false}}};
  }
  bool rml_select_page(uint8_t value) override {
    page = value;
    return value < 3;
  }
  uint8_t rml_page() const override { return page; }
  bool rml_button_action(std::string_view action) override {
    ++button_actions;
    last_action = action;
    return action == "Panic" || action == "ArpHold";
  }
  uint8_t rml_selected_part() const override { return selected_part; }
  bool rml_arp_hold_lit() const override { return hold_lit; }
  bool rml_program_mode() const override { return program_mode; }
  bool rml_vm_map_mode() const override { return vm_map_mode; }
  std::optional<NodalRmlMidiNote> rml_poll_midi_note() override {
    return std::nullopt;
  }
  void rml_deselect() override { deselected = true; }

  std::optional<NodalProductModelSnapshot> snapshot =
      NodalProductModelSnapshot{};
  std::string last_name;
  int last_value = -1;
  std::string last_action;
  std::uint32_t last_row = 0;
  bool last_program_mode = false;
  unsigned parameter_writes = 0, button_actions = 0, row_selections = 0;
  uint8_t selected_part = 0;
  bool hold_lit = false, program_mode = true, vm_map_mode = false;
  int lfo2_dest = 4;
  int cutoff = 64, cutoff_sens = 0;
  int output_ab = 0, output_cd = 0;
  int auto_value = 1;
  int voice_mode = 2;
  int midi_channel = 16;
  uint8_t page = 0;
  bool deselected = false;
};
} // namespace

int main() {
  using namespace pulp::view::rmlui;
  const auto combo_receipt = std::filesystem::temp_directory_path() /
                             "pulp-nodal-rml-combo-receipt.txt";
  std::remove(combo_receipt.c_str());
  setenv("PULP_GUI_PROBE_COMBO_LABELS", combo_receipt.c_str(), 1);
  Headless headless;
  headless.add_asset(
      "main.rml", "<rml><head>"
                  "<style>.menubox{display:block;} .menucolumn{display:block;} "
                  ".menuitem{display:block;width:80px;height:8px;background-color:#102030;}</style></head><body>"
                  "<button id='Panic' style='width:40px;height:20px;'>"
                  "<buttonhittest style='display:block;width:80px;height:20px;'></buttonhittest>"
                  "</button>"
                  "<button id='CutoffButton' param='Lfo2Dest' valueOn='3' "
                  "style='position:absolute;left:50px;top:0;width:40px;height:20px;'></button>"
                  "<button id='PageButton' tabgroup='pages' tabbutton='2' "
                  "style='position:absolute;left:100px;top:0;width:40px;height:20px;'></button>"
                  "<combo id='WaveCombo' style='display:block;position:absolute;left:220px;top:0;width:40px;height:20px;'></combo>"
                  "<combo id='MidiCombo' param='PerfMidiChannelA' "
                  "style='display:block;position:absolute;left:220px;top:25px;width:80px;height:20px;'>"
                  "<combotext>MIDI</combotext></combo>"
                  "<knob id='CutoffKnob' param='Lfo2Dest' min='0' max='8' value='0' default='2' "
                  "style='position:absolute;left:150px;top:0;width:40px;height:20px;'></knob>"
                  "<list id='PatchList' style='display:block;position:absolute;left:0;top:40px;width:120px;height:100px;'>"
                  "<listentry style='display:block;position:absolute;left:0;top:0;width:120px;height:30px;'><div id='name'>Template</div></listentry></list>"
                  "<div style='display:block;width:40px;height:20px;"
                  "background-color:#204060;'></div></body></rml>");
  headless.add_asset("font.ttf", "font-bytes");
  FakeAccess access;
  access.snapshot->patch_name = "Trancy";
  NodalRmlActionSink actions(access);
  NodalRmlBackendView view(headless, headless, headless, &actions, access);
  REQUIRE(actions.invoke("PresetNext") == Status::ok);
  REQUIRE(access.last_action == "PresetNext");
  REQUIRE(actions.invoke("PresetPrev") == Status::ok);
  REQUIRE(access.last_action == "PresetPrev");
  REQUIRE(actions.invoke("Panic") == Status::ok);
  REQUIRE(access.last_action == "Panic");
  REQUIRE(actions.invoke("unknown") == Status::rejected);
  REQUIRE(view.open(320, 200, "missing.rml") == Status::missing_asset);
  REQUIRE(!view.is_open());
  REQUIRE(view.open(320, 200, "main.rml") == Status::ok);
  view.render();
  view.render();
  const auto& initial_commands = headless.commands();
  REQUIRE(!initial_commands.empty());
  access.midi_channel = 0;
  REQUIRE(view.dirty("perf_midi_channel_a_value") == Status::ok);
  view.render();
  const auto& updated_commands = headless.commands();
  REQUIRE(!updated_commands.empty());
  // The imported patch-manager list materializes its authored listentry
  // template from the host catalog and routes the generated row through the
  // same selection seam as the native browser.
  REQUIRE(view.mouse_move(20, 50) == Status::ok);
  REQUIRE(view.mouse_down(0) == Status::ok);
  REQUIRE(view.mouse_up(0) == Status::ok);
  REQUIRE(access.row_selections == 1);
  REQUIRE(access.last_row == 3 && access.last_program_mode);
  // Patch type and load mode are independent: a single patch can be loaded
  // into the active Performance without imposing Program channel isolation.
  access.program_mode = false;
  REQUIRE(view.mouse_down(0) == Status::ok);
  REQUIRE(view.mouse_up(0) == Status::ok);
  REQUIRE(access.row_selections == 2);
  REQUIRE(access.last_row == 3 && !access.last_program_mode);
  access.program_mode = true;
  REQUIRE(view.mouse_move(5, 5) == Status::ok);
  REQUIRE(view.mouse_down(0) == Status::ok);
  REQUIRE(view.mouse_up(0) == Status::ok);
  REQUIRE(access.last_action == "Panic");
  // The source uses a child buttonhittest to make the whole pill clickable.
  REQUIRE(view.mouse_move(70, 5) == Status::ok);
  REQUIRE(view.mouse_down(0) == Status::ok);
  REQUIRE(view.mouse_up(0) == Status::ok);
  REQUIRE(access.last_action == "Panic");
  REQUIRE(view.mouse_move(55, 5) == Status::ok);
  REQUIRE(view.mouse_down(0) == Status::ok);
  REQUIRE(view.mouse_up(0) == Status::ok);
  REQUIRE(access.last_name == "Lfo2Dest" && access.last_value == 3);
  REQUIRE(view.mouse_move(105, 5) == Status::ok);
  REQUIRE(view.mouse_down(0) == Status::ok);
  REQUIRE(view.mouse_up(0) == Status::ok);
  REQUIRE(access.rml_page() == 2);
  REQUIRE(view.mouse_move(225, 5) == Status::ok);
  REQUIRE(view.mouse_down(0) == Status::ok);
  REQUIRE(view.mouse_up(0) == Status::ok);
  // A parameter-backed combo must create the source-compatible RmlUi popup,
  // not merely flip a data-open marker. Rendering after the first click must
  // expose the live menu labels supplied by the product mapping.
  REQUIRE(view.mouse_move(225, 30) == Status::ok);
  REQUIRE(view.mouse_down(0) == Status::ok);
  REQUIRE(view.mouse_up(0) == Status::ok);
  view.render();
  view.render();
  std::ifstream combo_stream(combo_receipt);
  std::string combo_line;
  REQUIRE(std::getline(combo_stream, combo_line));
  REQUIRE(combo_line ==
         "perf_midi_channel_a\t1|2|3|4|5|6|7|8|9|10|11|12|13|14|15|16|Off");
  auto* first_item = Rml::GetContext(0)->GetDocument(0)->QuerySelector(".menuitem");
  REQUIRE(first_item);
  REQUIRE(view.mouse_move(static_cast<int>(first_item->GetAbsoluteLeft() + 2),
                          static_cast<int>(first_item->GetAbsoluteTop() + 2)) == Status::ok);
  REQUIRE(view.mouse_down(0) == Status::ok);
  REQUIRE(view.mouse_up(0) == Status::ok);
  REQUIRE(access.last_name == "PerfMidiChannelA" && access.last_value == 0);
  REQUIRE(!view.popup_active());
  view.render();
  view.render();
  // Exercise the same router/backend arbitration as the installed editor.
  // These dp router bounds correspond to the rendered px fixture at 1:1.
  NodalRmlInputRouter router(access, 2275.0f, 1197.0f);
  router.load("<combo param='PerfMidiChannelA' style='left:220dp;top:25dp;width:80dp;height:20dp;'>"
              "</combo><button param='Lfo2Dest' valueOn='3' "
              "style='left:50dp;top:0dp;width:40dp;height:20dp;'></button>");
  // Browser rows and tree nodes inherit live template layout and scrolling.
  // The control router must not invent fixed rows or consume empty tree hits.
  access.page = 1;
  const auto selections_before_router = access.row_selections;
  REQUIRE(!router.down(1200.0f * 0.97f, 200.0f * 0.97f));
  router.up(1200.0f * 0.97f, 200.0f * 0.97f);
  REQUIRE(!router.down(200.0f * 0.97f, 200.0f * 0.97f));
  router.up(200.0f * 0.97f, 200.0f * 0.97f);
  REQUIRE(access.row_selections == selections_before_router);
  access.page = 2;
  router.set_popup_active_query([&view] { return view.popup_active(); });
  const auto click = [&](int x, int y) {
    const bool consumed = router.down(float(x), float(y));
    view.mouse_move(x, y);
    if (!consumed) view.mouse_down(0);
    router.up(float(x), float(y));
    if (!consumed) view.mouse_up(0);
    view.render();
    view.render();
    return consumed;
  };
  REQUIRE(!click(225, 30));
  REQUIRE(view.popup_active());
  const auto select_item = [&](int index) {
    auto* document = Rml::GetContext(0)->GetDocument(0);
    Rml::ElementList items;
    document->QuerySelectorAll(items, ".menuitem");
    if (index < 0 || index >= static_cast<int>(items.size())) return true;
    return click(static_cast<int>(items[index]->GetAbsoluteLeft() + 2),
                 static_cast<int>(items[index]->GetAbsoluteTop() + 2));
  };
  REQUIRE(!select_item(1));
  REQUIRE(!view.popup_active());
  REQUIRE(access.last_name == "PerfMidiChannelA" && access.last_value == 1);
  REQUIRE(!click(225, 30));
  REQUIRE(view.popup_active());
  REQUIRE(!select_item(2));
  REQUIRE(!view.popup_active());
  REQUIRE(access.last_name == "PerfMidiChannelA" && access.last_value == 2);
  // Upstream closes on outside down and lets the original target act.
  REQUIRE(!click(225, 30));
  REQUIRE(view.popup_active());
  REQUIRE(!click(55, 5));
  REQUIRE(!view.popup_active());
  REQUIRE(access.last_name == "Lfo2Dest" && access.last_value == 3);
  REQUIRE(click(55, 5));
  REQUIRE(access.last_name == "Lfo2Dest" && access.last_value == 3);

  REQUIRE(view.mouse_move(165, 5) == Status::ok);
  REQUIRE(view.mouse_down(0) == Status::ok);
  REQUIRE(view.mouse_move(180, 5) == Status::ok);
  REQUIRE(view.mouse_up(0) == Status::ok);
  REQUIRE(access.last_name == "Lfo2Dest" && access.last_value > 0);
  // The source knob also responds to the wheel and repeated clicks. These
  // routes must use the same host write seam.
  REQUIRE(view.mouse_wheel(165, -1.0f) == Status::ok);
  REQUIRE(access.last_name == "Lfo2Dest" && access.last_value >= 0);
  REQUIRE(view.mouse_move(165, 5) == Status::ok);
  REQUIRE(view.mouse_down(0) == Status::ok);
  REQUIRE(view.mouse_up(0) == Status::ok);
  REQUIRE(view.mouse_move(165, 5) == Status::ok);
  REQUIRE(view.mouse_down(0) == Status::ok);
  REQUIRE(view.mouse_up(0) == Status::ok);
  REQUIRE(access.last_name == "Lfo2Dest" && access.last_value >= 0);
  REQUIRE(view.select_browser_row(3, true) == Status::ok);
  REQUIRE(access.last_row == 3 && access.last_program_mode);
  REQUIRE(view.select_browser_row(4, false) == Status::rejected);
  REQUIRE(view.deselect_browser() == Status::ok);
  REQUIRE(access.deselected);
  view.render();
  REQUIRE(headless.frame_width() == 320 && headless.frame_height() == 200);
  REQUIRE(!headless.commands().empty());
  // This fixture intentionally contains invalid font bytes.  The production
  // asset provider must reject them; a permissive headless double must not
  // turn this into evidence that font loading works.
  REQUIRE(view.load_font_face("font.ttf", "Nodal", {}) == Status::rejected);
  REQUIRE(view.dispatch_lua("on_loaded") == Status::ok);
  REQUIRE(view.mouse_wheel(0.0f, -1.0f) == Status::ok);
  REQUIRE(view.mouse_leave() == Status::ok);
  REQUIRE(view.key_down(13) == Status::ok);
  REQUIRE(view.key_up(13) == Status::ok);
  REQUIRE(view.dirty("patchName") == Status::ok);
  REQUIRE(view.invoke_action("noop") == Status::rejected);
  REQUIRE(!click(225, 30));
  REQUIRE(view.popup_active());
  view.close();
  REQUIRE(!view.popup_active());
  REQUIRE(!view.is_open());
  // Backend::close() tears down RmlUi's global factory. The same view must
  // reopen and restore the registered source vocabulary before parsing again.
  REQUIRE(view.open(320, 200, "main.rml") == Status::ok);
  REQUIRE(view.is_open());
  view.close();
  REQUIRE(!view.is_open());
  // Split-point selections must come from actual menu items, even in the
  // region previously special-cased to return note 54 for every click.
  headless.add_asset("split.rml", "<rml><head><style>"
    ".menubox,.menucolumn{display:block;} .menuitem{display:block;width:21px;height:16px;}</style></head><body>"
    "<combo param='PerfSplitPoint' style='display:block;position:absolute;"
    "left:1850px;top:25px;width:80px;height:20px;'></combo></body></rml>");
  REQUIRE(view.open(2275, 1197, "split.rml") == Status::ok);
  router.load("<combo param='PerfSplitPoint' "
    "style='left:1850dp;top:25dp;width:80dp;height:20dp;'></combo>");
  view.render();
  view.render();
  REQUIRE(!click(1855, 30));
  REQUIRE(view.popup_active());
  REQUIRE(!select_item(0));
  REQUIRE(!view.popup_active());
  REQUIRE(access.last_name == "PerfSplitPoint" && access.last_value == 0);
  REQUIRE(!click(1855, 30));
  REQUIRE(view.popup_active());
  REQUIRE(!select_item(1));
  REQUIRE(!view.popup_active());
  REQUIRE(access.last_name == "PerfSplitPoint" && access.last_value == 1);
  view.close();
  REQUIRE(!view.popup_active());
  // Load unchanged upstream files, including the real cascade and fonts.
  // Checking computed boxes catches inline styles that silently defeat flex.
  const auto shared_root = std::filesystem::path(N2X_ROOT_PATH) /
      "source/framework/juce/jucePluginData";
  const auto skin_root = std::filesystem::path(N2X_ROOT_PATH) /
      "source/claudia/n2x/n2xJucePlugin/skins/n2xTrancy";
  for (const auto& root : {shared_root, skin_root}) {
    for (const auto& entry : std::filesystem::recursive_directory_iterator(root)) {
      if (!entry.is_regular_file()) continue;
      std::ifstream input(entry.path(), std::ios::binary);
      REQUIRE(input.good());
      headless.add_asset(std::filesystem::relative(entry.path(), root).generic_string(),
          std::string(std::istreambuf_iterator<char>(input), {}));
    }
  }
  REQUIRE(view.open(2275, 1197) == Status::ok);
  REQUIRE(view.load_font_face("Roboto-VariableFont_wdth_wght.ttf", "Roboto") == Status::ok);
  REQUIRE(view.load_font_face("Roboto-Italic-VariableFont_wdth_wght.ttf", "Roboto") == Status::ok);
  REQUIRE(view.load_font_face("DSEG7Classic-BoldItalic.ttf", "DSEG7 Classic") == Status::ok);
  REQUIRE(view.load_font_face("DSEG14Classic-BoldItalic.ttf", "DSEG14 Classic") == Status::ok);
  REQUIRE(view.load_document("n2xTrancy.rml") == Status::ok);
  view.render();
  view.render();
  auto* document = Rml::GetContext(0)->GetDocument(0);
  // Hardware menus enumerate only at opening and retain IDs across reorder.
  auto* midi_in = document->GetElementById("MidiIn");
  auto* midi_out = document->GetElementById("MidiOut");
  REQUIRE(midi_in && midi_out);
  const auto midi_item = [&](int value) {
    Rml::ElementList menus; document->QuerySelectorAll(menus, ".menubox");
    for (auto* menu : menus) {
      if (menu->GetProperty<Rml::Style::Display>("display") == Rml::Style::Display::None) continue;
      if (auto* item = menu->QuerySelector("[data-pulp-combo-value='" + std::to_string(value) + "']")) return item;
    }
    return static_cast<Rml::Element*>(nullptr);
  };
  REQUIRE(access.midi_enumerations == 0);
  midi_in->DispatchEvent(Rml::EventId::Click, {});
  REQUIRE(access.midi_enumerations == 1);
  REQUIRE(midi_item(0) && midi_item(1) && midi_item(2));
  std::swap(access.midi_input.ports[0], access.midi_input.ports[1]);
  midi_item(1)->DispatchEvent(Rml::EventId::Click, {});
  REQUIRE(access.midi_input.selected_id == "first");
  view.render();
  REQUIRE(midi_in->QuerySelector("combotext")->GetInnerRML() == "Same name");
  const auto enumerations = access.midi_enumerations;
  for (int i = 0; i < 10; ++i) view.render();
  REQUIRE(access.midi_enumerations == enumerations);
  midi_out->DispatchEvent(Rml::EventId::Click, {});
  REQUIRE(midi_item(1));
  midi_item(1)->DispatchEvent(Rml::EventId::Click, {});
  REQUIRE(access.midi_output.selected_id == "out" && access.midi_input.selected_id == "first");
  access.midi_fail = true;
  midi_in->DispatchEvent(Rml::EventId::Click, {});
  REQUIRE(midi_item(1));
  midi_item(1)->DispatchEvent(Rml::EventId::Click, {});
  REQUIRE(access.midi_input.selected_id.empty());
  REQUIRE(midi_in->HasAttribute("data-midi-error") && midi_item(-1));
  REQUIRE(midi_item(-1)->GetInnerRML().find("&lt;device&gt;") != std::string::npos);
  midi_item(-1)->DispatchEvent(Rml::EventId::Click, {});
  REQUIRE(midi_in->GetAttribute<Rml::String>("data-open", "") == "0");
  access.midi_fail = false;
  access.midi_input.ports.clear();
  midi_in->DispatchEvent(Rml::EventId::Click, {});
  REQUIRE(midi_item(0) && !midi_item(1));
  midi_item(0)->DispatchEvent(Rml::EventId::Click, {});
  REQUIRE(access.midi_input.selected_id.empty());

  // Exercise the actual unchanged source knobs across ordinary, signed, and
  // narrow ranges. Expected values come from the upstream parameter JSON.
  struct KnobCase { const char* name; int minimum, maximum, default_value; };
  for (const auto& test : {KnobCase{"MasterVolume", 0, 255, 0},
                          KnobCase{"Cutoff", 0, 127, 127},
                          KnobCase{"O2Pitch", 0, 120, 60},
                          KnobCase{"PerfUnisonDetune", 0, 8, 0},
                          KnobCase{"PerfMasterTune", -99, 99, 0},
                          KnobCase{"PerfBendRange", 0, 8, 0}}) {
    auto* knob = document->GetElementById(test.name);
    REQUIRE(knob && knob->GetTagName() == "knob");
    if (test.name == std::string_view("MasterVolume")) {
      REQUIRE(!knob->HasAttribute("param"));
      REQUIRE(knob->GetAttribute<float>("value", -1) == 255);
    }
    REQUIRE(nodal_knob_min(test.name) == test.minimum);
    REQUIRE(nodal_knob_max(test.name) == test.maximum);
    REQUIRE(nodal_knob_default(test.name) == test.default_value);
    const auto prefix = knob->GetProperty<Rml::String>("spriteprefix");
    REQUIRE(!prefix.empty());
    update_nodal_knob_sprite(*knob, test.minimum);
    REQUIRE(knob->GetAttribute<Rml::String>("data-pulp-knob-frame", "") == prefix + "000");
    update_nodal_knob_sprite(*knob, test.maximum);
    REQUIRE(knob->GetAttribute<Rml::String>("data-pulp-knob-frame", "") == prefix + "127");
    REQUIRE(knob->GetProperty<Rml::String>("decorator").find("knob_big_127") != Rml::String::npos);
    knob->SetAttribute("value", test.minimum);
    Rml::Dictionary wheel_parameters;
    wheel_parameters["wheel_delta_y"] = -1.0f;
    wheel_parameters["ctrl_key"] = 1;
    knob->DispatchEvent(Rml::EventId::Mousescroll, wheel_parameters);
    REQUIRE(access.last_name == test.name && access.last_value == test.minimum + 1);
    knob->DispatchEvent(Rml::EventId::Dblclick, {});
    REQUIRE(access.last_value == test.default_value);
    knob->SetAttribute("value", test.minimum);
    Rml::Dictionary drag_parameters;
    drag_parameters["mouse_x"] = 0.0f;
    drag_parameters["mouse_y"] = 0.0f;
    knob->DispatchEvent(Rml::EventId::Mousedown, drag_parameters);
    drag_parameters["mouse_x"] = 150.0f;
    knob->DispatchEvent(Rml::EventId::Drag, drag_parameters);
    REQUIRE(access.last_name == test.name && access.last_value == test.maximum);
    // Close the press as the host does; an open gesture deliberately keeps
    // model feedback from overwriting the knob (fdc5eb87d).
    knob->DispatchEvent(Rml::EventId::Mouseup, {});
    // The compatibility router shares that range, including negative minima.
    NodalRmlInputRouter range_router(access, 2275, 1197);
    range_router.load(std::string(test.name == std::string_view("MasterVolume") ? "<knob id='" : "<knob param='") + test.name +
                      "' style='left:10dp;top:10dp;width:40dp;height:40dp;'/>");
    REQUIRE(range_router.down(20, 20));
    range_router.drag(170, 20);
    REQUIRE(access.last_value == test.maximum);
    range_router.up(170, 20);
    REQUIRE(range_router.down(20, 20));
    range_router.drag(-130, 20);
    REQUIRE(access.last_value == test.minimum);
    range_router.up(-130, 20);
  }
  // Original VM Map pairs sensitivity with its base: it paints base+offset
  // on the base range and edits the offset only while VM mode is enabled.
  auto* cutoff_knob = document->GetElementById("Cutoff");
  auto* sensitivity_knob = document->GetElementById("CutoffSens");
  REQUIRE(cutoff_knob && sensitivity_knob);
  for (int offset : {0, 20, -20, -128, 127, 0}) {
    access.cutoff_sens = offset;
    view.render();
    REQUIRE(sensitivity_knob->GetAttribute<int>("value", -999) == std::clamp(64 + offset, 0, 127));
    REQUIRE(sensitivity_knob->GetAttribute<int>("default", -1) == 64);
    REQUIRE(sensitivity_knob->GetAttribute<int>("min", -1) == 0);
    REQUIRE(sensitivity_knob->GetAttribute<int>("max", -1) == 127);
    REQUIRE(sensitivity_knob->GetProperty<float>("opacity") == (offset ? 1.0f : 0.0f));
    // Opacity is not composited by the paint backend, so a zero offset must
    // also drop the sprite; a nonzero one must paint its frame again.
    if (offset == 0) {
      REQUIRE(!sensitivity_knob->HasAttribute("data-pulp-knob-frame"));
    } else {
      REQUIRE(sensitivity_knob->HasAttribute("data-pulp-knob-frame"));
    }
  }
  REQUIRE(sensitivity_knob->GetAttribute<float>("speedScaleShift", 0) == 1.0f);
  for (bool vm_enabled : {false, true, false}) {
    access.vm_map_mode = vm_enabled;
    view.render();
    REQUIRE(cutoff_knob->GetProperty<Rml::Style::PointerEvents>("pointer-events") ==
            (vm_enabled ? Rml::Style::PointerEvents::None : Rml::Style::PointerEvents::Auto));
    REQUIRE(sensitivity_knob->GetProperty<Rml::Style::PointerEvents>("pointer-events") ==
            (vm_enabled ? Rml::Style::PointerEvents::Auto : Rml::Style::PointerEvents::None));
    REQUIRE(cutoff_knob->GetDisplay() != Rml::Style::Display::None);
    Rml::Dictionary wheel;
    wheel["wheel_delta_y"] = -1.0f;
    wheel["ctrl_key"] = 1;
    const auto writes = access.parameter_writes;
    auto* inactive = vm_enabled ? cutoff_knob : sensitivity_knob;
    inactive->DispatchEvent(Rml::EventId::Mousescroll, wheel);
    REQUIRE(access.parameter_writes == writes);
    auto* active = vm_enabled ? sensitivity_knob : cutoff_knob;
    active->DispatchEvent(Rml::EventId::Mousescroll, wheel);
    REQUIRE(access.last_name == (vm_enabled ? "CutoffSens" : "Cutoff"));
    REQUIRE(access.last_value == (vm_enabled ? 1 : 65));
    active->DispatchEvent(Rml::EventId::Dblclick, {});
    REQUIRE(access.last_value == (vm_enabled ? 0 : 127));
  }
  access.vm_map_mode = true;
  view.render();
  Rml::Dictionary vm_drag;
  vm_drag["mouse_x"] = 0.0f;
  vm_drag["mouse_y"] = 0.0f;
  sensitivity_knob->DispatchEvent(Rml::EventId::Mousedown, vm_drag);
  vm_drag["mouse_x"] = 150.0f;
  vm_drag["shift_key"] = 1;
  sensitivity_knob->DispatchEvent(Rml::EventId::Drag, vm_drag);
  REQUIRE(access.last_name == "CutoffSens" && access.last_value == 63);
  sensitivity_knob->DispatchEvent(Rml::EventId::Mouseup, {});
  {
    // A right-click belongs to the parameter under it, so the editor's own
    // menu is offered only where no parameter control is.
    NodalRmlInputRouter context_router(access, 2275, 1197);
    context_router.load("<knob param='Cutoff' style='left:10dp;top:10dp;width:40dp;height:40dp;'/>");
    REQUIRE(context_router.parameter_at(20, 20));
    REQUIRE(context_router.parameter_at(52, 30));  // inside the knob's pointer slop
    REQUIRE(!context_router.parameter_at(300, 300));
  }
  NodalRmlInputRouter vm_router(access, 2275, 1197);
  vm_router.load("<knob param='Cutoff' style='left:10dp;top:10dp;width:40dp;height:40dp;'/>"
                 "<knob param='CutoffSens' style='left:10dp;top:10dp;width:40dp;height:40dp;'/>");
  for (bool vm_enabled : {false, true}) {
    access.vm_map_mode = vm_enabled;
    REQUIRE(vm_router.down(20, 20));
    vm_router.drag(170, 20);
    REQUIRE(access.last_name == (vm_enabled ? "CutoffSens" : "Cutoff"));
    REQUIRE(access.last_value == (vm_enabled ? 63 : 127));
    vm_router.up(170, 20);
  }
  access.vm_map_mode = false;
  // Real pointer input: RmlUi sends Mouseup to the element under the
  // pointer, so a knob drag released outside the knob reaches the knob only
  // as Dragend. The host gesture must still close, and the knob must resume
  // following host feedback once released.
  {
    // This fixture loads the source document without the production page
    // filter, so hide the overlapping inactive page roots for hit testing.
    for (const auto* id : {"page_2_browser", "page_3_perf"})
      if (auto* page = document->GetElementById(id)) page->SetProperty("display", "none");
    view.render();
    const auto origin = cutoff_knob->GetAbsoluteOffset(Rml::BoxArea::Border);
    const auto extent = cutoff_knob->GetBox().GetSize(Rml::BoxArea::Border);
    const int x = static_cast<int>(origin.x + extent.x / 2);
    const int y = static_cast<int>(origin.y + extent.y / 2);
    const auto gestures_before = access.gestures.size();
    REQUIRE(view.mouse_move(x, y) == Status::ok);
    REQUIRE(Rml::GetContext(0)->GetHoverElement() == cutoff_knob);
    REQUIRE(view.mouse_down(0) == Status::ok);
    REQUIRE(view.mouse_move(x + 40, y - 40) == Status::ok);
    REQUIRE(view.mouse_move(5, 1190) == Status::ok);
    REQUIRE(Rml::GetContext(0)->GetHoverElement() != cutoff_knob);
    REQUIRE(view.mouse_up(0) == Status::ok);
    REQUIRE(access.gestures.size() == gestures_before + 2);
    REQUIRE(access.gestures[gestures_before] == "begin:Cutoff");
    REQUIRE(access.gestures[gestures_before + 1] == "end:Cutoff");
    access.cutoff = 40;
    view.render();
    REQUIRE(cutoff_knob->GetAttribute<int>("value", -1) == 40);
    access.cutoff = 64;
    view.render();
    for (const auto* id : {"page_2_browser", "page_3_perf"})
      if (auto* page = document->GetElementById(id)) page->RemoveProperty("display");
    view.render();
  }
  // Special source buttons have no param attribute. They project product
  // feedback without manufacturing writes or optimistic hold acknowledgments.
  const auto writes_before_feedback = access.parameter_writes;
  const auto actions_before_feedback = access.button_actions;
  auto* arp_enabled = document->GetElementById("ArpEnabled");
  auto* arp_hold = document->GetElementById("ArpHold");
  auto* program = document->GetElementById("Program");
  auto* performance = document->GetElementById("Performance");
  auto* vm_map = document->GetElementById("VMMAP");
  auto* main_tab = document->GetElementById("button_1_main");
  auto* browser_tab = document->GetElementById("button_2_browser");
  auto* perf_tab = document->GetElementById("button_3_perf");
  REQUIRE(arp_enabled && arp_hold && program && performance && vm_map &&
          main_tab && browser_tab && perf_tab);
  for (std::uint8_t page = 0; page != 3; ++page) {
    access.page = page;
    view.render();
    REQUIRE(main_tab->IsPseudoClassSet("checked") == (page == 0));
    REQUIRE(browser_tab->IsPseudoClassSet("checked") == (page == 1));
    REQUIRE(perf_tab->IsPseudoClassSet("checked") == (page == 2));
  }
  for (uint8_t part = 0; part != 4; ++part) {
    access.selected_part = part;
    view.render();
    for (uint8_t other = 0; other != 4; ++other) {
      const auto id = std::string("PerfSlotActive") + static_cast<char>('A' + other);
      auto* slot = document->GetElementById(id);
      REQUIRE(slot && !slot->HasAttribute("param"));
      REQUIRE(slot->IsPseudoClassSet("checked") == (part == other));
    }
  }
  for (int channel : {0, 1, 15, 16, 0}) {
    access.midi_channel = channel;
    view.render();
    for (char part : {'A', 'B', 'C', 'D'}) {
      auto* lamp = document->GetElementById(std::string("PerfMidiChannel") + part);
      REQUIRE(lamp);
      REQUIRE(lamp->IsPseudoClassSet("checked") == (channel <= 15));
      REQUIRE(lamp->GetProperty<float>("opacity") ==
              (channel > 0 && channel <= 15 ? 0.5f : 1.0f));
      lamp->DispatchEvent(Rml::EventId::Click, {});
      REQUIRE(access.button_actions == actions_before_feedback);
      REQUIRE(access.parameter_writes == writes_before_feedback);
    }
  }
  for (int destination = 0; destination <= 8; ++destination) {
    access.lfo2_dest = destination;
    view.render();
    REQUIRE(arp_enabled->IsPseudoClassSet("checked") ==
            (destination != 3 && destination != 4 && destination != 7));
  }
  for (bool enabled : {false, true, false}) {
    access.hold_lit = enabled;
    access.program_mode = enabled;
    access.vm_map_mode = enabled;
    view.render();
    REQUIRE(arp_hold->IsPseudoClassSet("checked") == enabled);
    REQUIRE(program->IsPseudoClassSet("checked") == enabled);
    REQUIRE(performance->IsPseudoClassSet("checked") == !enabled);
    REQUIRE(vm_map->IsPseudoClassSet("checked") == enabled);
  }
  REQUIRE(access.parameter_writes == writes_before_feedback);
  REQUIRE(access.button_actions == actions_before_feedback);
  arp_hold->DispatchEvent(Rml::EventId::Click, {});
  view.render();
  REQUIRE(!arp_hold->IsPseudoClassSet("checked"));
  REQUIRE(access.button_actions == actions_before_feedback + 1);
  REQUIRE(access.parameter_writes == writes_before_feedback);
  REQUIRE(!nodal_rml_special_button_feedback(access, "UnknownButton"));
  access.selected_part = 0;
  access.midi_channel = 16;
  access.lfo2_dest = 4;
  // Real skin selectors must reflect worker/host values, including clearing
  // the prior radio light. This catches a view that updates only attributes.
  auto* auto_button = document->GetElementById("Auto_LED");
  auto* voice_poly = document->GetElementById("VoiceMode_1");
  auto* voice_legato = document->GetElementById("VoiceMode_2");
  auto* voice_mono = document->GetElementById("VoiceMode_3");
  REQUIRE(auto_button && voice_poly && voice_legato && voice_mono);
  REQUIRE(auto_button->IsPseudoClassSet("checked"));
  REQUIRE(voice_poly->IsPseudoClassSet("checked"));
  REQUIRE(!voice_legato->IsPseudoClassSet("checked"));
  REQUIRE(!voice_mono->IsPseudoClassSet("checked"));
  const auto last_write = access.last_value;
  access.auto_value = 0;
  access.voice_mode = 0;
  view.render();
  view.render();
  REQUIRE(!auto_button->IsPseudoClassSet("checked"));
  REQUIRE(!voice_poly->IsPseudoClassSet("checked"));
  REQUIRE(voice_mono->IsPseudoClassSet("checked"));
  REQUIRE(access.last_value == last_write);
  // These source combos intentionally have no param: upstream binds them
  // through n2xOutputMode. Exercise actual DOM popup/write/readback behavior.
  for (const auto* id : {"PerfOutModeAB", "PerfOutModeCD"}) {
    auto* combo = document->GetElementById(id);
    REQUIRE(combo && !combo->HasAttribute("param"));
    const int selected = std::string_view(id) == "PerfOutModeAB" ? 3 : 4;
    const auto binding = nodal_rml_combo_binding("", id);
    combo->DispatchEvent(Rml::EventId::Click, {});
    view.render();
    Rml::ElementList output_menus;
    document->QuerySelectorAll(output_menus, ".menubox");
    Rml::Element* output_menu = nullptr;
    for (auto* candidate : output_menus)
      if (candidate->GetDisplay() != Rml::Style::Display::None) output_menu = candidate;
    REQUIRE(output_menu);
    auto* item = output_menu->QuerySelector("[data-pulp-combo-value='" + std::to_string(selected) + "']");
    REQUIRE(item);
    item->DispatchEvent(Rml::EventId::Click, {});
    REQUIRE(access.last_name == binding && access.last_value == selected);
    REQUIRE(access.gestures.size() >= 2);
    REQUIRE(access.gestures[access.gestures.size() - 2] == "begin:" + binding);
    REQUIRE(access.gestures.back() == "end:" + binding);
    view.render();
    view.render();
    REQUIRE(combo->GetAttribute<int>("value", -1) == selected);
    REQUIRE(combo->QuerySelector("combotext")->GetInnerRML() ==
            Rml::StringUtilities::EncodeRml(nodal_rml_combo_text(binding, selected)));
    // External feedback must update the text without invoking another write.
    if (selected == 3) access.output_ab = 1; else access.output_cd = 2;
    view.render();
    REQUIRE(combo->GetAttribute<int>("value", -1) == (selected == 3 ? 1 : 2));
    REQUIRE(access.last_value == selected);
  }
  auto* skin_combo = document->GetElementById("PerfMidiChannelA_CMB");
  REQUIRE(skin_combo);
  REQUIRE(skin_combo->GetProperty<int>("items-per-column") == 16);
  skin_combo->DispatchEvent(Rml::EventId::Click, {});
  view.render();
  view.render();
  Rml::ElementList midi_menus;
  document->QuerySelectorAll(midi_menus, ".menubox");
  Rml::Element* menu = nullptr;
  for (auto* candidate : midi_menus)
    if (candidate->GetDisplay() != Rml::Style::Display::None) menu = candidate;
  REQUIRE(menu && menu->GetNumChildren() == 2);
  REQUIRE(menu->GetDisplay() == Rml::Style::Display::Flex);
  auto* column0 = menu->GetChild(0);
  auto* column1 = menu->GetChild(1);
  REQUIRE(column0->GetNumChildren() == 16);
  REQUIRE(column1->GetNumChildren() == 1);
  REQUIRE(column1->GetAbsoluteLeft() > column0->GetAbsoluteLeft());
  REQUIRE(std::abs(column1->GetAbsoluteTop() - column0->GetAbsoluteTop()) < 1.0f);
  REQUIRE(column0->GetChild(0)->GetOffsetHeight() > 0);
  REQUIRE(!column0->GetChild(0)->GetLocalProperty("width"));
  REQUIRE(menu->GetAbsoluteLeft() >= 0 && menu->GetAbsoluteTop() >= 0);
  REQUIRE(menu->GetAbsoluteLeft() + menu->GetOffsetWidth() <= 2275.1f);
  REQUIRE(menu->GetAbsoluteTop() + menu->GetOffsetHeight() <= 1197.1f);
  REQUIRE(view.key_down(Rml::Input::KI_ESCAPE) == Status::ok);
  REQUIRE(!view.popup_active());
  // Reopening restores the stylesheet display value rather than display:block.
  skin_combo->DispatchEvent(Rml::EventId::Click, {});
  view.render();
  REQUIRE(menu->GetDisplay() == Rml::Style::Display::Flex);
  REQUIRE(view.key_down(Rml::Input::KI_ESCAPE) == Status::ok);
  REQUIRE(!view.popup_active());
  // The unchanged source split menu reaches the right edge. Exercise the
  // production fit transform and verify projected viewport bounds, not raw
  // context pixels against the unscaled 2275x1197 document coordinates.
  Rml::GetContext(0)->SetDimensions({840, 442});
  document->SetProperty("transform", "scale(0.369231)");
  document->SetProperty("transform-origin", "0% 0%");
  view.render();
  view.render();
  auto* split_combo = document->GetElementById("PerfSplitPoint");
  REQUIRE(split_combo);
  split_combo->DispatchEvent(Rml::EventId::Click, {});
  view.render();
  view.render();
  Rml::ElementList menus;
  document->QuerySelectorAll(menus, ".menubox");
  Rml::Element* split_menu = nullptr;
  for (auto* candidate : menus)
    if (candidate->GetDisplay() != Rml::Style::Display::None) split_menu = candidate;
  REQUIRE(split_menu && split_menu->GetNumChildren() == 8);
  Rml::Vector2f viewport_low{0, 0}, viewport_high{840, 442};
  REQUIRE(document->Project(viewport_low) && document->Project(viewport_high));
  REQUIRE(split_menu->GetAbsoluteLeft() >= viewport_low.x - 0.1f);
  REQUIRE(split_menu->GetAbsoluteTop() >= viewport_low.y - 0.1f);
  REQUIRE(split_menu->GetAbsoluteLeft() + split_menu->GetOffsetWidth() <= viewport_high.x + 0.1f);
  REQUIRE(split_menu->GetAbsoluteTop() + split_menu->GetOffsetHeight() <= viewport_high.y + 0.1f);
  REQUIRE(view.key_down(Rml::Input::KI_ESCAPE) == Status::ok);
  REQUIRE(!view.popup_active());
  view.close();
  std::remove(combo_receipt.c_str());
  unsetenv("PULP_GUI_PROBE_COMBO_LABELS");
  std::puts("NODAL_RML_BACKEND_VIEW_PASS");
}
