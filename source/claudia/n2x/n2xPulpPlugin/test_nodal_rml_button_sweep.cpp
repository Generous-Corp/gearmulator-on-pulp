// Clicks every parameter button in the production Nodal editor where a user
// would click it, through the same pointer path a plug-in host drives.
//
// The production view is built by make_nodal_rml_view() over the assembled
// AU bundle's RML closure, so the document bytes, the importer rewrites, the
// compatibility router and the live RmlUi DOM are all the shipping ones.
// Click targets come from the live DOM layout, not from the router's own
// parse: each <button param=...> is clicked at the centre of its authored
// <buttonhittest> child (the pill a user clicks), or of the button's own box
// when it has none, and again at the centre of the LED box itself. Each pill
// is also clicked with every event delivered twice (down, down, up, up). A
// click must write exactly that button's parameter (its valueOn, or the
// toggled value for an isToggle button), once, and nothing else.

#include "nodal_rml_production.hpp"

#include <RmlUi/Core/Context.h>
#include <RmlUi/Core/Core.h>
#include <RmlUi/Core/ElementDocument.h>
#include <pulp/canvas/recording_canvas.hpp>

#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

using namespace pulp_importer_native_nodal;

namespace {

struct Write {
  std::string name;
  int value = 0;
};

class Access final : public NodalRmlHostAccess {
 public:
  NodalProductModelSnapshot snapshot{};
  std::map<std::string, int, std::less<>> values;
  std::vector<Write> writes;
  uint8_t page = 0;
  uint64_t generation = 1;

