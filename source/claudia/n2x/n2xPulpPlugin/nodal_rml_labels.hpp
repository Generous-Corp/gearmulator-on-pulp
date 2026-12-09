#pragma once

#include <climits>

#include "nodal_rml_host_access.hpp"
#include "nodal_parameter_text.hpp"
#include "nodal_rml_tooltip.hpp"
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/EventListener.h>
#include <RmlUi/Core/StringUtilities.h>
#include <algorithm>
#include <array>
#include <limits>

namespace pulp_importer_native_nodal {

// Product editor bindings, corresponding to n2xEditor, n2xLcd and
// FocusedParameter. Bind named elements in this document; ordinary divs retain
// their upstream RmlUi instancers and the skin is never rewritten.
class NodalRmlLabels final : public Rml::EventListener {
 public:
  explicit NodalRmlLabels(NodalRmlHostAccess& access) : access_(access) {}
  ~NodalRmlLabels() { detach(); }
  void attach(Rml::ElementDocument* document) {
    detach();
    document_ = document ? document->GetObserverPtr() : Rml::ObserverPtr<Rml::Element>{};
    if (!document_) return;
    for (auto event : events_) document_->AddEventListener(event, this);
    tooltip_.attach(document);
    focus_epoch_ = access_.rml_focus_begin();
    focus_session_ = true;
    priority_.clear();
    generation_ = std::numeric_limits<uint64_t>::max();
    initialized_ = false;
    focus_.clear();
    remaining_focus_ = 0;
    part_ = access_.rml_selected_part();
    set_text("FocusedParameterName", "", true);
    set_text("FocusedParameterValue", "", true);
    set_text("FocusedParameterTooltip", "", true);
    set_text("PatchName", "---");
    sync();
  }
  void detach() {
    if (focus_session_) access_.rml_focus_end();
    focus_session_ = false;
    if (document_)
      for (auto event : events_) document_->RemoveEventListener(event, this);
    tooltip_.attach(nullptr);
    focus_element_ = nullptr;
    document_ = nullptr;
  }
  // False means no DOM write, hence no repaint required. Idle ticks do not
  // allocate strings, query the DOM, or fetch locked product metadata.
  bool sync() {
    if (!document_) return false;
    bool changed = drain_activity();
    const auto generation = access_.rml_model_generation();
    if (initialized_ && generation == generation_) return changed;
    const auto state = access_.rml_display_state();
    const auto patch = state.patch_name.empty() ? std::string("---") : state.patch_name;
    if (!initialized_ || patch != patch_) {
      patch_ = patch;
      offset_ = 0;
      phase_ = Phase::Start;
      remaining_scroll_ = 1;
      changed |= show_patch();
      scrolling_ = clipped_ != patch_;
    }
    if (!initialized_ || state.version != version_) {
      version_ = state.version;
      changed |= set_text("VersionNumber", version_);
    }
    if (!initialized_ || state.rom_name != rom_) {
      rom_ = state.rom_name;
      if (auto* selector = document_->GetElementById("RomSelector")) {
        selector->SetProperty(Rml::PropertyId::PointerEvents, Rml::Style::PointerEvents::None);
        if (auto* text = selector->QuerySelector("combotext"))
          text->SetInnerRML(Rml::StringUtilities::EncodeRml(rom_.empty() ? "<No ROM found>" : rom_));
        changed = true;
      }
    }
    initialized_ = true;
    generation_ = generation;
    // Only attributed events choose/update focus. Preset/derived feedback
    // is not a focus event, even when it changes the selected value.
    return changed;
  }
  bool advance(float dt) {
    bool changed = sync();
    changed |= tooltip_.retry_pending();
    const auto elapsed = std::max(0.0f, dt);
    if (remaining_focus_ > 0 && (remaining_focus_ -= elapsed) <= 0) changed |= clear_focus();
    if (!scrolling_ || (remaining_scroll_ -= elapsed) > 0) return changed;
    // Like the source Timer, one callback advances one character. A delayed
    // host tick does not run an unbounded catch-up loop on the UI thread.
    if (phase_ == Phase::End) {
      offset_ = 0;
      phase_ = Phase::Start;
      remaining_scroll_ = 1;
      return show_patch() || changed;
    }
    ++offset_;
    const auto next = substring(patch_, offset_, 3);
    if (next.size() < 3) {
      if (phase_ == Phase::Start) scrolling_ = false;
      else { phase_ = Phase::End; remaining_scroll_ = 1; }
      return changed;
    }
    phase_ = Phase::Scroll;
    remaining_scroll_ = .5f;
    return show_patch() || changed;
  }
  // Router-owned knobs do not dispatch RmlUi button/drag events. Keep their
  // display activity explicit without forwarding duplicate parameter writes.
  void pointer_activity(bool pressed, Rml::Element* target = nullptr,
                        bool begin = false) {
    dragging_ = pressed;
    // Continuation samples only need to keep the focus/tooltip alive. The
    // initial routed press supplies the hovered element and performs the full
    // text/tooltip update below; repeating that DOM work for every drag sample
    // adds parameter reads and string writes without changing the display.
    if (!begin && !target) {
      if (pressed && document_ && !focus_.empty()) restart_focus_timer();
      return;
    }
    for (auto* element = target; element; element = element->GetParentNode()) {
      const auto name = element->GetAttribute<Rml::String>("param", "");
      if (!name.empty() && access_.rml_read_parameter(name)) {
        focus_ = name; focus_element_ = element->GetObserverPtr(); break;
      }
    }
    if (document_ && !focus_.empty()) update_focus(true);
  }
  void ProcessEvent(Rml::Event& event) override {
    if (event.GetId() == Rml::EventId::Mouseup) { dragging_ = false; return; }
    if (event.GetId() == Rml::EventId::Mouseover && dragging_) return;
    if (event.GetId() == Rml::EventId::Mousedown) dragging_ = true;
    for (auto* element = event.GetTargetElement(); element; element = element->GetParentNode()) {
      const auto name = element->GetAttribute<Rml::String>("param", "");
      if (name.empty()) continue;
      if (!access_.rml_read_parameter(name)) return;
      focus_ = name;
      focus_element_ = element->GetObserverPtr();
      update_focus(true);
      return;
    }
  }
  static std::string substring(std::string_view text, std::size_t offset, std::size_t length) {
    const auto index = [text](std::size_t value) {
      for (std::size_t i = 0; i < text.size(); ++i)
        if (text[i] == '.' && i < value) ++value;
      return std::min(value, text.size());
    };
    const auto start = index(offset);
    return std::string(text.substr(start, index(offset + length) - start));
  }
  std::size_t mutations() const { return mutations_; }
 private:
  bool clear_focus() {
    focus_.clear();
    priority_.clear();
    focus_element_ = nullptr;
    remaining_focus_ = 0;
    bool changed = tooltip_.hide();
    changed |= set_text("FocusedParameterName", "", true);
    changed |= set_text("FocusedParameterValue", "", true);
    return changed;
  }
  void restart_focus_timer() {
    auto* tooltip = document_->GetElementById("FocusedParameterTooltip");
    const auto timeout = tooltip ? tooltip->GetAttribute<int>("displayTime", 0) : 0;
    remaining_focus_ = timeout > 0 ? static_cast<float>(timeout) / 1000.0f : 1.5f;
  }
  bool drain_activity() {
    bool changed = false;
    // Selecting another part clears the readout, as the original does: the
    // parameter shown belonged to the part that was selected.
    if (const auto part = access_.rml_selected_part(); part != part_) {
      part_ = part;
      changed |= clear_focus();
    }
    for (unsigned count = 0; count < 64; ++count) {
      const auto activity = access_.rml_poll_focus_activity();
      if (!activity) break;
      if (!focus_epoch_ || activity->epoch != focus_epoch_ ||
          (activity->part != 0xff && activity->part != access_.rml_selected_part()) ||
          activity->parameter >= std::size(nodal_parameter_texts)) continue;
      const auto name = nodal_parameter_texts[activity->parameter].name;
      // The source never binds a VM Map sensitivity parameter to its knob, so
      // a host, MIDI or preset change of one cannot reach its focused-parameter
      // label; only the user dragging that knob (Ui) does.
      if (activity->origin != NodalFocusOrigin::Ui && std::string_view(name).ends_with("Sens"))
        continue;
      if (access_.rml_display_parameter(name) != name) continue;
      auto* element = control_for(name, activity->value);
      if (!element || !nodal_parameter_text(name, activity->value)) continue;
      const auto decision = priority_.accept(activity->origin, activity->parameter);
      if (decision == NodalFocusPriority::Decision::Ignore) continue;
      restart_focus_timer();
      if (decision == NodalFocusPriority::Decision::Restart) continue;
      focus_ = name;
      focus_element_ = element->GetObserverPtr();
      changed |= update_focus(false, activity->value);
    }
    return changed;
  }
  // The source shows the tooltip under a control bound to the changed
  // parameter. Several controls can share one parameter (the Arp and LFO2
  // panels both bind Lfo2Dest), so prefer the control whose option is the new
  // value (visible one first; a hidden one waits in the tooltip until the panel
  // swap reveals it), then any visible control, then the first.
  Rml::Element* control_for(std::string_view name, int value) {
    Rml::ElementList controls;
    document_->QuerySelectorAll(controls, "[param='" + std::string(name) + "']");
    if (controls.empty()) return nullptr;
    Rml::Element* matching = nullptr;
    Rml::Element* visible = nullptr;
    for (auto* control : controls) {
      const bool shown = control->IsVisible(true);
      if (control->GetAttribute<int>("valueOn", INT_MIN) == value) {
        if (shown) return control;
        if (!matching) matching = control;
      }
      if (shown && !visible) visible = control;
    }
    if (matching) return matching;
    return visible ? visible : controls.front();
  }
  bool update_focus(bool restart, std::optional<int> supplied_value = {}) {
    const auto parameter = access_.rml_display_parameter(focus_);
    const auto value = supplied_value ? supplied_value : access_.rml_read_parameter(parameter);
    if (!value) return false;
    const auto text = nodal_parameter_text(parameter, *value);
    if (!text) return false;  // Unknown metadata must not invent display text.
    if (restart) {
      const auto* description = nodal_parameter_description(parameter);
      if (!description) return false;
      priority_.accept(NodalFocusOrigin::Ui, static_cast<uint16_t>(description - nodal_parameter_texts));
      restart_focus_timer();
    }
    bool changed = set_text("FocusedParameterName", std::string(text->first), true);
    changed |= set_text("FocusedParameterValue", std::string(text->second), true);
    changed |= tooltip_.show(focus_element_.get(), text->second);
    return changed;
  }
  bool show_patch() {
    const auto text = substring(patch_, offset_, 3);
    if (text.size() < 3) return false;  // Source retains its prior clipped text.
    clipped_ = text;
    auto rendered = text;
    std::replace(rendered.begin(), rendered.end(), ' ', '!');
    return set_text("PatchName", rendered);
  }
  bool set_text(const char* id, const std::string& text, bool hide_empty = false) {
    auto* element = document_ ? document_->GetElementById(id) : nullptr;
    if (!element) return false;
    const auto encoded = Rml::StringUtilities::EncodeRml(text);
    bool changed = false;
    if (element->GetInnerRML() != encoded) {
      element->SetInnerRML(encoded);
      changed = true;
    }
    if (hide_empty) {
      const bool visible = !text.empty();
      const auto desired = visible ? Rml::Style::Visibility::Visible : Rml::Style::Visibility::Hidden;
      if (element->GetProperty(Rml::PropertyId::Visibility)->Get<Rml::Style::Visibility>() != desired) {
        element->SetProperty(Rml::PropertyId::Visibility, desired);
        changed = true;
      }
    }
    if (changed) ++mutations_;
    return changed;
  }
  enum class Phase { Start, Scroll, End };
  static constexpr std::array events_{Rml::EventId::Mouseover, Rml::EventId::Mousedown,
      Rml::EventId::Mouseup, Rml::EventId::Drag, Rml::EventId::Change, Rml::EventId::Mousescroll};
  NodalRmlHostAccess& access_;
  Rml::ObserverPtr<Rml::Element> document_, focus_element_;
  NodalRmlTooltip tooltip_;
  uint64_t generation_ = 0, focus_epoch_ = 0;
  bool focus_session_ = false;
  NodalFocusPriority priority_;
  bool initialized_ = false, scrolling_ = false, dragging_ = false;
  std::string patch_, clipped_, rom_, version_, focus_;
  Phase phase_ = Phase::Start;
  std::size_t offset_ = 0, mutations_ = 0;
  uint8_t part_ = 0;
  float remaining_scroll_ = 0, remaining_focus_ = 0;
};
} // namespace pulp_importer_native_nodal
