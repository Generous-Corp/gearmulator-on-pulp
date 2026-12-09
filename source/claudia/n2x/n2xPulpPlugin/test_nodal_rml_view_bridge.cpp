#include "nodal_rml_view.hpp"
#include "nodal_resize_grip.hpp"

#include <RmlUi/Core/ComputedValues.h>

#include <pulp/canvas/recording_canvas.hpp>
#include <pulp/format/view_bridge.hpp>
#include <pulp/state/store.hpp>

#include <cassert>
#include <algorithm>
#include <cmath>
#include <map>
#include <utility>
#include <vector>
#include <string>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <fstream>

using namespace pulp_importer_native_nodal;

namespace {
void require(bool condition, const char* message) {
  if (!condition) {
    std::fprintf(stderr, "NODAL_RML_VIEW_BRIDGE_FAIL: %s\n", message);
    std::abort();
  }
}
class Access final : public NodalRmlHostAccess {
 public:
  std::optional<NodalProductModelSnapshot> rml_snapshot() const override {
    return snapshot;
  }
  NodalStoreSelectionState::Snapshot rml_selection() const override { return {}; }
  uint64_t rml_model_generation() const override { return generation; }
  bool rml_write_lfo2_dest(int) override { return true; }
  bool rml_write_parameter(std::string_view, int) override { ++parameter_writes; ++generation; return true; }
  void rml_begin_parameter_gesture(std::string_view) override { ++gesture_begins; }
  void rml_end_parameter_gesture(std::string_view) override { ++gesture_ends; }
  bool rml_select_row(std::uint32_t, bool) override { return true; }
  bool rml_step_preset(bool) override { return true; }
  std::optional<NodalRmlMidiNote> rml_poll_midi_note() override { return std::nullopt; }
  void rml_deselect() override {}
  bool rml_select_page(uint8_t value) override {
    if (value >= 3) return false;
    page = value;
    return true;
  }
  uint8_t rml_page() const override { return page; }
  bool rml_button_action(std::string_view action) override {
    if (action == "Panic") ++panic_actions;
    return action == "Panic";
  }
  std::optional<NodalProductModelSnapshot> snapshot = NodalProductModelSnapshot{};
  int panic_actions = 0;
  int parameter_writes = 0;
  int gesture_begins = 0;
  int gesture_ends = 0;
  uint64_t generation = 1;
  uint8_t page = 0;
};

class Assets final : public pulp::view::rmlui::AssetProvider {
 public:
  pulp::view::rmlui::Status load(std::string_view path,
                                 pulp::view::rmlui::Asset& out) override {
    const auto it = files.find(std::string(path));
    if (it == files.end()) return pulp::view::rmlui::Status::missing_asset;
    out = {it->first, it->second};
    return pulp::view::rmlui::Status::ok;
  }
  std::map<std::string, std::string> files;
};

class Renderer final : public pulp::view::rmlui::RenderInterface {
 public:
  void begin_frame(std::uint32_t, std::uint32_t) override { ++begins; }
  void submit(const pulp::view::rmlui::DrawCommand&) override { ++commands; }
  void end_frame() override { ++ends; }
  int begins = 0;
  int commands = 0;
  int ends = 0;
};

class Lua final : public pulp::view::rmlui::LuaInterface {
 public:
  pulp::view::rmlui::Status load(std::string_view, std::string_view) override {
    ++loads;
    return pulp::view::rmlui::Status::ok;
  }
  pulp::view::rmlui::Status dispatch(std::string_view) override {
    ++dispatches;
    return pulp::view::rmlui::Status::ok;
  }
  int loads = 0;
  int dispatches = 0;
};

// An owned provider over the shared headless fixture, so a view can be built
// through the production (owning) constructor.
class ForwardAssets final : public pulp::view::rmlui::AssetProvider {
 public:
  explicit ForwardAssets(pulp::view::rmlui::Headless& headless) : headless_(headless) { ++live; }
  ~ForwardAssets() override { --live; }
  // Sessions own their providers, so this counts sessions still alive.
  static inline int live = 0;
  pulp::view::rmlui::Status load(std::string_view path,
                                 pulp::view::rmlui::Asset& out) override {
    return headless_.load(path, out);
  }
 private:
  pulp::view::rmlui::Headless& headless_;
};

std::unique_ptr<NodalRmlView> owned_view(pulp::view::rmlui::Headless& headless,
                                         Access& access, std::uint32_t width,
                                         std::uint32_t height) {
  auto lua = std::make_unique<Lua>();
  return std::make_unique<NodalRmlView>(std::make_unique<ForwardAssets>(headless),
                                        std::move(lua), nullptr, access, width, height,
                                        "main.rml");
}

// Valid only while some session is open: RmlUi's globals are torn down with
// the last context.
std::string active_context_name() {
  return Rml::GetNumContexts() == 1 ? Rml::GetContext(0)->GetName() : std::string{};
}

class WheelListener final : public Rml::EventListener {
 public:
  void ProcessEvent(Rml::Event& event) override {
    ++events;
    delta_y = event.GetParameter<float>("wheel_delta_y", 0.0f);
    control = event.GetParameter<int>("ctrl_key", 0);
    shift = event.GetParameter<int>("shift_key", 0);
  }
  int events = 0, control = 0, shift = 0;
  float delta_y = 0;
};

class Processor final : public pulp::format::Processor {
 public:
  Processor(pulp::view::rmlui::Headless& headless, Access& access)
      : assets_(headless), renderer_(headless), lua_(headless),
        access_(access), actions_(access) {}