  std::optional<NodalProductModelSnapshot> rml_snapshot() const override { return snapshot; }
  NodalStoreSelectionState::Snapshot rml_selection() const override { return {}; }
  bool rml_write_lfo2_dest(int value) override { return rml_write_parameter("Lfo2Dest", value); }
  std::optional<int> rml_read_parameter(std::string_view name) const override {
    const auto it = values.find(name);
    return it == values.end() ? 0 : it->second;
  }
  bool rml_write_parameter(std::string_view name, int value) override {
    writes.push_back({std::string(name), value});
    values[std::string(name)] = value;
    ++generation;
    return true;
  }
  bool rml_select_row(uint32_t, bool) override { return true; }
  bool rml_step_preset(bool) override { return true; }
  std::optional<NodalRmlMidiNote> rml_poll_midi_note() override { return {}; }
  void rml_deselect() override {}
  uint8_t rml_page() const override { return page; }
  uint64_t rml_model_generation() const override { return generation; }
  bool rml_select_page(uint8_t value) override {
    page = value;
    return value < 3;
  }
};

struct Target {
  std::string id;
  std::string parameter;
  std::optional<int> value_on;
  int start_value = 0;  // host value before the click
  int page = 0;
  float x = 0.0f;  // editor (view) coordinates
  float y = 0.0f;
  bool has_hittest = false;
  const char* where = "box";
};

int page_of(Rml::Element* element) {
  for (auto* node = element; node; node = node->GetParentNode()) {
    if (node->GetId() == "page_1_main") return 0;
    if (node->GetId() == "page_2_browser") return 1;
    if (node->GetId() == "page_3_perf") return 2;
  }
  return -1;  // body-level (footer) control, visible on every page
}

std::vector<Target> collect(Rml::ElementDocument* document, int page, float scale) {
  std::vector<Target> targets;
  Rml::ElementList buttons;
  document->GetElementsByTagName(buttons, "button");
  for (auto* button : buttons) {
    if (!button->HasAttribute("param")) continue;
    const auto value_on = button->GetAttribute<Rml::String>("valueOn", "");
    if (value_on.empty() && button->GetAttribute<Rml::String>("isToggle", "") != "1") continue;
    const int owner = page_of(button);
    if (owner != page && !(owner < 0 && page == 0)) continue;
    if (!button->IsVisible(true)) continue;
    Rml::Element* hit = button;
    for (int i = 0; i < button->GetNumChildren(); ++i)
      if (button->GetChild(i)->GetTagName() == "buttonhittest") hit = button->GetChild(i);
    const auto origin = hit->GetAbsoluteOffset(Rml::BoxArea::Border);
    const auto size = hit->GetBox().GetSize(Rml::BoxArea::Border);
    if (size.x <= 0.0f || size.y <= 0.0f) continue;
    Target target;
    target.id = button->GetId();
    target.parameter = button->GetAttribute<Rml::String>("param", "");
    if (!value_on.empty()) target.value_on = std::atoi(value_on.c_str());
    // Start from a sibling's value so the click is a real change and a
    // skin-conditional panel holding this button stays the visible one.
    target.start_value = target.value_on ? (*target.value_on == 0 ? 1 : 0) : 0;
    if (target.value_on && button->GetParentNode()) {
      auto* parent = button->GetParentNode();
      for (int i = 0; i < parent->GetNumChildren(); ++i) {
        auto* sibling = parent->GetChild(i);
        if (sibling == button || sibling->GetAttribute<Rml::String>("param", "") != target.parameter)
          continue;
        const auto other = sibling->GetAttribute<Rml::String>("valueOn", "");
        if (!other.empty() && std::atoi(other.c_str()) != *target.value_on) {
          target.start_value = std::atoi(other.c_str());
          break;
        }
      }
    }
    target.page = page;
    // The document is laid out in the authored 2275x1197 space and fitted to
    // the editor with a root scale transform about the top-left origin.
    target.x = (origin.x + size.x * 0.5f) * scale;
    target.y = (origin.y + size.y * 0.5f) * scale;
    target.has_hittest = hit != button;
    target.where = target.has_hittest ? "pill" : "box";
    targets.push_back(target);
    // The same pill click delivered twice per event (down, down, up, up),
    // as some event sources do: it must still act exactly once.
    if (target.has_hittest) {
      auto duplicated = target;
      duplicated.where = "pill-duplicated";
      targets.push_back(std::move(duplicated));
    }
    // The LED sprite box itself is clickable too (the pill's click bubbles
    // to the button, and so does one on the button's own box).
    if (target.has_hittest) {
      const auto box = button->GetAbsoluteOffset(Rml::BoxArea::Border);
      const auto box_size = button->GetBox().GetSize(Rml::BoxArea::Border);
      target.x = (box.x + box_size.x * 0.5f) * scale;
      target.y = (box.y + box_size.y * 0.5f) * scale;
      target.where = "led";
      targets.push_back(std::move(target));
    }
  }
  return targets;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: %s <bundle Resources/rml>\n", argv[0]);
    return 2;
  }
  setenv("PULP_NODAL_RML_ROOT", argv[1], 1);
  constexpr std::uint32_t kWidth = 840, kHeight = 442;
  const float scale = std::min(kWidth / 2275.0f, kHeight / 1197.0f);
  Access access;
  auto view = make_nodal_rml_view(access, kWidth, kHeight);
  auto* editor = dynamic_cast<NodalRmlView*>(view.get());
  if (!editor || !editor->document_open()) {
    std::fprintf(stderr, "NODAL_BUTTON_SWEEP_FAIL production view did not open\n");
    return 1;
  }
  pulp::canvas::RecordingCanvas canvas;
  int failures = 0, clicked = 0, with_hittest = 0;
  std::set<std::string> seen;
  for (uint8_t page = 0; page != 3; ++page) {
    access.page = page;
    // The main page's LFO2 and arpeggiator panels share coordinates and are
    // shown by the Lfo2Dest value; collect with each of them visible.
    std::vector<Target> targets;
    for (const int lfo2_dest : {0, 3}) {
      access.values.clear();
      access.values["Lfo2Dest"] = lfo2_dest;
      ++access.generation;
      editor->paint(canvas);  // reopens the document for the active page
      editor->paint(canvas);
      auto* document = Rml::GetContext(0)->GetDocument(0);
      if (!document) {
        std::fprintf(stderr, "NODAL_BUTTON_SWEEP_FAIL page=%u has no document\n", page);
        return 1;
      }
      for (auto& target : collect(document, page, scale))
        if (!seen.count(target.id + target.where)) {
          seen.insert(target.id + target.where);
          targets.push_back(std::move(target));
        }
    }
    for (const auto& target : targets) {
      access.values.clear();
      access.values[target.parameter] = target.start_value;
      ++access.generation;
      editor->paint(canvas);  // publish the starting host state to the DOM
      access.writes.clear();
      const bool duplicated = std::string_view(target.where) == "pill-duplicated";
      editor->on_mouse_down({target.x, target.y});
      if (duplicated) editor->on_mouse_down({target.x, target.y});
      editor->on_mouse_up({target.x, target.y});
      if (duplicated) editor->on_mouse_up({target.x, target.y});
      editor->paint(canvas);
      ++clicked;
      if (std::string_view(target.where) == "pill") ++with_hittest;
      const int expected = target.value_on.value_or(1);
      const bool ok = access.writes.size() == 1 &&
                      access.writes[0].name == target.parameter &&
                      access.writes[0].value == expected;
      if (!ok) {
        ++failures;
        std::fprintf(stderr,
                     "NODAL_BUTTON_SWEEP_FAIL page=%u id=%s param=%s expected=%d %s=(%.1f,%.1f) "
                     "writes=",
                     page, target.id.c_str(), target.parameter.c_str(), expected, target.where,
                     target.x, target.y);
        for (const auto& write : access.writes)
          std::fprintf(stderr, " %s=%d", write.name.c_str(), write.value);
        std::fprintf(stderr, "%s\n", access.writes.empty() ? " none" : "");
      }
    }
  }
  // Control: the sweep must have reached the authored buttons, including the
  // pill hit areas, or a broken collector would pass vacuously.
  if (clicked < 180 || with_hittest < 60) {
    std::fprintf(stderr, "NODAL_BUTTON_SWEEP_FAIL only clicked=%d with_hittest=%d\n", clicked,
                 with_hittest);
    return 1;
  }
  if (failures) {
    std::fprintf(stderr, "NODAL_BUTTON_SWEEP_FAIL %d of %d buttons\n", failures, clicked);
    return 1;
  }
  std::printf("NODAL_BUTTON_SWEEP_PASS clicked=%d with_hittest=%d\n", clicked, with_hittest);
  return 0;
}