  pulp::format::PluginDescriptor descriptor() const override {
    return {.name = "Nodal RmlUi View Bridge", .manufacturer = "Pulp Importer",
            .bundle_id = "com.pulp.importer.nodal-rml-view-bridge", .version = "1.0.0",
            .category = pulp::format::PluginCategory::Instrument};
  }
  void define_parameters(pulp::state::StateStore&) override {}
  void prepare(const pulp::format::PrepareContext&) override {}
  void process(pulp::audio::BufferView<float>&,
               const pulp::audio::BufferView<const float>&,
               pulp::midi::MidiBuffer&, pulp::midi::MidiBuffer&,
               const pulp::format::ProcessContext&) override {}
  pulp::format::ViewSize view_size() const override { return {320, 200, 320, 200, 640, 400}; }
  std::unique_ptr<pulp::view::View> create_view() override {
    return std::make_unique<NodalRmlView>(assets_, renderer_, lua_, &actions_, access_, 320, 200,
                                          "main.rml");
  }
  pulp::view::rmlui::Headless& assets_;
  pulp::view::rmlui::Headless& renderer_;
  pulp::view::rmlui::Headless& lua_;
  Access& access_;
  NodalRmlActionSink actions_;
};
}  // namespace

int main() {
  pulp::view::rmlui::Headless headless;
  headless.add_asset("main.rml", "<rml><body><button id='Panic' style='width:40px;height:20px'><buttonhittest style='display:block;width:80px;height:20px'></buttonhittest></button><knob id='Cutoff' param='Cutoff' style='left:200dp;top:100dp;width:113dp;height:113dp'></knob><div id='scroll' style='position:absolute;left:50px;top:80px;width:100px;height:40px;overflow-y:auto;'><div style='display:block;width:80px;height:240px;background-color:#204060;'></div></div></body></rml>");
  const auto add_font = [&headless](const char* name) {
    const std::string base = std::string(name).starts_with("Roboto")
        ? std::string(N2X_ROOT_PATH) + "/source/framework/juce/jucePluginData/"
        : std::string(N2X_ROOT_PATH) + "/source/claudia/n2x/n2xJucePlugin/skins/n2xTrancy/";
    std::ifstream input(base + name, std::ios::binary);
    require(input.good(), "test font fixture");
    std::string bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    headless.add_asset(name, std::move(bytes));
  };
  add_font("DSEG14Classic-BoldItalic.ttf");
  add_font("DSEG7Classic-BoldItalic.ttf");
  add_font("Roboto-VariableFont_wdth_wght.ttf");
  add_font("Roboto-Italic-VariableFont_wdth_wght.ttf");
  Access access;
  Processor processor(headless, access);
  pulp::state::StateStore store;
  processor.set_state_store(&store);
  processor.define_parameters(store);
  pulp::format::ViewBridge bridge(processor, store);
  require(bridge.open(), "ViewBridge open");
  require(bridge.view() != nullptr, "ViewBridge view");
  auto* view = dynamic_cast<NodalRmlView*>(bridge.view());
  require(view != nullptr, "NodalRmlView dynamic cast");
  if (!view->document_open())
    std::fprintf(stderr, "NODAL_RML_VIEW_STATUS=%d\n", static_cast<int>(view->status()));
  require(view->document_open(), "Rml document open");
  pulp::canvas::RecordingCanvas canvas;
  view->paint(canvas);
  require(view->rendered(), "Rml view rendered");
  require(!canvas.commands().empty(), "Canvas received RmlUi commands");
  // A host write advances the publication edge. The next frame runs the
  // edge-triggered dirty pass so RmlUi does not retain stale readouts/LEDs.
  access.snapshot->patch_name = "Updated by host";
  ++access.generation;
  const auto damage_before_host = pulp::view::View::damage_request_count();
  view->advance_animations(1.0f / 60.0f);
  require(pulp::view::View::damage_request_count() > damage_before_host,
          "host publication schedules a frame without pointer input");
  view->paint(canvas);
  const auto damage_after_host = pulp::view::View::damage_request_count();
  view->advance_animations(1.0f / 60.0f);
  require(pulp::view::View::damage_request_count() == damage_after_host,
          "unchanged idle model does not schedule continuous frames");
  pulp::view::rmlui::ModelValue readback;
  NodalRmlModelHost model(access);
  require(model.read("patchName", readback) ==
              pulp::view::rmlui::Status::ok &&
          readback.string == "Updated by host",
          "host write visible to Rml model readback");
  // The compatibility router owns product controls. A click must not also
  // reach RmlUi's source Click handler, which would invoke momentary actions
  // twice on mouse-up.
  view->on_mouse_down({5.0f, 5.0f});
  view->on_mouse_up({5.0f, 5.0f});
  require(access.panic_actions == 1, "RmlUi action routed exactly once");
  constexpr float fit = std::min(320.0f / 2275.0f, 200.0f / 1197.0f);
  view->on_mouse_down({250.0f * fit, 150.0f * fit});
  const auto damage_before_drag = pulp::view::View::damage_request_count();
  view->on_mouse_drag({300.0f * fit, 150.0f * fit});
  require(access.parameter_writes == 1, "production router handles the knob drag");
  require(pulp::view::View::damage_request_count() > damage_before_drag,
          "pointer motion schedules a frame instead of waiting for another click");
  view->on_mouse_up({300.0f * fit, 150.0f * fit});
  require(access.gesture_begins == 1 && access.gesture_ends == 1,
          "knob drag brackets one host automation gesture");
  bridge.notify_attached();
  bridge.close();
  require(!bridge.is_open(), "ViewBridge close");
  {
    // Exercise the host's real wheel dispatcher with an offset editor and
    // no preceding hover event. Root coordinates must reach the local list.
    pulp::view::View host;
    host.set_bounds({0, 0, 640, 400});
    auto editor = processor.create_view();
    auto* nested = dynamic_cast<NodalRmlView*>(editor.get());
    require(nested && nested->document_open(), "nested Rml editor open");
    host.add_child(std::move(editor));
    nested->set_bounds({200, 100, 320, 200});
    nested->paint(canvas);
    auto* context = Rml::GetContext(0);
    require(context != nullptr, "nested Rml context");
    auto* scroll = context->GetDocument(0)->GetElementById("scroll");
    require(scroll && scroll->GetScrollHeight() > scroll->GetClientHeight(),
            "wheel fixture has scroll range");
    WheelListener listener;
    scroll->AddEventListener(Rml::EventId::Mousescroll, &listener);
    context->SetDefaultScrollBehavior(Rml::ScrollBehavior::Instant, 1.0f);
    const auto damage_before_wheel = pulp::view::View::damage_request_count();
    pulp::view::deliver_mouse_wheel(host, {260, 190}, 0.0f, 40.0f,
                                    pulp::view::kModCtrl, {});
    require(listener.events == 1, "host wheel reaches Rml exactly once");
    require(listener.delta_y == 0.5f, "host pixels convert to Rml wheel units");
    require(listener.control == 1 && listener.shift == 0, "wheel modifiers mapped to Rml");
    require(scroll->GetScrollTop() == 40.0f, "wheel scrolls the hovered list without prior motion");
    require(pulp::view::View::damage_request_count() > damage_before_wheel,
            "wheel schedules a visible frame");
    context->SetDefaultScrollBehavior(Rml::ScrollBehavior::Smooth, 1.0f);
    pulp::view::deliver_mouse_wheel(host, {260, 190}, 0.0f, 40.0f, {});
    require(listener.events == 2, "second host wheel remains single delivery");
    nested->paint(canvas);
    const auto damage_during_scroll = pulp::view::View::damage_request_count();
    nested->advance_animations(1.0f / 60.0f);
    require(pulp::view::View::damage_request_count() > damage_during_scroll,
            "Rml smooth scrolling schedules its following frame");
    scroll->RemoveEventListener(Rml::EventId::Mousescroll, &listener);
  }
  {
    // Proportional resize: every size keeps the authored aspect, a pure
    // horizontal or vertical drag still grows the editor, and the envelope
    // clamps rather than distorting.
    const auto identity = nodal_proportional_editor_size(kNodalEditorWidth, kNodalEditorHeight, 0, 0);
    require(identity == NodalEditorSize{kNodalEditorWidth, kNodalEditorHeight}, "zero drag keeps the opening size");
    const auto aspect_ok = [](NodalEditorSize size) {
      return std::abs(size.width * kNodalAuthoredHeight / kNodalAuthoredWidth -
                      size.height) <= 0.5;
    };
    for (const auto [dx, dy] : {std::pair{120.0, 0.0}, std::pair{0.0, 90.0},
                                std::pair{200.0, 105.0}, std::pair{-100.0, -60.0}}) {
      const auto size = nodal_proportional_editor_size(kNodalEditorWidth, kNodalEditorHeight, dx, dy);
      require(aspect_ok(size), "proportional size keeps the authored aspect");
      require((dx + dy > 0) == (size.width > kNodalEditorWidth), "drag direction decides grow or shrink");
    }
    require(nodal_proportional_editor_size(kNodalEditorWidth, kNodalEditorHeight, -5000, -5000).width == kNodalEditorMinWidth,
            "shrink clamps at the minimum width");
    require(nodal_proportional_editor_size(kNodalEditorWidth, kNodalEditorHeight, 5000, 5000).width == kNodalEditorMaxWidth,
            "grow clamps at the authored 1:1 width");
    const auto hints = nodal_editor_view_size();
    require(hints.preferred_width == 1137 && hints.preferred_height == 598 &&
                hints.design_width == 1137 && hints.design_height == 598 &&
                hints.min_width == 0 && hints.max_width == 0 &&
                hints.viewport_policy == pulp::format::ViewportPolicy::FixedDesign &&
                pulp::format::should_pin_design_viewport(hints) &&
                pulp::format::should_lock_view_aspect(hints),
            "hints keep the design space pinned, aspect locked, and other hosts fixed-size");

    // Drag the real grip on top of a live NodalRmlView: the grip, not the
    // compatibility router, owns its corner; the router keeps the rest.
    NodalRmlView editor(headless, headless, headless, nullptr, access, kNodalEditorWidth, kNodalEditorHeight, "main.rml");
    require(editor.document_open(), "grip host editor open");
    NodalEditorSize live{kNodalEditorWidth, kNodalEditorHeight};
    std::vector<NodalEditorSize> requests;
    bool accept = true;
    auto owned_grip = std::make_unique<NodalResizeGrip>(
        [&live] { return live; },
        [&](std::uint32_t w, std::uint32_t h) {
          requests.push_back({w, h});
          if (accept) live = {w, h};
          return accept;
        });
    auto* grip = owned_grip.get();
    // add_child hands the child back only when it refuses it.
    require(editor.add_child(std::move(owned_grip)) == nullptr, "grip attached");
    require(editor.hit_test({kNodalEditorWidth - 8.0f, kNodalEditorHeight - 8.0f}) == grip, "grip owns the lower-right corner");
    require(editor.hit_test({400.0f, 200.0f}) == &editor, "editor keeps the rest of the surface");
    const auto writes_before = access.parameter_writes;
    const auto begins_before = access.gesture_begins;
    editor.simulate_drag({kNodalEditorWidth - 9.0f, kNodalEditorHeight - 9.0f},
                        {kNodalEditorWidth + 191.0f, kNodalEditorHeight + 96.0f}, 12);
    require(!requests.empty(), "grip drag requests a host resize");
    for (std::size_t i = 0; i < requests.size(); ++i) {
      require(aspect_ok(requests[i]), "every requested size keeps the authored aspect");
      require(i == 0 || requests[i].width > requests[i - 1].width,
              "requests grow monotonically without duplicates");
    }
    require(requests.back().width > kNodalEditorWidth, "grip drag enlarges the editor");
    require(access.parameter_writes == writes_before && access.gesture_begins == begins_before,
            "grip drag never reaches the parameter router");
    // A refused request (outside Logic, or a host clamp) leaves the size and
    // the grip's state untouched, so a later drag retries rather than skipping.
    accept = false;
    const auto refused_from = live;
    requests.clear();
    editor.simulate_drag({kNodalEditorWidth - 9.0f, kNodalEditorHeight - 9.0f},
                        {kNodalEditorWidth + 91.0f, kNodalEditorHeight - 9.0f}, 4);
    require(!requests.empty() && live == refused_from &&
                grip->last_requested() == refused_from,
            "refused resize keeps the current size");
  }
  {
    // Reopening an editor on the same instance adopts the open document
    // instead of rebuilding the RmlUi runtime: same context, no new load.
    Access other;
    auto first = owned_view(headless, access, 840, 442);
    require(first->document_open(), "first owned editor open");
    const auto first_context = active_context_name();
    require(!first_context.empty(), "one process-active context");
    // A knob gesture in progress when the editor is replaced must still end.
    constexpr float fit = std::min(840.0f / 2275.0f, 442.0f / 1197.0f);
    const auto begins = access.gesture_begins;
    const auto ends = access.gesture_ends;
    first->on_mouse_down({250.0f * fit, 150.0f * fit});
    first->on_mouse_drag({300.0f * fit, 150.0f * fit});
    require(access.gesture_begins == begins + 1, "gesture began on the first editor");

    auto second = owned_view(headless, access, 840, 442);
    require(second->document_open(), "reopened editor open");
    require(!first->document_open(), "replaced editor gave up the document");
    require(active_context_name() == first_context, "reopen adopts the live context");
    require(access.gesture_ends == ends + 1, "handoff ends the in-flight gesture");
    pulp::canvas::RecordingCanvas reopened;
    second->paint(reopened);
    require(second->rendered() && !reopened.commands().empty(), "adopted document paints");

    // A host that destroys the closed view still keeps the document.
    second.reset();
    require(active_context_name() == first_context, "destroyed editor parks its document");
    auto third = owned_view(headless, access, 840, 442);
    require(third->document_open() && active_context_name() == first_context,
            "next editor adopts the parked document");

    // The displaced first editor takes it back on click, still the same one.
    first->on_mouse_down({5.0f, 5.0f});
    require(first->document_open() && !third->document_open() &&
                active_context_name() == first_context,
            "click takes the live document back");

    // Another instance, or another size, needs its own document.
    auto foreign = owned_view(headless, other, 840, 442);
    require(foreign->document_open() && !first->document_open(),
            "another instance opens its own editor");
    const auto foreign_context = active_context_name();
    require(!foreign_context.empty() && foreign_context != first_context,
            "another instance never adopts this instance's document");
    auto resized = owned_view(headless, other, 420, 221);
    require(resized->document_open() && active_context_name() != foreign_context,
            "a different size rebuilds the document");

    // Destroying the owner parks; the processor's teardown closes it.
    foreign.reset();
    const auto sessions = ForwardAssets::live;
    const auto parked_context = active_context_name();
    resized.reset();
    require(ForwardAssets::live == sessions && active_context_name() == parked_context,
            "parked document stays open");
    NodalRmlView::release_parked_session(access);
    require(ForwardAssets::live == sessions && active_context_name() == parked_context,
            "another instance's release leaves it alone");
    NodalRmlView::release_parked_session(other);
    require(ForwardAssets::live == sessions - 1, "processor teardown closes its parked document");
    third.reset();
    first.reset();
    require(ForwardAssets::live == 0, "every session is released with its views");
  }
  {
    // A tab switch shows the chosen page root in the live document, as the
    // source skin's tabgroup does, instead of reloading it.
    headless.add_asset("pages.rml",
        "<rml><body>"
        "<div id='page_1_main' style='position:absolute;width:100px;height:50px;background-color:#102030;'/>"
        "<div id='page_2_browser' style='display:none;position:absolute;width:100px;height:50px;background-color:#203040;'/>"
        "<div id='page_3_perf' style='display:none;position:absolute;width:100px;height:50px;background-color:#304050;'/>"
        "</body></rml>");
    Access paged;
    NodalRmlView editor(headless, headless, headless, nullptr, paged, 840, 442, "pages.rml");
    require(editor.document_open(), "paged editor open");
    pulp::canvas::RecordingCanvas pages;
    editor.paint(pages);
    const auto context = active_context_name();
    auto* document = Rml::GetContext(0)->GetDocument(0);
    const auto shown = [document](const char* id) {
      return document->GetElementById(id)->GetComputedValues().display() !=
             Rml::Style::Display::None;
    };
    const auto damage_before = pulp::view::View::damage_request_count();
    require(paged.rml_select_page(1), "select browser page");
    editor.advance_animations(1.0f / 60.0f);
    require(pulp::view::View::damage_request_count() > damage_before,
            "a page selection schedules a frame");
    editor.paint(pages);
    require(active_context_name() == context && Rml::GetContext(0)->GetDocument(0) == document,
            "page switch keeps the live document");
    require(!shown("page_1_main") && shown("page_2_browser") && !shown("page_3_perf"),
            "browser root shown, others hidden");
    paged.rml_select_page(2);
    editor.paint(pages);
    require(!shown("page_1_main") && !shown("page_2_browser") && shown("page_3_perf"),
            "performance root shown, others hidden");
    paged.rml_select_page(0);
    editor.paint(pages);
    require(shown("page_1_main") && !shown("page_2_browser") && !shown("page_3_perf") &&
                active_context_name() == context,
            "main root shown again in the same document");
  }
  {
    // A document without page roots still follows the page by reloading.
    Access paged;
    NodalRmlView editor(headless, headless, headless, nullptr, paged, 320, 200, "main.rml");
    pulp::canvas::RecordingCanvas pages;
    editor.paint(pages);
    const auto context = active_context_name();
    paged.rml_select_page(1);
    editor.paint(pages);
    require(editor.document_open() && active_context_name() != context,
            "a document without page roots reloads on a page change");
  }
  {
    // Hosts keep editor views after the plug-in instance is destroyed. The
    // processor's destructor calls release_host() first; afterwards the view
    // must never read the processor again. Destroy the host in place and zero
    // its storage, so any later virtual call through it faults at once
    // instead of reading stale memory.
    alignas(Access) unsigned char storage[sizeof(Access)];
    auto* dying = new (storage) Access();
    Access survivor;
    auto retained = owned_view(headless, *dying, 840, 442);
    auto displaced = owned_view(headless, *dying, 840, 442);  // takes the session
    require(displaced->document_open() && !retained->document_open(),
            "second editor of the dying instance holds the document");
    auto* grip = new pulp::view::View();
    require(displaced->add_child(std::unique_ptr<pulp::view::View>(grip)) == nullptr,
            "child attached to the retained editor");
    constexpr float fit = std::min(840.0f / 2275.0f, 442.0f / 1197.0f);
    displaced->on_mouse_down({250.0f * fit, 150.0f * fit});  // gesture in flight
    displaced->on_mouse_drag({300.0f * fit, 150.0f * fit});
    const auto ends_before = dying->gesture_ends;

    NodalRmlView::release_host(*dying);
    require(dying->gesture_ends == ends_before + 1, "release ends the in-flight gesture");
    dying->~Access();
    std::memset(storage, 0, sizeof(storage));

    for (auto* view : {retained.get(), displaced.get()}) {
      require(view->host_released() && !view->document_open(), "view is inert");
      require(!view->wants_mouse_input() && !view->wants_wheel_scroll(),
              "inert view takes no input");
      pulp::canvas::RecordingCanvas neutral;
      view->paint(neutral);
      require(neutral.count(pulp::canvas::DrawCommand::Type::fill_rect) == 1 &&
                  neutral.commands().size() < 8,
              "inert view paints a neutral panel");
      view->on_mouse_down({250.0f * fit, 150.0f * fit});
      view->on_mouse_drag({300.0f * fit, 150.0f * fit});
      view->on_mouse_up({300.0f * fit, 150.0f * fit});
      view->on_hover_move({10.0f, 10.0f});
      view->on_mouse_leave();
      pulp::view::KeyEvent escape;
      escape.key = pulp::view::KeyCode::escape;
      escape.is_down = true;
      require(!view->on_key_event(escape), "inert view ignores keys");
      view->advance_animations(1.0f / 60.0f);
      view->on_frame_clock_changed();
      (void)view->automation_selftest();
    }
    require(!grip->visible(), "children that call the processor are hidden");

    // Another instance's editor is untouched and can take the runtime.
    auto other = owned_view(headless, survivor, 840, 442);
    require(other->document_open(), "another instance still opens its editor");
    pulp::canvas::RecordingCanvas alive;
    other->paint(alive);
    require(other->rendered() && !alive.commands().empty(), "other instance paints");
    retained.reset();
    displaced.reset();
    require(other->document_open(), "destroying inert views leaves the live one alone");
  }
  std::puts("NODAL_RML_VIEW_BRIDGE_PASS");
  return 0;
}
